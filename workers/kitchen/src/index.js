import {
  isPhoto,
  isPhotoName,
  isRecordingId,
  parseBus,
  parseDaily,
  parseHourly,
  parseObservation,
  parseTram,
  parseWarnings,
  photosText,
  readConfig,
  recordingKey,
  recordingProblem,
  recordingSavedText,
  recordingsText,
  resolveRobot,
  transitText,
  weatherText,
  MAX_PHOTOS,
  MAX_RECORDINGS,
  REC_MAX_BYTES,
} from "./lib.js";

// The kitchen board's data source. The board asks for the weather, the tram
// and bus times and the photos; this Worker keeps the AEMET key, reads the
// sources and answers in short ASCII lines. The parsers and the lines are in
// lib.js; the format is in README.md.

const AEMET = "https://opendata.aemet.es/opendata/api";
// The tram and bus addresses are in CONFIG: they name the town.
// Workers send no User-Agent by default, and the bus page refuses some
// clients. This one says who we are.
const USER_AGENT = "kitchen-worker/1.0";
const UPSTREAM_TIMEOUT_MS = 10_000;
// The most we read of an answer. The real ones are far smaller: a stop is a
// few KB, a forecast about 100 KB, the warnings a tar of some hundred KB.
const SMALL = 64 * 1024;
const BIG = 4 * 1024 * 1024;

// Cache times, in seconds. A piece is fresh for the first one. Until the
// second one, the old copy is served when a refresh fails.
const FORECAST = { fresh: 30 * 60, keep: 12 * 3600 };
const CURRENT = { fresh: 10 * 60, keep: 12 * 3600 };
const TRANSIT = { fresh: 20, keep: 20 };

const reply = (text, status = 200) =>
  new Response(text, {
    status,
    headers: { "content-type": "text/plain; charset=utf-8", "cache-control": "no-store" },
  });

async function get(url, headers = {}, redirect = "follow") {
  const response = await fetch(url, {
    headers: { "user-agent": USER_AGENT, ...headers },
    redirect,
    signal: AbortSignal.timeout(UPSTREAM_TIMEOUT_MS),
  });
  if (!response.ok) {
    await response.body?.cancel();
    throw new Error(`http ${response.status}`);
  }
  return response;
}

// The body of an answer, up to `max` bytes. A longer one is an error: a
// source that went wrong must not fill the Worker's memory or its CPU time.
async function bytes(response, max) {
  const parts = [];
  let size = 0;
  for await (const part of response.body ?? []) {
    size += part.byteLength;
    if (size > max) {
      await response.body.cancel();
      throw new Error("too big");
    }
    parts.push(part);
  }
  const all = new Uint8Array(size);
  let at = 0;
  for (const part of parts) {
    all.set(part, at);
    at += part.byteLength;
  }
  return all;
}

const text = async (response, max) => new TextDecoder().decode(await bytes(response, max));

// AEMET answers in two steps: a JSON with the address of the data, then the
// data. The first call has the key, so it follows no redirect.
async function aemet(path, env) {
  const first = await get(`${AEMET}/${path}`, { api_key: env.AEMET_API_KEY, accept: "application/json" }, "manual");
  const { estado, datos } = JSON.parse(new TextDecoder("iso-8859-15").decode(await bytes(first, SMALL)));
  if (estado !== 200 || !datos) {
    throw new Error(`aemet ${estado}`);
  }
  const url = new URL(datos);
  if (url.protocol !== "https:" || !url.hostname.endsWith(".aemet.es")) {
    throw new Error("aemet: strange data address");
  }
  return bytes(await get(url), BIG);
}

async function aemetJson(path, env) {
  return JSON.parse(new TextDecoder("iso-8859-15").decode(await aemet(path, env)));
}

