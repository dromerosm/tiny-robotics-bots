import { DurableObject } from "cloudflare:workers";
import {
  buildSession,
  toolCall,
  toolAnswerer,
  brainAsk,
  resolveRobot,
  dayKey,
  dailyCap,
  imageProblem,
  readCapped,
  BRAIN_TOOL,
  LOOK_TOOL,
  LOOK_TIMEOUT_MS,
  MAX_IMAGE_B64,
  OPENAI_TIMEOUT_MS,
  ATTACH_TIMEOUT_MS,
  MAX_TALK_MS,
  CLOSE_GRACE_MS,
} from "./lib.js";

// The robot's bridge to GPT-Live. The sessions, the tools and the other pure
// parts are in lib.js; see README.md.
//
// Every request carries X-Robot-Token. The token names the robot (its own
// entry in ROBOT_TOKENS, or "shared" for the old ROBOT_TOKEN), and the robot
// name keys the limits: RATE (session starts a minute) and QUOTA (a day).
//
// GET /live (a WebSocket): the robot's talk with GPT-Live, through this
// Worker. GPT-Live has no short-lived keys for devices, so the Worker opens
// the session to OpenAI itself, with our API key, and passes the messages
// both ways. The robot never sees the key.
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
// The RtcSide Durable Object below keeps OpenAI's sideband
// (/v1/live/sessions/{id}/attach) open for the whole talk. It ends the talk
// after MAX_TALK_MS, and with the BRAIN binding it runs gpt-6-luna's
// brain_ask calls. There is no look: gpt-live-1.2 sees the video itself.

// RtcSide: one per WebRTC talk, named by its session id.
//
// The open outbound WebSocket keeps the object in memory for up to 15
// minutes, and an alarm every minute keeps it there for longer talks. It
// closes when the session ends. After MAX_TALK_MS it sends session.close (a
// sideband client event), waits up to CLOSE_GRACE_MS for session.closed, and
// closes the sideband.
const SIDE_ALARM_MS = 60 * 1000;
// An SDP offer from esp_peer is about 2 KB.
const MAX_OFFER = 16 * 1024;
// OpenAI's answer to POST /v1/live/sessions: the session and an SDP answer.
const MAX_ANSWER = 64 * 1024;

// fetch with a time limit for the answer's headers only. For a WebSocket
// upgrade the timer stops once OpenAI answers, so it cannot cut the open
// socket later (AbortSignal.timeout would stay armed for the whole talk).
async function fetchUpgrade(url, init, ms) {
  const stop = new AbortController();
  const timer = setTimeout(() => stop.abort(new Error(`no answer in ${ms} ms`)), ms);
  try {
    return await fetch(url, { ...init, signal: stop.signal });
  } finally {
    clearTimeout(timer);
  }
}

