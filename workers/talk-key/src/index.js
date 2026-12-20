import { DurableObject } from "cloudflare:workers";
import { buildSession, toolCall, toolAnswerer, brainAsk, BRAIN_TOOL, LOOK_TOOL, LOOK_TIMEOUT_MS } from "./lib.js";

// The robot's bridge to GPT-Live. The sessions, the tools and the other pure
// parts are in lib.js; see README.md.
//
// GET /live (a WebSocket, with the header X-Robot-Token): the robot's talk
// with GPT-Live, through this Worker. GPT-Live has no short-lived keys for
// devices, so the Worker opens the session to OpenAI itself, with our API
// key, and passes the messages both ways. The robot never sees the key.
//
// From the robot it passes only audio (session.input_audio.append) and
// session.close. To the robot it passes everything except the delegated
// model's own events (response.event): they are big, and the robot does not
// need them. The Worker runs brain_ask and look itself.

// ---------------------------------------------------------------------------
// POST /rtc: a talk with video over WebRTC (cores3-lite/evo-06-video).
//
// GPT-Live takes video only over WebRTC (H.264 in the SDP offer), not over
// the WebSocket above. The board makes the offer itself (esp_peer) and posts
// it here; the Worker adds our session with the API key and gives back
// OpenAI's answer. From then on the board talks to OpenAI directly (audio,
// video and the oai-events data channel): the Worker is not in the middle.
//
// With the BRAIN and RTC_SIDE bindings, gpt-6-luna also gets brain_ask. Its
// calls go to OpenAI's sideband (/v1/live/sessions/{id}/attach), which the
// RtcSide Durable Object below keeps open for the whole talk. There is no
// look: gpt-live-1.2 sees the video itself.

// RtcSide: one per WebRTC talk, named by its session id. It attaches to the
// session's sideband, runs gpt-6-luna's brain_ask calls through the BRAIN
// binding, and gives the answers back. The board's data channel sees the same
// calls and ignores them; only this object answers.
//
// The open outbound WebSocket keeps the object in memory for up to 15
// minutes, and an alarm every minute keeps it there for longer talks. It
// closes when the session ends, or after MAX_TALK_MS.
const SIDE_ALARM_MS = 60 * 1000;
const MAX_TALK_MS = 60 * 60 * 1000;
// An SDP offer from esp_peer is about 2 KB.
const MAX_OFFER = 16 * 1024;

export class RtcSide extends DurableObject {
  // Opens the sideband. Resolves once it is open (true) or has failed (false).
  async attach(id) {
    if (this.ws) {
      return true;
    }
    let r;
    for (let i = 0; i < 3; i++) {
      r = await fetch(`https://api.openai.com/v1/live/sessions/${encodeURIComponent(id)}/attach`, {
        headers: { Upgrade: "websocket", Authorization: `Bearer ${this.env.OPENAI_API_KEY}` },
      });
      if (r.webSocket || r.status !== 503) {
        break;
      }
      await new Promise((ok) => setTimeout(ok, 300 * (i + 1))); // OpenAI: retry a 503 briefly
    }
    const ws = r.webSocket;
    if (!ws) {
      console.log("sideband", id, "OpenAI said", r.status, (await r.text()).slice(0, 300));
      return false;
    }
    ws.accept();
    this.ws = ws;
    this.id = id;
    this.until = Date.now() + MAX_TALK_MS;
    this.done = new Set(); // call ids already answered: the sideband replays its last 3 s
    // brain_ask's answer goes back on the sideband, then response.create.
    this.ask = toolAnswerer(
      (text) => this.ws?.send(text),
      (call) => brainAsk(this.env.BRAIN, call, "rtc brain_ask"),
    );
    ws.addEventListener("message", (e) => this.message(e.data));
    ws.addEventListener("close", () => this.closed());
    ws.addEventListener("error", () => this.closed());
    await this.ctx.storage.setAlarm(Date.now() + SIDE_ALARM_MS);
    console.log("sideband", id, "attached");
    return true;
  }

