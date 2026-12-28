// The Worker's pure parts: the parsers of each source, the text lines the
// board reads, the robot tokens and the configuration. No runtime imports, so
// the tests run in Node. The routes and the fetches are in index.js.

export const TIME_ZONE = "Europe/Madrid";
export const MAX_HOURS = 48;
export const MAX_DAYS = 7;
export const MAX_WARNINGS = 8;
export const MAX_WARNING_TEXT = 90;
export const MAX_ARRIVALS = 4;
export const MAX_PHOTOS = 100;
export const PHOTO_BYTES = 320 * 240 * 2; // RGB565

// ---------------------------------------------------------------------------
// Text and numbers. The board has an ASCII font and splits lines on spaces.

// Pure ASCII on one line: accents folded, anything else dropped.
export function ascii(text) {
  return String(text ?? "")
    .normalize("NFD")
    .replace(/\s+/g, " ")
    .replace(/[^\x20-\x7e]/g, "")
    .replace(/ +/g, " ")
    .trim();
}

// Free text, only for the last field of a line.
export function lastField(text) {
  return ascii(text) || "-";
}

// One field in the middle of a line: no spaces inside.
export function field(text) {
  return ascii(text).replace(/ /g, "") || "-";
}

// A number, or null when AEMET leaves it empty.
export function num(value) {
  if (value === null || value === undefined || String(value).trim() === "") {
    return null;
  }
  const n = Number(String(value).replace(",", "."));
  return Number.isFinite(n) ? n : null;
}

// An integer for the board, after the scale (10 for tenths, 3.6 for m/s).
export function int(value, scale = 1) {
  const n = num(value);
  // No reading is near a million. One that is, is a mistake at the source.
  return n === null || Math.abs(n * scale) > 100000 ? "-" : String(Math.round(n * scale));
}

// ---------------------------------------------------------------------------
// Time. Everything the board gets is local time.

const LOCAL = new Intl.DateTimeFormat("en-GB", {
  timeZone: TIME_ZONE,
  hourCycle: "h23",
  year: "numeric",
  month: "2-digit",
  day: "2-digit",
  hour: "2-digit",
  minute: "2-digit",
});

// "YYYY-MM-DDTHH:MM" in local time.
export function localStamp(ms) {
  const p = {};
  for (const { type, value } of LOCAL.formatToParts(ms)) {
    p[type] = value;
  }
  return `${p.year}-${p.month}-${p.day}T${p.hour}:${p.minute}`;
}

// AEMET writes "+0000" in the observations. ISO 8601 as JavaScript defines it
// needs "+00:00".
export function parseTime(text) {
  return Date.parse(String(text ?? "").trim().replace(/([+-]\d\d)(\d\d)$/, "$1:$2"));
}

// ---------------------------------------------------------------------------
// Sky and wind.

const SKY = {
  11: "clear",
  12: "few",
  13: "partly",
  14: "cloudy",
  15: "cloudy",
  16: "overcast",
  17: "few",
  81: "fog",
  82: "fog",
  83: "haze",
};
const SKY_RANGES = [
  [23, 26, "rain"],
  [33, 36, "snow"],
  [43, 46, "drizzle"],
  [51, 54, "storm"],
  [61, 64, "storm"],
  [71, 74, "snow"],
];
const HAS_NIGHT = new Set(["clear", "few", "partly"]);

// AEMET's estadoCielo code ("12", "12n") to the board's icon name.
export function icon(code) {
  const m = /^(\d\d)(n?)$/.exec(String(code ?? "").trim());
  if (!m) {
    return "-";
  }
  const n = Number(m[1]);
  const name = SKY[n] ?? SKY_RANGES.find(([from, to]) => n >= from && n <= to)?.[2];
  if (!name) {
    return "-";
  }
  return m[2] && HAS_NIGHT.has(name) ? `${name}-n` : name;
}

const DIRS = { N: "N", NE: "NE", E: "E", SE: "SE", S: "S", SO: "SW", O: "W", NO: "NW" };
const COMPASS = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"];

// AEMET's Spanish direction to English. Calm ("C") or empty: "-".
export function windDir(dir) {
  return DIRS[String(dir ?? "").trim().toUpperCase()] ?? "-";
}

// Degrees to one of the 8 compass points.
export function degreesDir(degrees) {
  const n = num(degrees);
  return n === null ? "-" : COMPASS[((Math.round(n / 45) % 8) + 8) % 8];
}

