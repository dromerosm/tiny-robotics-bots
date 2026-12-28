import { test, beforeEach, afterEach, mock } from "node:test";
import assert from "node:assert/strict";
import worker from "../src/index.js";
import { fixture, cap, tar, NOW, LAT, LON } from "./helpers.mjs";

// The whole Worker, with a fake network, cache, clock and bucket.
const TOKEN = "a".repeat(48);
const HOST = "https://kitchen.example.com";
const MINUTE = 60_000;

let env, store, calls, answers;

const latin1 = (text) => new Response(Buffer.from(text, "latin1"));

beforeEach(() => {
  mock.timers.enable({ apis: ["Date"], now: NOW });
  mock.method(console, "error", () => {});
  mock.method(console, "log", () => {});
  env = {
    AEMET_API_KEY: "test-key",
    ROBOT_TOKENS: JSON.stringify({ kitchen: TOKEN }),
    CONFIG: JSON.stringify({
      place: "Sampletown", municipio: "28079", station: "3195", area: "72", lat: LAT, lon: LON,
      tram_url: "https://tram.example.com/stops/tranvia",
      bus_url: "https://bus.example.com/times.php",
      stops: [{ kind: "tram", id: "1001" }, { kind: "bus", id: "2002", name: "HIGH STREET 36" }],
    }),
  };
  store = new Map();
  calls = [];
  globalThis.caches = {
    default: {
      match: async (key) => store.get(key)?.clone(),
      put: async (key, response) => void store.set(key, response),
    },
  };
  // What each source answers; a test can replace one.
  answers = {
    horaria: () => latin1(fixture("hourly.json")),
    diaria: () => latin1(fixture("daily.json")),
    estacion: () => latin1(fixture("observation.json").replaceAll("TOWN ", "TÓWN ")),
    avisos_cap: () => new Response(tar([cap(), cap({ outside: true }), cap({ level: "verde" })])),
    tranvia: () => Response.json({ title: "MAIN SQUARE", destinos: [{ linea: "L1", destino: "NORTH END", minutos: 3 }] }),
    poste: () => new Response(fixture("bus.html")),
  };
  mock.method(globalThis, "fetch", async (input, init) => {
    const url = String(input);
    calls.push({ url, headers: init.headers });
    const name = Object.keys(answers).find((n) => url.includes(n));
    if (url.includes("/opendata/api/")) {
      return Response.json({ estado: 200, datos: `https://opendata.aemet.es/opendata/sh/${name}` });
    }
    return answers[name]();
  });
});

afterEach(() => {
  mock.timers.reset();
  mock.restoreAll();
  delete globalThis.caches;
});

async function ask(path, { token = TOKEN, method = "GET" } = {}) {
  const waiting = [];
  const request = new Request(HOST + path, { method, headers: token ? { "X-Robot-Token": token } : {} });
  const response = await worker.fetch(request, env, { waitUntil: (p) => waiting.push(p) });
  await Promise.all(waiting);
  return response;
}

const linesOf = async (path) => (await (await ask(path)).text()).split("\n");
const down = () => new Response("busy", { status: 503 });

test("403 without the token, 405 for other methods, 404 for other paths", async () => {
  for (const token of ["", "b".repeat(48)]) {
    const r = await ask("/weather", { token });
    assert.deepEqual([r.status, await r.text()], [403, "forbidden\n"]);
  }
  assert.equal((await ask("/weather", { method: "POST" })).status, 405);
  assert.equal((await ask("/")).status, 404);
  assert.equal((await ask("/__cache/1/daily/28079")).status, 404);
  assert.equal(calls.length, 0);
});

test("/weather: all the lines, in pure ASCII", async () => {
  const r = await ask("/weather");
  assert.equal(r.status, 200);
  assert.equal(r.headers.get("content-type"), "text/plain; charset=utf-8");
  const text = await r.text();
  assert.match(text, /^[\x20-\x7e\n]+$/);
  assert.doesNotMatch(text, / {2}| \n/);
  const lines = text.split("\n");
  assert.deepEqual(lines.slice(0, 5), [
    "kitchen 1 weather",
    "at 2026-12-28T14:05",
    "place Sampletown",
    "now 13:00 155 67 33 NW 57 1027 0 SAMPLETOWN AIRPORT",
    "sun 08:38 17:55",
  ]);
  assert.deepEqual(lines.slice(-3), [
    "w yellow wind 2026-12-29T06:00 2026-12-29T17:59 Moderate wind warning: Maximum gust 80 km/h (40%-70%)",
    "end",
    "",
  ]);
});

test("/weather: the key goes only to the first step", async () => {
  await ask("/weather");
  assert.equal(calls.length, 8);
  for (const { url, headers } of calls) {
    assert.equal(headers.api_key, url.includes("/opendata/api/") ? "test-key" : undefined);
  }
});

test("/weather: forecasts stay fresh 30 min, the rest 10 min", async () => {
  await ask("/weather");
  calls.length = 0;
  mock.timers.setTime(NOW + 9 * MINUTE);
  await ask("/weather");
  assert.equal(calls.length, 0);
  mock.timers.setTime(NOW + 11 * MINUTE);
  await ask("/weather");
  assert.equal(calls.length, 4);
  assert.ok(calls.every((c) => /estacion|avisos_cap/.test(c.url)));
});