export class RtcSide extends DurableObject {
  // Opens the sideband. Resolves once it is open (true) or has failed (false).
  async attach(id, robot = "?") {
    if (this.ws) {
      return true;
    }
    let r;
    for (let i = 0; i < 3; i++) {
      try {
        r = await fetchUpgrade(
          `https://api.openai.com/v1/live/sessions/${encodeURIComponent(id)}/attach`,
          { headers: { Upgrade: "websocket", Authorization: `Bearer ${this.env.OPENAI_API_KEY}` } },
          ATTACH_TIMEOUT_MS,
        );
      } catch (err) {
        console.log("sideband", id, robot, "failed:", String(err));
        return false;
      }
      if (r.webSocket || r.status !== 503) {
        break;
      }
      await new Promise((ok) => setTimeout(ok, 300 * (i + 1))); // OpenAI: retry a 503 briefly
    }
    const ws = r.webSocket;
    if (!ws) {
      console.log("sideband", id, robot, "OpenAI said", r.status, await readCapped(r));
      return false;
    }
    ws.accept();
    this.ws = ws;
    this.id = id;
    this.robot = robot;
    this.until = Date.now() + MAX_TALK_MS;
    this.ending = false;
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
    console.log("sideband", id, robot, "attached");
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
    if (!this.env.BRAIN || this.ending || !data.includes("response.output_item.done")) {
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
    if (this.ending) {
      this.close("no session.closed after session.close"); // the grace time is over
      return;
    }
    if (Date.now() > this.until) {
      // The talk is too long: end the paid session, not only our socket.
      console.log("sideband", this.id, this.robot, "talk over", MAX_TALK_MS / 60000, "min: session.close");
      this.ending = true;
      try {
        this.ws.send(JSON.stringify({ type: "session.close" }));
      } catch {
        this.close("too long");
        return;
      }
      await this.ctx.storage.setAlarm(Date.now() + CLOSE_GRACE_MS);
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
      console.log("sideband", this.id, this.robot, "closed");
    }
    this.ws = null;
    this.ctx.storage.deleteAlarm();
  }
}

// Quota: one per robot (getByName(robot)), with its session starts per day
// (UTC) in SQLite. take(cap) counts one start, or refuses it when the day
// already has cap. It keeps 30 days, for the owner to look at.
const QUOTA_KEEP_DAYS = 30;
// Session starts per robot a minute, strict (Quota). RATE in wrangler.jsonc
// has the same number, as a cheap first filter.
const PER_MINUTE = 6;

export class Quota extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    ctx.storage.sql.exec("CREATE TABLE IF NOT EXISTS starts (day TEXT PRIMARY KEY, n INTEGER NOT NULL)");
    ctx.storage.sql.exec("CREATE TABLE IF NOT EXISTS recent (t INTEGER NOT NULL)");
  }

  // One session start, if the robot is under both caps. The minute cap is
  // here because the RATE binding is approximate and per location (a burst
  // of 20 passed it in a test); one object per robot makes this one strict.
  take(cap, perMinute = PER_MINUTE) {
    const now = new Date();
    const day = dayKey(now);
    const since = now.getTime() - 60_000;
    this.ctx.storage.sql.exec("DELETE FROM recent WHERE t <= ?", since);
    const last = this.ctx.storage.sql.exec("SELECT COUNT(*) AS n FROM recent").one().n;
    if (last >= perMinute) {
      return { ok: false, minute: true, used: last, cap: perMinute, day };
    }
    const row = this.ctx.storage.sql.exec("SELECT n FROM starts WHERE day = ?", day).toArray()[0];
    const used = row ? row.n : 0;
    if (used >= cap) {
      return { ok: false, used, cap, day };
    }
    this.ctx.storage.sql.exec(
      "INSERT INTO starts (day, n) VALUES (?, 1) ON CONFLICT(day) DO UPDATE SET n = n + 1",
      day,
    );
    this.ctx.storage.sql.exec("INSERT INTO recent (t) VALUES (?)", now.getTime());
    const oldest = dayKey(new Date(now.getTime() - QUOTA_KEEP_DAYS * 86400 * 1000));
    this.ctx.storage.sql.exec("DELETE FROM starts WHERE day < ?", oldest);
    return { ok: true, used: used + 1, cap, day };
  }
}

// Seconds until the next UTC midnight, when the daily quota starts again.
function untilMidnight(now = new Date()) {
  const next = Date.UTC(now.getUTCFullYear(), now.getUTCMonth(), now.getUTCDate() + 1);
  return Math.ceil((next - now.getTime()) / 1000);
}