// ---------------------------------------------------------------------------
// AEMET JSON: each parser keeps only what the board needs. The result goes to
// the cache as JSON. They throw on an unexpected shape, so a bad answer counts
// as a failed refresh.

function days(json) {
  const list = json?.[0]?.prediccion?.dia;
  if (!Array.isArray(list) || list.length === 0) {
    throw new Error("bad forecast");
  }
  return list;
}

// "2026-12-28" from "2026-12-28T00:00:00", or "" for anything else: the date
// goes into a line of the answer as it is.
const dateOf = (day) => /^\d{4}-\d\d-\d\d/.exec(String(day?.fecha ?? ""))?.[0] ?? "";
const at = (list, period) => (list ?? []).find((e) => e.periodo === period);

// The 6-hour period of an hour: 01-06 "0107", 07-12 "0713", 13-18 "1319",
// 19-23 "1901". Hour 00 is in the "1901" of the day before.
export function probPeriod(hour) {
  if (hour === 0 || hour >= 19) {
    return "1901";
  }
  return hour >= 13 ? "1319" : hour >= 7 ? "0713" : "0107";
}

// The hourly forecast: { sun: {date: [rise, set]}, hours: [...] }.
export function parseHourly(json) {
  const sun = {};
  const hours = [];
  let before = null;
  for (const day of days(json)) {
    const date = dateOf(day);
    if (!date) {
      continue;
    }
    sun[date] = [day.orto, day.ocaso].map((t) => (/^\d\d:\d\d$/.test(t ?? "") ? t : "-"));
    for (let h = 0; h < 24; h++) {
      const hour = String(h).padStart(2, "0");
      const sky = at(day.estadoCielo, hour)?.value;
      const temp = at(day.temperatura, hour)?.value;
      if (num(temp) === null && !sky) {
        continue; // before the first hour of the forecast, or after the last
      }
      // One list, two kinds of entries for each hour: the wind and the gust.
      const wind = (day.vientoAndRachaMax ?? []).filter((e) => e.periodo === hour);
      const mean = wind.find((e) => e.velocidad);
      const gust = wind.find((e) => "value" in e);
      const rain = at(day.precipitacion, hour)?.value;
      const probDay = h === 0 ? before : day;
      hours.push({
        date,
        hour,
        icon: icon(sky),
        temp: int(temp),
        feels: int(at(day.sensTermica, hour)?.value),
        rain: rain === "Ip" ? "0" : int(rain, 10), // "Ip": a trace
        prob: int(at(probDay?.probPrecipitacion, probPeriod(h))?.value),
        wind: int(mean?.velocidad?.[0]),
        dir: windDir(mean?.direccion?.[0]),
        gust: int(gust?.value),
        humidity: int(at(day.humedadRelativa, hour)?.value),
      });
    }
    before = day;
  }
  if (hours.length === 0) {
    throw new Error("empty forecast");
  }
  return { sun, hours };
}

// The highest value of a list, or null.
function highest(list) {
  const values = (list ?? []).map((e) => num(e.value)).filter((n) => n !== null);
  return values.length ? Math.max(...values) : null;
}

// The daily forecast. A day has values for several periods, and the whole day
// ("00-24") is often empty for today. The last days have one value and no
// period.
export function parseDaily(json) {
  return days(json).map((day) => {
    const whole = (list) => (list ?? []).find((e) => e.periodo === "00-24" && String(e.value ?? "") !== "");
    const sky = whole(day.estadoCielo) ?? (day.estadoCielo ?? []).find((e) => e.value);
    let wind = null;
    for (const e of day.viento ?? []) {
      // An empty direction means no data. Calm is "C".
      if (e.direccion && num(e.velocidad) !== null && (!wind || num(e.velocidad) > num(wind.velocidad))) {
        wind = e;
      }
    }
    return {
      date: dateOf(day),
      icon: icon(sky?.value),
      min: int(day.temperatura?.minima),
      max: int(day.temperatura?.maxima),
      prob: int(whole(day.probPrecipitacion)?.value ?? highest(day.probPrecipitacion)),
      wind: int(wind?.velocidad),
      dir: windDir(wind?.direccion),
      gust: int(highest(day.rachaMax)),
      uv: int(day.uvMax),
      humidityMin: int(day.humedadRelativa?.minima),
      humidityMax: int(day.humedadRelativa?.maxima),
    };
  }).filter((d) => d.date);
}