// The parsed data of one source, through the cache: { data, stale }. Throws
// when the source fails and there is no old copy. The key is an address on our
// own host that no route serves.
async function cached(origin, ctx, key, times, load) {
  const cache = caches.default;
  const address = `${origin}/__cache/1/${key}`;
  const hit = await cache.match(address);
  const old = hit ? await hit.json() : null;
  const age = old ? (Date.now() - old.at) / 1000 : Infinity;
  if (age < times.fresh) {
    return { data: old.data, stale: false };
  }
  try {
    const data = await load();
    ctx.waitUntil(
      cache
        .put(
          address,
          Response.json({ at: Date.now(), data }, { headers: { "cache-control": `max-age=${times.keep}` } }),
        )
        .catch((e) => console.error(JSON.stringify({ message: "cache put failed", error: String(e) }))),
    );
    return { data, stale: false };
  } catch (e) {
    const stale = age < times.keep;
    console.error(JSON.stringify({ message: "source failed", source: key.split("/")[0], stale, error: String(e) }));
    if (stale) {
      return { data: old.data, stale: true };
    }
    throw e;
  }
}

async function weather(env, ctx, origin) {
  const place = readConfig(env).weather;
  if (!place || !env.AEMET_API_KEY) {
    return reply("bad config\n", 500);
  }
  const { municipio, station, area, lat, lon } = place;
  const piece = (key, times, load) => cached(origin, ctx, key, times, load).catch(() => null);
  const [hourly, daily, observation, warnings] = await Promise.all([
    piece(`hourly/${municipio}`, FORECAST, async () =>
      parseHourly(await aemetJson(`prediccion/especifica/municipio/horaria/${municipio}`, env)),
    ),
    piece(`daily/${municipio}`, FORECAST, async () =>
      parseDaily(await aemetJson(`prediccion/especifica/municipio/diaria/${municipio}`, env)),
    ),
    piece(`observation/${station}`, CURRENT, async () =>
      parseObservation(await aemetJson(`observacion/convencional/datos/estacion/${station}`, env)),
    ),
    piece(`warnings/${area}/${lat},${lon}`, CURRENT, async () =>
      parseWarnings(await aemet(`avisos_cap/ultimoelaborado/area/${area}`, env), lat, lon),
    ),
  ]);
  const pieces = [hourly, daily, observation, warnings];
  if (pieces.every((p) => p === null)) {
    return reply("no data\n", 502);
  }
  return reply(
    weatherText({
      now: Date.now(),
      place: place.place,
      stale: pieces.some((p) => p?.stale),
      hourly: hourly?.data,
      daily: daily?.data,
      observation: observation?.data,
      warnings: warnings?.data, // undefined when not known: the board is told
    }),
  );
}

// A short reason for the board. The whole error is in the logs.
function reason(error) {
  if (error.name === "TimeoutError") {
    return "timeout";
  }
  return /^(http \d+|blocked)$/.test(error.message) ? error.message : "bad answer";
}

async function transit(env, ctx, origin) {
  const { stops, tramUrl, busUrl } = readConfig(env);
  if (!stops) {
    return reply("bad config\n", 500);
  }
  const load = {
    tram: async (id) =>
      parseTram(JSON.parse(await text(await get(`${tramUrl}/${id}.json`, { accept: "application/json" }), SMALL))),
    bus: async (id) => parseBus(await text(await get(`${busUrl}?poste=${id}`), SMALL)),
  };
  const answers = await Promise.all(
    stops.map(async (stop) => {
      try {
        const { data } = await cached(origin, ctx, `${stop.kind}/${stop.id}`, TRANSIT, () => load[stop.kind](stop.id));
        return { ...stop, ...data };
      } catch (e) {
        return { ...stop, error: reason(e) };
      }
    }),
  );
  return reply(transitText(Date.now(), answers));
}

async function photos(env) {
  const found = [];
  let cursor;
  do {
    // R2 lists the names in order, up to 1000 at a time.
    const page = await env.PHOTOS.list({ cursor });
    found.push(...page.objects.filter(isPhoto));
    cursor = page.truncated ? page.cursor : undefined;
  } while (cursor && found.length < MAX_PHOTOS);
  return reply(photosText(found.slice(0, MAX_PHOTOS)));
}