test("/weather: a failed refresh serves the old copy for 12 h, marked stale", async () => {
  await ask("/weather");
  answers.diaria = down;
  answers.avisos_cap = () => new Response("<html>not a tar</html>");
  mock.timers.setTime(NOW + 60 * MINUTE);
  const lines = await linesOf("/weather");
  assert.deepEqual(lines.slice(1, 4), ["at 2026-12-28T15:05", "stale 1", "place Sampletown"]);
  assert.equal(lines.filter((l) => l.startsWith("d ")).length, 7);
  assert.equal(lines.filter((l) => l.startsWith("w ")).length, 1);
  mock.timers.setTime(NOW + 13 * 60 * MINUTE);
  const later = await linesOf("/weather");
  assert.ok(!later.includes("stale 1"));
  assert.equal(later.filter((l) => /^[dw] /.test(l)).length, 0);
});

test("/weather: without an old copy the failed piece is left out", async () => {
  answers.estacion = down;
  answers.avisos_cap = down;
  const lines = await linesOf("/weather");
  assert.ok(!lines.some((l) => /^(now|w|stale) /.test(l)));
  assert.ok(lines.some((l) => l.startsWith("h ")) && lines.some((l) => l.startsWith("d ")));
});

test("/weather: 502 when everything fails, 500 on a bad config", async () => {
  globalThis.fetch = async () => Response.json({ estado: 429, descripcion: "limit" });
  assert.equal((await ask("/weather")).status, 502);
  env.CONFIG = "{}";
  assert.equal((await ask("/weather")).status, 500);
  assert.equal((await ask("/transit")).status, 500);
});

test("/transit: the stops in order, cached 20 s", async () => {
  const lines = await linesOf("/transit");
  assert.deepEqual(lines, [
    "kitchen 1 transit",
    "at 14:05",
    "s tram 1001 MAIN SQUARE",
    "a L1 3 NORTH END",
    "s bus 2002 HIGH STREET 36",
    "a 25 2 OLD TOWN",
    "a 51 8 PABELLON DEL RIO",
    "a 25 17 OLD TOWN",
    "a N6 - ESPANA & SUR",
    "end",
    "",
  ]);
  mock.timers.setTime(NOW + 19_000);
  await ask("/transit");
  assert.equal(calls.length, 2);
  mock.timers.setTime(NOW + 21_000);
  await ask("/transit");
  assert.equal(calls.length, 4);
});

test("/transit: a failed stop gives one e line, never old times", async () => {
  await ask("/transit");
  mock.timers.setTime(NOW + 21_000);
  answers.poste = down;
  answers.tranvia = () => {
    throw new DOMException("too slow", "TimeoutError");
  };
  assert.deepEqual((await linesOf("/transit")).slice(2, 7), ["s tram 1001 -", "e timeout", "s bus 2002 HIGH STREET 36", "e http 503", "end"]);
  answers.poste = () => new Response("<title>Request Rejected</title>");
  answers.tranvia = () => new Response("not json");
  assert.deepEqual((await linesOf("/transit")).filter((l) => l.startsWith("e ")), ["e bad answer", "e blocked"]);
  // An answer longer than a stop's page can be is not read to the end.
  mock.timers.tick(MINUTE);
  answers.poste = () => new Response("<h4>x</h4>" + " ".repeat(70_000));
  answers.tranvia = () => new Response(JSON.stringify({ title: "x".repeat(70_000), destinos: [] }));
  assert.deepEqual((await linesOf("/transit")).filter((l) => l.startsWith("e ")), ["e bad answer", "e bad answer"]);
});

test("/weather: warnings that could not be read are 'unknown', not 'none'", async () => {
  answers.avisos_cap = () => new Response("gone", { status: 503 });
  const lines = await linesOf("/weather");
  assert.ok(lines.includes("warnings unknown"));
  assert.ok(!lines.some((l) => l.startsWith("w ")));
});

// A bucket that gives its list in pages of two.
function bucket(objects) {
  const keys = Object.keys(objects).sort();
  return {
    list: async ({ cursor }) => {
      const from = Number(cursor ?? 0);
      const truncated = from + 2 < keys.length;
      const page = keys.slice(from, from + 2).map((key) => ({ key, size: objects[key] }));
      return { objects: page, truncated, ...(truncated && { cursor: String(from + 2) }) };
    },
    get: async (key) =>
      key in objects ? { key, size: objects[key], body: new Response(new Uint8Array(objects[key])).body } : null,
  };
}

test("/photos: only the good ones, from every page, 100 at most", async () => {
  env.PHOTOS = bucket({ "b.565": 153600, "a-1.565": 153600, "short.565": 10, "x.jpg": 153600, "z.565": 153600 });
  assert.equal(await (await ask("/photos")).text(), "kitchen 1 photos\np a-1.565 153600\np b.565 153600\np z.565 153600\nend\n");
  env.PHOTOS = bucket(Object.fromEntries(Array.from({ length: 130 }, (_, i) => [`p${i}.565`, 153600])));
  assert.equal((await linesOf("/photos")).filter((l) => l.startsWith("p ")).length, 100);
});

test("/photos/<name>: the bytes, or 404", async () => {
  env.PHOTOS = bucket({ "a.565": 153600, "short.565": 10, "x.jpg": 153600 });
  const r = await ask("/photos/a.565");
  assert.equal(r.status, 200);
  assert.equal(r.headers.get("content-type"), "application/octet-stream");
  assert.equal(r.headers.get("content-length"), "153600");
  assert.equal((await r.arrayBuffer()).byteLength, 153600);
  for (const bad of ["none.565", "short.565", "x.jpg", "", "a%2e565", "x/a.565"]) {
    assert.equal((await ask(`/photos/${bad}`)).status, 404);
  }
});