// The last observation of the station.
export function parseObservation(json) {
  const last = Array.isArray(json) ? json.at(-1) : null;
  const time = parseTime(last?.fint);
  if (Number.isNaN(time)) {
    throw new Error("bad observation");
  }
  return {
    time,
    temp: int(last.ta, 10),
    humidity: int(last.hr),
    wind: int(last.vv, 3.6),
    dir: degreesDir(last.dv),
    gust: int(last.vmax, 3.6),
    pressure: int(last.pres_nmar),
    rain: int(last.prec, 10),
    name: lastField(last.ubi),
  };
}

// ---------------------------------------------------------------------------
// AEMET warnings: a tar of CAP 1.2 XML files.

// The files of a tar: [{ name, data }]. Throws if it is not a tar, so that a
// broken answer is never read as "no warnings".
export function untar(bytes) {
  const text = (from, length) => new TextDecoder().decode(bytes.subarray(from, from + length)).replace(/\0.*$/s, "");
  const files = [];
  let pos = 0;
  while (pos + 512 <= bytes.length && bytes[pos] !== 0) {
    const size = parseInt(text(pos + 124, 12).trim(), 8);
    if (text(pos + 257, 5) !== "ustar" || !(size >= 0) || pos + 512 + size > bytes.length) {
      throw new Error("bad tar");
    }
    const type = bytes[pos + 156];
    if (type === 0x30 || type === 0) {
      files.push({ name: text(pos, 100), data: bytes.subarray(pos + 512, pos + 512 + size) });
    }
    pos += 512 + Math.ceil(size / 512) * 512;
  }
  if (pos === 0 && bytes[0] !== 0) {
    throw new Error("bad tar");
  }
  return files;
}

function unescapeXml(text) {
  return text
    .replace(/&#(x?)([0-9a-f]+);/gi, (all, hex, code) => {
      const n = parseInt(code, hex ? 16 : 10);
      return n <= 0x10ffff ? String.fromCodePoint(n) : "";
    })
    .replace(/&lt;/g, "<")
    .replace(/&gt;/g, ">")
    .replace(/&quot;/g, '"')
    .replace(/&apos;/g, "'")
    .replace(/&amp;/g, "&");
}

// The raw contents of every <name> in the XML. CAP has no nested elements with
// the same name.
function elements(xml, name) {
  return [...xml.matchAll(new RegExp(`<${name}(?:\\s[^>]*)?>([\\s\\S]*?)</${name}>`, "g"))].map((m) => m[1]);
}

const element = (xml, name) => unescapeXml(elements(xml, name)[0] ?? "").trim();

// The value of the <parameter> or <eventCode> with this valueName.
function named(xml, tag, valueName) {
  const found = elements(xml, tag).find((e) => element(e, "valueName") === valueName);
  return found ? element(found, "value") : "";
}

const LEVELS = { amarillo: "yellow", naranja: "orange", rojo: "red" }; // not "verde"
const KINDS = {
  VI: "wind",
  PR: "rain",
  PA: "rain",
  NE: "snow",
  TO: "storm",
  TA: "heat",
  AT: "heat", // what AEMET really sends for high temperatures
  TM: "cold",
  BT: "cold", // the same, for low temperatures
  NI: "fog",
  AL: "avalanche",
  CO: "coast",
  DH: "thaw",
  PO: "dust",
  VS: "dust", // the same, for dust in the air
};

// Is the point inside the CAP polygon "lat,lon lat,lon ..."? Ray casting.
export function inPolygon(lat, lon, polygon) {
  const points = polygon
    .trim()
    .split(/\s+/)
    .map((p) => p.split(",").map(Number));
  let inside = false;
  for (let i = 0, j = points.length - 1; i < points.length; j = i++) {
    const [latA, lonA] = points[i];
    const [latB, lonB] = points[j];
    if (latA > lat !== latB > lat && lon < ((lonB - lonA) * (lat - latA)) / (latB - latA) + lonA) {
      inside = !inside;
    }
  }
  return inside;
}

