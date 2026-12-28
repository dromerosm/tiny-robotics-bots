import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { buildSession, RTC_IDLE_S, BRAIN_TOOL, LOOK_TOOL } from "../src/lib.js";

// test/golden/*.json: what sessionFor (/live) and rtcSessionFor (/rtc) sent
// before they became buildSession, made with the old code for the same
// inputs. The new builder must give the same JSON, byte for byte. Since
// then only the video line of the /rtc sessions has changed (2026-12-28).
const date = new Date("2026-12-20T18:30:00Z");
const golden = (name) => readFileSync(new URL(`./golden/${name}.json`, import.meta.url), "utf8");
const json = (s) => JSON.stringify(s, null, 2) + "\n";

const cases = {
  "live-default": { route: "live", voice: null, date },
  "live-voice-brain": { route: "live", voice: "cedar", date, brain: true },
  "live-camera-brain": { route: "live", voice: "senda", date, brain: true, camera: true },
  "live-camera-nobrain-badvoice": { route: "live", voice: "nope", date, camera: true },
  "rtc-default": { route: "rtc", voice: null, date },
  "rtc-brain-senda": { route: "rtc", voice: "senda", date, brain: true },
  "rtc-badvoice": { route: "rtc", voice: "nope", date },
  "rtc-voice11": { route: "rtc", voice: "vesper", date, brain: true },
};

for (const [name, input] of Object.entries(cases)) {
  test(`buildSession matches the old builder: ${name}`, () => {
    assert.equal(json(buildSession(input)), golden(name));
  });
}

test("/live: gpt-live-1.1, 16 kHz PCM, no standby", () => {
  const s = buildSession({ route: "live", voice: "cedar", date });
  assert.equal(s.model, "gpt-live-1.1");
  assert.deepEqual(s.audio.format, { type: "audio/pcm", rate: 16000 });
  assert.equal(s.audio.output.voice, "cedar");
  assert.equal(s.wake_policy, undefined);
  assert.equal(s.idle_timeout_s, undefined);
  assert.deepEqual(s.delegation.responses.tools, [{ type: "web_search" }]);
});

test("/live: a 1.2-only voice falls back to vesper", () => {
  assert.equal(buildSession({ route: "live", voice: "senda", date }).audio.output.voice, "vesper");
});

test("/live: brain and camera add their tools, in that order", () => {
  const s = buildSession({ route: "live", voice: null, date, brain: true, camera: true });
  assert.deepEqual(
    s.delegation.responses.tools.map((t) => t.name ?? t.type),
    ["web_search", BRAIN_TOOL.name, LOOK_TOOL.name],
  );
  assert.match(s.instructions, /Tienes una cámara/);
  assert.match(s.delegation.responses.instructions, /usa look/);
});

test("/rtc: gpt-live-1.2, standby, no audio format, never look", () => {
  const s = buildSession({ route: "rtc", voice: "senda", date, brain: true, camera: true });
  assert.equal(s.model, "gpt-live-1.2");
  assert.deepEqual(s.wake_policy, { type: "speech" });
  assert.equal(s.idle_timeout_s, RTC_IDLE_S);
  assert.equal(s.audio.format, undefined);
  assert.equal(s.audio.output.voice, "senda");
  assert.deepEqual(s.delegation.responses.tools.map((t) => t.name ?? t.type), ["web_search", BRAIN_TOOL.name]);
  assert.match(s.instructions, /solo te llega vídeo cuando/);
  assert.match(s.instructions, /Nunca te inventes lo que ves/);
});

test("the date goes to both models", () => {
  const s = buildSession({ route: "live", voice: null, date });
  assert.match(s.instructions, /20 de diciembre de 2026, 19:30, hora de España/);
  assert.match(s.delegation.responses.instructions, /20 de diciembre de 2026/);
});