  message(data) {
    if (typeof data !== "string") {
      return;
    }
    if (/"type":\s*"session\.closed"/.test(data)) {
      this.close("session closed");
      return;
    }
    // Most messages are audio and transcripts: read only the finished items.
    if (!data.includes("response.output_item.done")) {
      return;
    }
    const call = toolCall(data);
    if (call && call.name === BRAIN_TOOL.name && !this.done.has(call.call_id)) {
      this.done.add(call.call_id);
      this.ask(call);
    }
  }

  async alarm() {
    if (!this.ws) {
      return; // evicted or closed: nothing to keep
    }
    if (Date.now() > this.until) {
      this.close("too long");
      return;
    }
    await this.ctx.storage.setAlarm(Date.now() + SIDE_ALARM_MS);
  }

  close(why) {
    try {
      this.ws?.close(1000, why);
    } catch {
      // already closed
    }
    this.closed();
  }

  closed() {
    if (this.ws) {
      console.log("sideband", this.id, "closed");
    }
    this.ws = null;
    this.ctx.storage.deleteAlarm();
  }
}

async function rtc(request, env, url, ctx) {
  if (request.method !== "POST") {
    return new Response("POST an SDP offer\n", { status: 405 });
  }
  const length = Number(request.headers.get("Content-Length") || 0);
  if (!length || length > MAX_OFFER) {
    return new Response("the offer must be 1 to 16384 bytes, with Content-Length\n", { status: 413 });
  }
  const sdp = await request.text();
  const brain = Boolean(env.BRAIN && env.RTC_SIDE);
  if (!sdp.startsWith("v=0")) {
    return new Response("not an SDP offer\n", { status: 400 });
  }
  const r = await fetch("https://api.openai.com/v1/live/sessions", {
    method: "POST",
    headers: { Authorization: `Bearer ${env.OPENAI_API_KEY}`, "Content-Type": "application/json" },
    body: JSON.stringify({
      session: buildSession({ route: "rtc", voice: url.searchParams.get("voice"), brain }),
      transport: { type: "webrtc", sdp },
    }),
  });
  const text = await r.text();
  let answer = null;
  let id = "";
  try {
    const m = JSON.parse(text);
    answer = m.transport?.sdp ?? null;
    id = m.session?.id ?? "";
  } catch {
    // not JSON: an error page
  }
  if (!r.ok || !answer) {
    console.log("OpenAI said", r.status, text.slice(0, 500));
    return new Response(`OpenAI said ${r.status}\n`, { status: 502 });
  }
  console.log("rtc session", id, "offer", sdp.length, "answer", answer.length, "bytes");
  if (brain && id) {
    // The board gets its answer now; the sideband opens meanwhile. Nothing
    // is lost: OpenAI replays the sideband's last 3 s, and the first
    // brain_ask comes only after the person has spoken.
    ctx.waitUntil(
      env.RTC_SIDE.getByName(id)
        .attach(id)
        .catch((err) => console.log("sideband", id, "failed:", String(err))),
    );
  }
  return new Response(answer, {
    status: 200,
    headers: { "Content-Type": "application/sdp", "X-Live-Session": id },
  });
}

function same(a, b) {
  const x = new TextEncoder().encode(a);
  const y = new TextEncoder().encode(b);
  return x.length === y.length && crypto.subtle.timingSafeEqual(x, y);
}