// The warnings of one CAP file for this point: no green ones. English text; if
// a file had no English, the Spanish one is better than losing the warning.
export function parseCap(xml, lat, lon) {
  if (element(xml, "msgType") === "Cancel") {
    return [];
  }
  const infos = elements(xml, "info");
  const english = infos.filter((i) => element(i, "language") === "en-GB");
  const warnings = [];
  for (const info of english.length ? english : infos) {
    const level = LEVELS[named(info, "parameter", "AEMET-Meteoalerta nivel").toLowerCase()];
    if (!level || !elements(info, "polygon").some((p) => inPolygon(lat, lon, p))) {
      continue;
    }
    const onset = parseTime(element(info, "onset"));
    const expires = parseTime(element(info, "expires"));
    if (Number.isNaN(onset) || Number.isNaN(expires)) {
      throw new Error("bad warning time");
    }
    const code = named(info, "eventCode", "AEMET-Meteoalerta fenomeno").split(";")[0];
    // "NI;Visibility;200 m" and "40%-70%".
    const detail = named(info, "parameter", "AEMET-Meteoalerta parametro").split(";").slice(1).join(" ");
    const chance = named(info, "parameter", "AEMET-Meteoalerta probabilidad");
    const text = element(info, "event") + (detail ? `: ${detail}` : "") + (chance ? ` (${chance})` : "");
    warnings.push({
      level,
      kind: KINDS[code] ?? "other",
      onset,
      expires,
      text: ascii(text).slice(0, MAX_WARNING_TEXT).trim() || "-",
    });
  }
  return warnings;
}

// Every warning in the tar for this point.
export function parseWarnings(bytes, lat, lon) {
  return untar(bytes).flatMap((f) => parseCap(new TextDecoder().decode(f.data), lat, lon));
}

// ---------------------------------------------------------------------------
// Tram and bus. Both give { title, arrivals: [{ line, minutes, destination }] },
// with minutes null when there is no estimate.

function arrivals(list) {
  return list.sort((a, b) => (a.minutes ?? Infinity) - (b.minutes ?? Infinity)).slice(0, MAX_ARRIVALS);
}

export function parseTram(json) {
  // With no trams coming, the answer has no "destinos" at all.
  if (!json || typeof json.title !== "string" || (json.destinos && !Array.isArray(json.destinos))) {
    throw new Error("bad answer");
  }
  return {
    title: json.title,
    arrivals: arrivals(
      (json.destinos ?? []).map((d) => ({ line: d.linea, minutes: num(d.minutos), destination: d.destino })),
    ),
  };
}

// The text of an HTML cell. The accents go away later, so an entity such as
// &iacute; becomes its plain letter.
function htmlText(html) {
  return unescapeXml(
    html
      .replace(/<[^>]*>/g, " ")
      .replace(/&([a-z])(?:acute|grave|uml|tilde|circ|cedil);/gi, "$1")
      .replace(/&nbsp;/g, " "),
  ).trim();
}

// The operator's page: a heading, and a table with line, destination and time
// ("2 minutos.") in each row. A time without a number means no estimate.
export function parseBus(html) {
  if (/Request Rejected/i.test(html)) {
    throw new Error("blocked"); // its firewall answers 200 with this page
  }
  const heading = /<h4\b[^<>]*>([^<]*)/i.exec(html);
  if (!heading) {
    throw new Error("bad answer");
  }
  // The page is cut at each "<tr" and each "<td", and every piece is looked
  // at once: the time grows with the page's size and no faster, whatever the
  // page holds. (A pattern for the whole row took seconds on a hostile page.)
  const inside = (piece, closing) => {
    const start = piece.indexOf(">");
    const end = piece.toLowerCase().indexOf(closing);
    return start < 0 ? null : { tag: piece.slice(0, start), text: piece.slice(start + 1, end < 0 ? undefined : end) };
  };
  const list = [];
  for (const piece of html.split(/<tr\b/i).slice(1)) {
    const row = inside(piece, "</tr>");
    if (!row || !/class="digital"/i.test(row.tag)) {
      continue;
    }
    const cells = row.text
      .split(/<td\b/i)
      .slice(1)
      .map((cell) => htmlText(inside(cell, "</td>")?.text ?? ""));
    if (cells.length >= 3) {
      const minutes = /\d+/.exec(cells[2]);
      list.push({ line: cells[0], minutes: minutes ? Number(minutes[0]) : null, destination: cells[1] });
    }
  }
  return { title: htmlText(heading[1]), arrivals: arrivals(list) };
}

// ---------------------------------------------------------------------------
// The answers. README.md documents every field: the firmware parses them.

// No line may hold a line break or another control character, wherever its
// text came from: a break would start a new line, and "end" ends the answer.
const body = (what, lines) =>
  [`kitchen 1 ${what}`, ...lines.map((l) => String(l).replace(/[\x00-\x1f\x7f]/g, " ")), "end"].join("\n") + "\n";