async function photo(env, name) {
  const object = isPhotoName(name) ? await env.PHOTOS.get(name) : null;
  if (!object) {
    return reply("not found\n", 404);
  }
  if (!isPhoto(object)) {
    await object.body.cancel();
    return reply("not found\n", 404);
  }
  return new Response(object.body, {
    headers: {
      "content-type": "application/octet-stream",
      "content-length": String(object.size),
      "cache-control": "no-store",
    },
  });
}

// A robot's recordings, in their own private bucket. A robot only sees and
// writes under its own name.
async function listRecordings(env, robot) {
  const found = [];
  let cursor;
  do {
    const page = await env.RECORDINGS.list({ prefix: `${robot}/`, cursor });
    found.push(...page.objects);
    cursor = page.truncated ? page.cursor : undefined;
  } while (cursor && found.length < MAX_RECORDINGS);
  return found.slice(0, MAX_RECORDINGS);
}

async function recording(env, robot, id) {
  const object = isRecordingId(id) ? await env.RECORDINGS.get(recordingKey(robot, id)) : null;
  if (!object) {
    return reply("not found\n", 404);
  }
  return new Response(object.body, {
    headers: {
      "content-type": "application/octet-stream",
      "content-length": String(object.size),
      "cache-control": "no-store",
    },
  });
}

async function saveRecording(request, env, robot, id) {
  // The length the client says, then the bytes that really come.
  if (Number(request.headers.get("content-length")) > REC_MAX_BYTES) {
    await request.body?.cancel();
    return reply("too big\n", 413);
  }
  let data;
  try {
    data = await bytes(request, REC_MAX_BYTES);
  } catch {
    return reply("too big\n", 413);
  }
  const problem = recordingProblem(data);
  if (problem) {
    return reply(`bad recording: ${problem}\n`, 400);
  }
  const key = recordingKey(robot, id);
  // A new one needs room. The same id again only replaces itself.
  if (!(await env.RECORDINGS.head(key)) && (await listRecordings(env, robot)).length >= MAX_RECORDINGS) {
    return reply("full\n", 507);
  }
  await env.RECORDINGS.put(key, data, { httpMetadata: { contentType: "application/octet-stream" } });
  console.log(JSON.stringify({ message: "recording saved", robot, id, bytes: data.byteLength }));
  return reply(recordingSavedText(id, data.byteLength));
}

export default {
  async fetch(request, env, ctx) {
    const robot = await resolveRobot(request.headers.get("X-Robot-Token") || "", env);
    if (!robot) {
      return reply("forbidden\n", 403);
    }
    const { origin, pathname } = new URL(request.url);
    const id = pathname.startsWith("/recordings/") ? pathname.slice("/recordings/".length) : null;
    // The only thing a robot can send: a recording.
    if (request.method === "POST" && id !== null && isRecordingId(id)) {
      try {
        return await saveRecording(request, env, robot, id);
      } catch (e) {
        console.error(JSON.stringify({ message: "request failed", path: "/recordings/", error: String(e) }));
        return reply("error\n", 500);
      }
    }
    if (request.method !== "GET") {
      return reply("only GET\n", 405);
    }
    try {
      if (pathname === "/weather") {
        return await weather(env, ctx, origin);
      }
      if (pathname === "/transit") {
        return await transit(env, ctx, origin);
      }
      if (pathname === "/photos") {
        return await photos(env);
      }
      if (pathname.startsWith("/photos/")) {
        return await photo(env, pathname.slice("/photos/".length));
      }
      if (pathname === "/recordings") {
        return reply(recordingsText(await listRecordings(env, robot)));
      }
      if (id !== null) {
        return await recording(env, robot, id);
      }
    } catch (e) {
      console.error(JSON.stringify({ message: "request failed", path: pathname, error: String(e) }));
      return reply("error\n", 500);
    }
    return reply("not found\n", 404);
  },
};
