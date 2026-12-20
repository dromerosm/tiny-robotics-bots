import { test } from "node:test";
import assert from "node:assert/strict";
import {
  resolveRobot,
  robotTokens,
  dayKey,
  dailyCap,
  imageProblem,
  readCapped,
  toolAnswerer,
  brainAsk,
  MAX_IMAGE_B64,
  DEFAULT_DAILY_SESSIONS,
} from "../src/lib.js";

const SHARED = "a".repeat(48);
const env = {
  ROBOT_TOKEN: SHARED,
  ROBOT_TOKENS: JSON.stringify({ "evo-12": "b".repeat(48), "cores3-evo-06": "c".repeat(48) }),
};

test("tokens: the shared token is the robot 'shared'", async () => {
  assert.equal(await resolveRobot(SHARED, env), "shared");
  assert.equal(await resolveRobot(SHARED, { ROBOT_TOKEN: SHARED }), "shared");
});

test("tokens: a robot's own token gives its name", async () => {
  assert.equal(await resolveRobot("b".repeat(48), env), "evo-12");
  assert.equal(await resolveRobot("c".repeat(48), env), "cores3-evo-06");
});

test("tokens: a wrong token, of the same or another length, gives null", async () => {
  assert.equal(await resolveRobot("d".repeat(48), env), null);
  assert.equal(await resolveRobot("a".repeat(47), env), null);
  assert.equal(await resolveRobot("a".repeat(49), env), null);
  assert.equal(await resolveRobot("", env), null);
});

test("tokens: no secrets, no robot", async () => {
  assert.equal(await resolveRobot(SHARED, {}), null);
  assert.equal(await resolveRobot("", { ROBOT_TOKEN: "" }), null);
});

test("tokens: removing ROBOT_TOKEN revokes the shared token only", async () => {
  const own = { ROBOT_TOKENS: env.ROBOT_TOKENS };
  assert.equal(await resolveRobot(SHARED, own), null);
  assert.equal(await resolveRobot("b".repeat(48), own), "evo-12");
});

test("tokens: bad ROBOT_TOKENS entries are skipped, bad JSON is ignored", async () => {
  const bad = {
    ROBOT_TOKEN: SHARED,
    ROBOT_TOKENS: JSON.stringify({ "": "x".repeat(48), "has space": "y".repeat(48), shared: "z".repeat(48), empty: "", n: 5 }),
  };
  assert.deepEqual(robotTokens(bad).map(([name]) => name), ["shared"]);
  assert.equal(await resolveRobot("z".repeat(48), bad), null); // can't take the name "shared"
  assert.equal(await resolveRobot(SHARED, { ROBOT_TOKEN: SHARED, ROBOT_TOKENS: "{not json" }), "shared");
  assert.deepEqual(robotTokens({ ROBOT_TOKENS: "[1,2]" }), []);
});

test("image cap: up to 512 KB of base64 goes on, more is refused", () => {
  assert.equal(imageProblem({ type: "robot.image", jpeg: "A".repeat(MAX_IMAGE_B64) }), null);
  assert.match(imageProblem({ type: "robot.image", jpeg: "A".repeat(MAX_IMAGE_B64 + 1) }), /over 524288/);
  assert.equal(imageProblem({ type: "robot.image", error: "camera: busy" }), null);
});

test("quota day key: the date in UTC", () => {
  assert.equal(dayKey(new Date("2026-12-20T23:59:59Z")), "2026-12-20");
  assert.equal(dayKey(new Date("2026-12-21T00:00:00Z")), "2026-12-21");
  // 00:30 in Madrid is still the day before in UTC.
  assert.equal(dayKey(new Date("2026-12-21T00:30:00+01:00")), "2026-12-20");
});

test("daily cap: DAILY_SESSIONS, or 150", () => {
  assert.equal(dailyCap({ DAILY_SESSIONS: "40" }), 40);
  assert.equal(dailyCap({}), DEFAULT_DAILY_SESSIONS);
  assert.equal(dailyCap({ DAILY_SESSIONS: "zero" }), DEFAULT_DAILY_SESSIONS);
  assert.equal(dailyCap({ DAILY_SESSIONS: "0" }), DEFAULT_DAILY_SESSIONS);
});

test("readCapped reads at most max bytes", async () => {
  assert.equal(await readCapped(new Response("x".repeat(10000)), 500), "x".repeat(500));
  assert.equal(await readCapped(new Response("short"), 500), "short");
  assert.equal(await readCapped(new Response(null), 500), "");
});

test("toolAnswerer: one output per call, response.create after the last", async () => {
  const sent = [];
  const waits = {};
  const ask = toolAnswerer(
    (t) => sent.push(JSON.parse(t)),
    (call) => new Promise((ok) => (waits[call.call_id] = ok)),
  );
  const a = ask({ call_id: "1" });
  const b = ask({ call_id: "2" });
  waits["1"]("one");
  await a;
  assert.deepEqual(sent, [{ type: "response.item.create", item: { type: "function_call_output", call_id: "1", output: "one" } }]);
  waits["2"]("two");
  await b;
  assert.deepEqual(sent.slice(1), [
    { type: "response.item.create", item: { type: "function_call_output", call_id: "2", output: "two" } },
    { type: "response.create" },
  ]);
});

test("brainAsk: the answer as JSON, an error when it fails or is late", async () => {
  const call = { arguments: JSON.stringify({ question: "¿qué tengo pendiente?" }) };
  assert.equal(await brainAsk({ ask: async (q) => ({ results: [q] }) }, call), JSON.stringify({ results: ["¿qué tengo pendiente?"] }));
  const failed = JSON.stringify({ error: "el Second Brain no responde ahora" });
  assert.equal(await brainAsk({ ask: async () => { throw new Error("down"); } }, call), failed);
  assert.equal(await brainAsk({ ask: () => new Promise(() => {}) }, call, "brain_ask", 20), failed);
});