export function nowLine(o) {
  const time = localStamp(o.time).slice(11);
  return `now ${time} ${o.temp} ${o.humidity} ${o.wind} ${o.dir} ${o.gust} ${o.pressure} ${o.rain} ${o.name}`;
}

export function hourLine(h) {
  return `h ${h.date} ${h.hour} ${h.icon} ${h.temp} ${h.feels} ${h.rain} ${h.prob} ${h.wind} ${h.dir} ${h.gust} ${h.humidity}`;
}

export function dayLine(d) {
  return `d ${d.date} ${d.icon} ${d.min} ${d.max} ${d.prob} ${d.wind} ${d.dir} ${d.gust} ${d.uv} ${d.humidityMin} ${d.humidityMax}`;
}

export function warningLine(w) {
  return `w ${w.level} ${w.kind} ${localStamp(w.onset)} ${localStamp(w.expires)} ${w.text}`;
}

// Any piece can be null (its source failed): its lines are left out.
export function weatherText({ now, place, stale, observation, hourly, daily, warnings }) {
  const stamp = localStamp(now);
  const today = stamp.slice(0, 10);
  const lines = [`at ${stamp}`];
  if (stale) {
    lines.push("stale 1");
  }
  lines.push(`place ${lastField(place)}`);
  if (observation) {
    lines.push(nowLine(observation));
  }
  if (hourly?.sun[today]) {
    lines.push(`sun ${hourly.sun[today].join(" ")}`);
  }
  const thisHour = stamp.slice(0, 13);
  const hours = (hourly?.hours ?? []).filter((h) => `${h.date}T${h.hour}` >= thisHour);
  lines.push(...hours.slice(0, MAX_HOURS).map(hourLine));
  lines.push(...(daily ?? []).filter((d) => d.date >= today).slice(0, MAX_DAYS).map(dayLine));
  if (warnings) {
    const active = warnings.filter((w) => w.expires > now).sort((a, b) => a.onset - b.onset);
    lines.push(...active.slice(0, MAX_WARNINGS).map(warningLine));
  } else {
    // Not the same as no warnings: the board must not say "none".
    lines.push("warnings unknown");
  }
  return body("weather", lines);
}

// stops: [{ kind, id, name?, title?, arrivals?, error? }], in config order.
export function transitText(now, stops) {
  const lines = [`at ${localStamp(now).slice(11)}`];
  for (const s of stops) {
    lines.push(`s ${s.kind} ${s.id} ${lastField(s.name || s.title)}`);
    if (s.error) {
      lines.push(`e ${lastField(s.error)}`);
      continue;
    }
    lines.push(...s.arrivals.map((a) => `a ${field(a.line)} ${int(a.minutes)} ${lastField(a.destination)}`));
  }
  return body("transit", lines);
}

export function photosText(objects) {
  return body(
    "photos",
    objects.map((o) => `p ${o.key} ${o.size}`),
  );
}

export function isPhotoName(name) {
  return /^[a-z0-9-]{1,40}\.565$/.test(name);
}

export function isPhoto(object) {
  return isPhotoName(object.key) && object.size === PHOTO_BYTES;
}

// ---------------------------------------------------------------------------
// Recordings: what the board's accelerometer felt in a guided session, as a
// .kdr file (tools/door-nn has the format). The board sends one after each
// session; the training tool takes them from here.
export const MAX_RECORDINGS = 200; // for each robot
export const REC_RATE = 50; // readings a second
export const REC_MAX_SAMPLES = REC_RATE * 300; // 5 minutes
export const REC_MAX_EVENTS = 64;
export const REC_MAX_BYTES = 16 + REC_MAX_SAMPLES * 6 + REC_MAX_EVENTS * 8;

// The board makes up the id: 16 hex digits. Sending one again gives the same
// object, so a retry never makes a second copy.
export function isRecordingId(id) {
  return /^[0-9a-f]{16}$/.test(id);
}

export const recordingKey = (robot, id) => `${robot}/${id}.kdr`;

// What is wrong with these bytes as a .kdr file, or null. Only whole files
// of the size their header says are kept.
export function recordingProblem(bytes) {
  if (bytes.byteLength < 16) {
    return "too short";
  }
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  if (view.getUint32(0) !== 0x4b445231) {
    return "not a KDR1 file"; // "KDR1"
  }
  const rate = view.getUint16(4, true);
  const events = view.getUint16(6, true);
  const samples = view.getUint32(8, true);
  if (rate !== REC_RATE) {
    return "wrong rate";
  }
  if (samples < REC_RATE || samples > REC_MAX_SAMPLES) {
    return "wrong number of readings";
  }
  if (events < 1 || events > REC_MAX_EVENTS) {
    return "wrong number of requests";
  }
  if (bytes.byteLength !== 16 + samples * 6 + events * 8) {
    return "wrong size";
  }
  return null;
}