// The limits for one session start: null if it can go on, or the 429 (or
// 503 if the quota can't be read: no talk is better than an unpaid-for one).
async function limits(env, robot, route) {
  if (env.RATE) {
    const { success } = await env.RATE.limit({ key: robot });
    if (!success) {
      console.log(route, robot, "rate limited");
      return new Response("too many talks: wait a minute\n", { status: 429, headers: { "Retry-After": "60" } });
    }
  }
  if (env.QUOTA) {
    let q;
    try {
      q = await env.QUOTA.getByName(robot).take(dailyCap(env));
    } catch (err) {
      console.log(route, robot, "quota failed:", String(err));
      return new Response("try again later\n", { status: 503, headers: { "Retry-After": "60" } });
    }
    if (!q.ok && q.minute) {
      console.log(route, robot, "rate limited (strict)");
      return new Response("too many talks: wait a minute\n", { status: 429, headers: { "Retry-After": "60" } });
    }
    if (!q.ok) {
      console.log(route, robot, "daily cap", q.cap, "reached on", q.day);
      return new Response(`the daily cap of ${q.cap} talks is reached\n`, {
        status: 429,
        headers: { "Retry-After": String(untilMidnight()) },
      });
    }
  }
  return null;
}

async function rtc(request, env, url, ctx, robot) {
  if (request.method !== "POST") {
    return new Response("POST an SDP offer\n", { status: 405 });
  }
  const length = Number(request.headers.get("Content-Length") || 0);
  if (!length || length > MAX_OFFER) {
    return new Response("the offer must be 1 to 16384 bytes, with Content-Length\n", { status: 413 });
  }
  const sdp = await request.text();
  if (!sdp.startsWith("v=0") || sdp.length > MAX_OFFER) {
    return new Response("not an SDP offer\n", { status: 400 });
  }
  const limited = await limits(env, robot, "rtc");
  if (limited) {
    return limited;
  }
  const brain = Boolean(env.BRAIN && env.RTC_SIDE);
  let r;
  let text;
  try {
    r = await fetch("https://api.openai.com/v1/live/sessions", {
      method: "POST",
      headers: { Authorization: `Bearer ${env.OPENAI_API_KEY}`, "Content-Type": "application/json" },
      body: JSON.stringify({
        session: buildSession({ route: "rtc", voice: url.searchParams.get("voice"), brain }),
        transport: { type: "webrtc", sdp },
      }),
      signal: AbortSignal.timeout(OPENAI_TIMEOUT_MS), // also bounds the body below
    });
    text = await readCapped(r, r.ok ? MAX_ANSWER : 500);
  } catch (err) {
    console.log("rtc", robot, "OpenAI failed:", String(err));
    return new Response("OpenAI did not answer\n", { status: 504 });
  }
  let answer = null;
  let id = "";
  try {
    const m = JSON.parse(text);
    answer = m.transport?.sdp ?? null;
    id = m.session?.id ?? "";
  } catch {
    // not JSON (or over MAX_ANSWER): an error page
  }
  if (!r.ok || !answer) {
    console.log("rtc", robot, "OpenAI said", r.status, text.slice(0, 500));
    return new Response(`OpenAI said ${r.status}\n`, { status: 502 });
  }
  console.log("rtc session", id, robot, "offer", sdp.length, "answer", answer.length, "bytes");
  if (env.RTC_SIDE && id) {
    // The board gets its answer now; the sideband opens meanwhile. Nothing
    // is lost: OpenAI replays the sideband's last 3 s, and the first
    // brain_ask comes only after the person has spoken.
    ctx.waitUntil(
      env.RTC_SIDE.getByName(id)
        .attach(id, robot)
        .catch((err) => console.log("sideband", id, robot, "failed:", String(err))),
    );
  }
  return new Response(answer, {
    status: 200,
    headers: { "Content-Type": "application/sdp", "X-Live-Session": id },
  });
}