export default {
  async fetch(request, env, ctx) {
    const url = new URL(request.url);
    const isRtc = url.pathname === "/rtc";
    if (!isRtc && (url.pathname !== "/live" || request.headers.get("Upgrade") !== "websocket")) {
      return new Response("not found\n", { status: 404 });
    }
    const token = request.headers.get("X-Robot-Token") || "";
    if (!env.ROBOT_TOKEN || !same(token, env.ROBOT_TOKEN)) {
      return new Response("forbidden\n", { status: 403 });
    }
    if (isRtc) {
      return rtc(request, env, url, ctx);
    }

    const r = await fetch("https://api.openai.com/v1/live/sessions", {
      headers: { Upgrade: "websocket", Authorization: `Bearer ${env.OPENAI_API_KEY}` },
    });
    const openai = r.webSocket;
    if (!openai) {
      console.log("OpenAI said", r.status, await r.text());
      return new Response(`OpenAI said ${r.status}\n`, { status: 502 });
    }
    openai.accept();
    const camera = url.searchParams.get("camera") === "1";
    openai.send(
      JSON.stringify({
        type: "session.start",
        session: buildSession({ route: "live", voice: url.searchParams.get("voice"), brain: Boolean(env.BRAIN), camera }),
      }),
    );

    const [client, robot] = Object.values(new WebSocketPair());
    robot.accept();

    // The picture the robot is sending back for look, if one was asked for.
    let picture = null; // { resolve } while waiting
    robot.addEventListener("message", (e) => {
      if (typeof e.data !== "string") {
        return;
      }
      let m;
      try {
        m = JSON.parse(e.data);
      } catch {
        return;
      }
      if (m.type === "session.input_audio.append" || m.type === "session.close") {
        openai.send(e.data);
      } else if (m.type === "robot.image" && picture) {
        picture.resolve(m);
        picture = null;
      }
    });
    // One picture from the robot: { jpeg } (base64) or { error }. Calls that
    // come while one is on its way share it, so no call takes another's
    // picture or waits for a reply that never comes.
    let inflight = null;
    const takePicture = () =>
      (inflight ??= new Promise((resolve) => {
        const timer = setTimeout(() => {
          picture = null;
          resolve({ error: "la cámara no ha respondido" });
        }, LOOK_TIMEOUT_MS);
        picture = {
          resolve: (m) => {
            clearTimeout(timer);
            resolve(m);
          },
        };
        robot.send(JSON.stringify({ type: "robot.capture" }));
      }).finally(() => {
        inflight = null;
      }));
    // The output of one tool call: brain_ask's answer, or look's picture.
    const run = async (call) => {
      const t0 = Date.now();
      if (call.name === LOOK_TOOL.name) {
        const m = await takePicture();
        console.log("look", Date.now() - t0, "ms,", m.jpeg ? m.jpeg.length : 0, "base64 bytes", m.error || "");
        if (!m.jpeg) {
          return JSON.stringify({ error: m.error || "no hay foto" });
        }
        return [
          { type: "input_text", text: "La foto de la cámara del robot, de ahora mismo." },
          { type: "input_image", image_url: `data:image/jpeg;base64,${m.jpeg}`, detail: "auto" },
        ];
      }
      return brainAsk(env.BRAIN, call);
    };
    // gpt-6-luna goes on (response.create) only when every call has its output.
    const ask = toolAnswerer((text) => openai.send(text), run);
    openai.addEventListener("message", (e) => {
      if (typeof e.data !== "string") {
        return;
      }
      if (e.data.includes('"type": "response.event"') || e.data.includes('"type":"response.event"')) {
        const call = toolCall(e.data);
        if (call) {
          ask(call);
        }
        return;
      }
      try {
        robot.send(e.data);
      } catch {
        // the robot is gone
      }
    });
    const close = (ws, code, reason) => {
      try {
        ws.close(code === 1005 || code === 1006 ? 1000 : code, reason);
      } catch {
        // already closed
      }
    };
    robot.addEventListener("close", (e) => close(openai, e.code, e.reason));
    openai.addEventListener("close", (e) => close(robot, e.code, e.reason));
    robot.addEventListener("error", () => close(openai, 1011, "robot error"));
    openai.addEventListener("error", () => close(robot, 1011, "OpenAI error"));

    return new Response(null, { status: 101, webSocket: client });
  },
};