// The oldest first. R2 gives the time each object came in.
export function recordingsText(objects) {
  const rows = objects
    .filter((o) => o.key.endsWith(".kdr"))
    .map((o) => ({ id: o.key.slice(o.key.indexOf("/") + 1, -4), size: o.size, at: new Date(o.uploaded) }))
    .filter((r) => isRecordingId(r.id) && !Number.isNaN(r.at.getTime()))
    .sort((a, b) => a.at - b.at || (a.id < b.id ? -1 : 1));
  return body(
    "recordings",
    rows.map((r) => `r ${r.id} ${r.size} ${r.at.toISOString().slice(0, 19)}Z`),
  );
}

export const recordingSavedText = (id, size) => body("recording", [`saved ${id} ${size}`]);

// ---------------------------------------------------------------------------
// CONFIG (a secret): the place and the stops, as JSON. The ids go into URLs,
// so their shape is checked. Each part is null when it is missing or wrong.
export function readConfig(env) {
  let c = null;
  try {
    c = JSON.parse(env.CONFIG);
  } catch {
    // not set, or not JSON
  }
  const id = (value, shape) => shape.test(String(value ?? ""));
  const weather =
    id(c?.municipio, /^\d{5}$/) &&
    id(c?.station, /^[0-9A-Z]{1,8}$/i) &&
    id(c?.area, /^[0-9a-z]{1,4}$/i) &&
    Number.isFinite(c?.lat) &&
    Number.isFinite(c?.lon);
  // The address of each kind of stop in use: https, with no query of its own.
  const address = (value) => (id(value, /^https:\/\/[a-z0-9.-]+(\/[A-Za-z0-9._~\/-]*)?$/) ? value.replace(/\/$/, "") : null);
  const tramUrl = address(c?.tram_url);
  const busUrl = address(c?.bus_url);
  const stops =
    Array.isArray(c?.stops) &&
    c.stops.every(
      (s) => (s?.kind === "tram" || s?.kind === "bus") && id(s.id, /^\d{1,6}$/) && (s.kind === "tram" ? tramUrl : busUrl),
    );
  return {
    weather: weather
      ? { place: c.place, municipio: c.municipio, station: c.station, area: c.area, lat: c.lat, lon: c.lon }
      : null,
    stops: stops ? c.stops.map((s) => ({ kind: s.kind, id: String(s.id), name: s.name })) : null,
    tramUrl,
    busUrl,
  };
}

// ---------------------------------------------------------------------------
// Robots and their tokens, as in talk-key.
//
// ROBOT_TOKENS (a secret): a JSON object, robot name -> token. The token in
// X-Robot-Token is compared with every entry, always all of them, in constant
// time (SHA-256 of both, then every byte), so the time does not tell which
// entry matched or how long a token is.
const NAME = /^[A-Za-z0-9._-]{1,64}$/;

// The list of [name, token] the Worker accepts. Bad entries are skipped.
export function robotTokens(env) {
  let map = null;
  try {
    map = JSON.parse(env.ROBOT_TOKENS);
  } catch {
    console.log("ROBOT_TOKENS is missing or not JSON");
  }
  if (!map || typeof map !== "object" || Array.isArray(map)) {
    return [];
  }
  return Object.entries(map).filter(([name, token]) => {
    const good = NAME.test(name) && typeof token === "string" && token.length > 0;
    if (!good) {
      console.log("ROBOT_TOKENS: skipped a bad entry", NAME.test(name) ? name : "(bad name)");
    }
    return good;
  });
}

async function sha256(text) {
  return new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(text)));
}

// The robot's name for this token, or null.
export async function resolveRobot(token, env) {
  const given = await sha256(token || "");
  let found = null;
  for (const [name, expected] of robotTokens(env)) {
    const want = await sha256(expected);
    let diff = 0;
    for (let i = 0; i < want.length; i++) {
      diff |= want[i] ^ given[i];
    }
    // No early exit: every entry is compared. The first match wins.
    if (diff === 0 && found === null && token) {
      found = name;
    }
  }
  return found;
}