async function live(request, env, url, robot) {
  const limited = await limits(env, robot, "live");
  if (limited) {
    return limited;
  }
  let r;
  try {
    r = await fetchUpgrade(
      "https://api.openai.com/v1/live/sessions",
      { headers: { Upgrade: "websocket", Authorization: `Bearer ${env.OPENAI_API_KEY}` } },
      OPENAI_TIMEOUT_MS,
    );
  } catch (err) {
    console.log("live", robot, "OpenAI failed:", String(err));
    return new Response("OpenAI did not answer\n", { status: 504 });
  }
  const openai = r.webSocket;
  if (!openai) {
    console.log("live", robot, "OpenAI said", r.status, await readCapped(r));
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
  console.log("live session", robot, camera ? "with camera" : "");

  const [client, robotWs] = Object.values(new WebSocketPair());
  robotWs.accept();
  const toRobot = (text) => {
    try {
      robotWs.send(text);
    } catch {
      // the robot is gone
    }
  };

  // The picture the robot is sending back for look, if one was asked for.
  let picture = null; // { resolve } while waiting
  const refuseImage = (why) => {
    console.log("live", robot, "robot.image refused:", why);
    toRobot(
      JSON.stringify({
        type: "error",
        error: { type: "invalid_request_error", code: "image_too_large", message: `robot.image refused: ${why}` },
      }),
    );
    if (picture) {
      picture.resolve({ error: "la foto es demasiado grande" });
      picture = null;
    }
  };
  robotWs.addEventListener("message", (e) => {
    if (typeof e.data !== "string") {
      return;
    }
    // Only a picture can be big; don't even parse one over the cap.
    if (e.data.length > MAX_IMAGE_B64 + 1024) {
      refuseImage(`a message of ${e.data.length} bytes`);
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
    } else if (m.type === "robot.image") {
      const why = imageProblem(m);
      if (why) {
        refuseImage(why);
      } else if (picture) {
        picture.resolve(m);
        picture = null;
      }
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
      toRobot(JSON.stringify({ type: "robot.capture" }));
    }).finally(() => {
      inflight = null;
    }));
  // The output of one tool call: brain_ask's answer, or look's picture.
  const run = async (call) => {
    if (call.name === LOOK_TOOL.name) {
      const t0 = Date.now();
      const m = await takePicture();
      console.log("look", robot, Date.now() - t0, "ms,", m.jpeg ? m.jpeg.length : 0, "base64 bytes", m.error || "");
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
    toRobot(e.data);
  });

  // The hard stop: after MAX_TALK_MS, session.close to OpenAI (the robot gets
  // session.closed as usual), and both sockets close after CLOSE_GRACE_MS
  // if they are still open.
  let grace = null;
  const hardStop = setTimeout(() => {
    console.log("live", robot, "talk over", MAX_TALK_MS / 60000, "min: session.close");
    try {
      openai.send(JSON.stringify({ type: "session.close" }));
    } catch {
      // already closed
    }
    grace = setTimeout(() => {
      close(openai, 1000, "talk too long");
      close(robotWs, 1000, "talk too long");
    }, CLOSE_GRACE_MS);
  }, MAX_TALK_MS);
  const close = (ws, code, reason) => {
    clearTimeout(hardStop);
    clearTimeout(grace);
    try {
      ws.close(code === 1005 || code === 1006 ? 1000 : code, reason);
    } catch {
      // already closed
    }
  };
  robotWs.addEventListener("close", (e) => close(openai, e.code, e.reason));
  openai.addEventListener("close", (e) => close(robotWs, e.code, e.reason));
  robotWs.addEventListener("error", () => close(openai, 1011, "robot error"));
  openai.addEventListener("error", () => close(robotWs, 1011, "OpenAI error"));

  return new Response(null, { status: 101, webSocket: client });
}

export default {
  async fetch(request, env, ctx) {
    const url = new URL(request.url);
    const isRtc = url.pathname === "/rtc";
    if (!isRtc && (url.pathname !== "/live" || request.headers.get("Upgrade") !== "websocket")) {
      return new Response("not found\n", { status: 404 });
    }
    const robot = await resolveRobot(request.headers.get("X-Robot-Token") || "", env);
    if (!robot) {
      return new Response("forbidden\n", { status: 403 });
    }
    return isRtc ? rtc(request, env, url, ctx, robot) : live(request, env, url, robot);
  },
};
