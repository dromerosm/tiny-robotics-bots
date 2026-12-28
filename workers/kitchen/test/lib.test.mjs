import { test } from "node:test";
import assert from "node:assert/strict";
import * as lib from "../src/lib.js";
import { fixture, cap, tar, NOW, LAT, LON } from "./helpers.mjs";

const json = (name) => JSON.parse(fixture(name));

test("ascii: folds accents, drops the rest, keeps one line", () => {
  assert.equal(lib.ascii("Añó  Pingüino\n ÁÉÍÓÚ ç"), "Ano Pinguino AEIOU c");
  assert.equal(lib.ascii("N.º 5 – 3€ 😀"), "N. 5 3");
  assert.equal(lib.ascii(null), "");
  assert.equal(lib.lastField("😀"), "-");
  assert.equal(lib.field("CI 1"), "CI1");
  assert.equal(lib.field(""), "-");
});

test("int: scales, rounds, and gives - for a missing value", () => {
  assert.equal(lib.int("0.4", 10), "4");
  assert.equal(lib.int("1,2", 10), "12");
  assert.equal(lib.int(-0.4), "0");
  assert.equal(lib.int(-3.6), "-4");
  assert.equal(lib.int(0), "0");
  for (const missing of ["", " ", null, undefined, "x"]) {
    assert.equal(lib.int(missing), "-");
  }
});

test("time: Madrid, in winter and in summer", () => {
  assert.equal(lib.localStamp(NOW), "2026-12-28T14:05");
  assert.equal(lib.localStamp(Date.parse("2026-07-01T22:30:00Z")), "2026-07-02T00:30");
  assert.equal(lib.parseTime("2026-12-28T12:00:00+0000"), Date.parse("2026-12-28T12:00:00Z"));
  assert.equal(lib.parseTime("2026-12-28T12:00:00+01:00"), Date.parse("2026-12-28T11:00:00Z"));
  assert.ok(Number.isNaN(lib.parseTime(undefined)));
});

test("icon: every AEMET code of the map, and -n only on clear, few and partly", () => {
  const map = {
    clear: [11],
    few: [12, 17],
    partly: [13],
    cloudy: [14, 15],
    overcast: [16],
    drizzle: [43, 44, 45, 46],
    rain: [23, 24, 25, 26],
    snow: [33, 34, 35, 36, 71, 72, 73, 74],
    storm: [51, 52, 53, 54, 61, 62, 63, 64],
    fog: [81, 82],
    haze: [83],
  };
  for (const [name, codes] of Object.entries(map)) {
    const night = ["clear", "few", "partly"].includes(name) ? `${name}-n` : name;
    for (const code of codes) {
      assert.equal(lib.icon(String(code)), name);
      assert.equal(lib.icon(`${code}n`), night);
    }
  }
  for (const bad of ["", null, undefined, "99", "27", "1", "constructor"]) {
    assert.equal(lib.icon(bad), "-");
  }
});

test("wind: Spanish names and degrees", () => {
  const es = ["N", "NE", "E", "SE", "S", "SO", "O", "NO", "C", "", undefined];
  assert.deepEqual(es.map(lib.windDir), ["N", "NE", "E", "SE", "S", "SW", "W", "NW", "-", "-", "-"]);
  const degrees = [0, 22, 23, 90, 135, 180, 225, 270, 317, 338, 360, null];
  assert.deepEqual(degrees.map(lib.degreesDir), ["N", "N", "NE", "E", "SE", "S", "SW", "W", "NW", "N", "N", "-"]);
});

test("probPeriod: each hour to its 6-hour period", () => {
  const of = (...hours) => hours.map(lib.probPeriod);
  assert.deepEqual(of(1, 6), ["0107", "0107"]);
  assert.deepEqual(of(7, 12), ["0713", "0713"]);
  assert.deepEqual(of(13, 18), ["1319", "1319"]);
  assert.deepEqual(of(19, 23, 0), ["1901", "1901", "1901"]);
});

test("hourly: the values of an hour", () => {
  const { sun, hours } = lib.parseHourly(json("hourly.json"));
  assert.deepEqual(sun["2026-12-28"], ["08:38", "17:55"]);
  const line = (date, hour) => lib.hourLine(hours.find((h) => h.date === date && h.hour === hour));
  assert.equal(line("2026-12-28", "07"), "h 2026-12-28 07 few-n - - 0 0 - - - -"); // no temperature yet
  assert.match(line("2026-12-28", "14"), /^h 2026-12-28 14 few 15 15 0 0 \d+ NW \d+ \d+$/);
  assert.equal(line("2026-12-29", "00"), "h 2026-12-29 00 clear-n 11 11 0 0 25 W 37 75");
  assert.equal(hours.at(-1).date + hours.at(-1).hour, "2026-12-3006");
});

test("hourly: trace of rain, tenths, and hour 00 takes the day before's probability", () => {
  const day = (fecha, prob, rain) => ({
    fecha,
    estadoCielo: [{ value: "43", periodo: "00" }],
    temperatura: [{ value: "-2", periodo: "00" }],
    precipitacion: [{ value: rain, periodo: "00" }],
    probPrecipitacion: [{ value: prob, periodo: "1901" }],
    vientoAndRachaMax: [
      { value: "20", periodo: "00" },
      { direccion: ["C"], velocidad: ["0"], periodo: "00" },
    ],
  });
  const dia = [day("2026-12-28T00:00:00", "35", "Ip"), day("2026-12-29T00:00:00", "90", "1.2")];
  const { hours } = lib.parseHourly([{ prediccion: { dia } }]);
  assert.equal(lib.hourLine(hours[0]), "h 2026-12-28 00 drizzle -2 - 0 - 0 - 20 -");
  assert.equal(lib.hourLine(hours[1]), "h 2026-12-29 00 drizzle -2 - 12 35 0 - 20 -");
});

test("daily: today without 00-24, calm days, days with one value", () => {
  assert.deepEqual(lib.parseDaily(json("daily.json")).map(lib.dayLine), [
    "d 2026-12-28 few 10 16 0 30 NW 50 1 65 80",
    "d 2026-12-29 few 5 15 0 25 NW 45 1 55 95",
    "d 2026-12-30 cloudy 3 11 0 10 N - 1 70 100",
    "d 2026-12-31 partly 4 13 10 15 W - 1 40 95",
    "d 2027-01-01 drizzle 3 13 55 15 W - 1 55 80",
    "d 2027-01-02 rain 5 12 75 10 W - - 70 100",
    "d 2027-01-03 partly 2 11 45 15 NW - - 65 100",
  ]);
});

test("daily: without 00-24 the probability is the highest one", () => {
  const probPrecipitacion = [
    { value: "", periodo: "00-24" },
    { value: 20, periodo: "00-12" },
    { value: 60, periodo: "12-24" },
  ];
  const [day] = lib.parseDaily([{ prediccion: { dia: [{ fecha: "2026-12-28T00:00:00", probPrecipitacion }] } }]);
  assert.equal(lib.dayLine(day), "d 2026-12-28 - - - 60 - - - - - -");
});

test("observation: the last record", () => {
  const line = lib.nowLine(lib.parseObservation(json("observation.json")));
  assert.equal(line, "now 13:00 155 67 33 NW 57 1027 0 SAMPLETOWN AIRPORT");
  const bare = lib.parseObservation([{ fint: "2026-12-28T12:00:00+0000" }]);
  assert.equal(lib.nowLine(bare), "now 13:00 - - - - - - - -");
});

test("a bad AEMET shape throws", () => {
  for (const bad of [null, {}, [], [{}], [{ prediccion: { dia: [] } }]]) {
    assert.throws(() => lib.parseHourly(bad));
    assert.throws(() => lib.parseDaily(bad));
    assert.throws(() => lib.parseObservation(bad));
  }
});

test("untar: names, sizes, padding; anything else throws", () => {
  const files = lib.untar(tar(["abc", "x".repeat(512), ""]));
  assert.deepEqual(files.map((f) => [f.name, f.data.length]), [["Z_CAP_0.xml", 3], ["Z_CAP_1.xml", 512], ["Z_CAP_2.xml", 0]]);
  assert.equal(new TextDecoder().decode(files[0].data), "abc");
  assert.deepEqual(lib.untar(tar([])), []);
  assert.throws(() => lib.untar(new TextEncoder().encode("<html>".repeat(200))), /bad tar/);
  assert.throws(() => lib.untar(new TextEncoder().encode("{}")), /bad tar/);
  assert.throws(() => lib.untar(new Uint8Array()), /bad tar/);
  assert.throws(() => lib.untar(tar(["x".repeat(2000)]).subarray(0, 1024)), /bad tar/);
});

test("inPolygon: inside, outside, and a concave shape", () => {
  const l = "0,0 0,4 4,4 4,2 2,2 2,0 0,0";
  assert.equal(lib.inPolygon(1, 1, l), true);
  assert.equal(lib.inPolygon(3, 3, l), true);
  assert.equal(lib.inPolygon(3, 1, l), false);
  assert.equal(lib.inPolygon(5, 1, l), false);
  assert.equal(lib.inPolygon(1, 1, ""), false);
});

test("warnings: only the yellow one around the point", () => {
  const bytes = tar([cap(), cap({ outside: true }), cap({ level: "verde" })]);
  const found = lib.parseWarnings(bytes, LAT, LON);
  assert.deepEqual(found.map(lib.warningLine), [
    "w yellow wind 2026-12-29T06:00 2026-12-29T17:59 Moderate wind warning: Maximum gust 80 km/h (40%-70%)",
  ]);
});

test("warnings: levels and kinds", () => {
  const one = (o) => lib.parseCap(cap(o), LAT, LON)[0];
  assert.equal(one({ level: "naranja" }).level, "orange");
  assert.equal(one({ level: "rojo" }).level, "red");
  const kinds = {
    wind: ["VI"], rain: ["PR", "PA"], snow: ["NE"], storm: ["TO"], heat: ["TA", "AT"], cold: ["TM", "BT"],
    fog: ["NI"], avalanche: ["AL"], coast: ["CO"], thaw: ["DH"], dust: ["PO", "VS"], other: ["ZZ"],
  };
  for (const [kind, codes] of Object.entries(kinds)) {
    for (const code of codes) {
      assert.equal(one({ code: `${code};Algo` }).kind, kind);
    }
  }
});

test("warnings: text without details, cut at 90, Spanish when there is no English", () => {
  const text = (o) => lib.parseCap(cap(o), LAT, LON)[0].text;
  assert.equal(text({ detail: "", chance: "" }), "Moderate wind warning");
  assert.equal(text({ event: "Wind &amp; dust", detail: "", chance: "" }), "Wind & dust");
  assert.equal(text({ event: "x".repeat(200) }).length, 90);
  assert.equal(text({ languages: ["es-ES"] }), "Aviso de nivel amarillo: Racha maxima 80 km/h (40%-70%)");
});

test("warnings: a cancelled one is dropped, a bad time throws", () => {
  assert.deepEqual(lib.parseCap(cap({ msgType: "Cancel" }), LAT, LON), []);
  assert.throws(() => lib.parseCap(cap({ expires: "soon" }), LAT, LON), /bad warning time/);
});

test("tram: sorted, at most 4; no destinos means no trams", () => {
  const d = (minutos) => ({ linea: "L1", destino: "NORTH END", minutos });
  const stop = lib.parseTram({ title: "MAIN SQUARE", destinos: [d(12), d(3), d(20), d(0), d(30)] });
  assert.equal(stop.title, "MAIN SQUARE");
  assert.deepEqual(stop.arrivals.map((a) => a.minutes), [0, 3, 12, 20]);
  assert.deepEqual(lib.parseTram({ title: "MAIN SQUARE" }).arrivals, []);
  assert.throws(() => lib.parseTram({ status: 400 }), /bad answer/);
  assert.throws(() => lib.parseTram(null), /bad answer/);
});

test("bus: rows sorted by minutes, no estimate last", () => {
  assert.deepEqual(lib.parseBus(fixture("bus.html")), {
    title: "Poste 2002",
    arrivals: [
      { line: "25", minutes: 2, destination: "OLD TOWN" },
      { line: "51", minutes: 8, destination: "PABELLÓN DEL RÍO" },
      { line: "25", minutes: 17, destination: "OLD TOWN" },
      { line: "N 6", minutes: null, destination: "ESPANA & SUR" },
    ],
  });
});

test("hostile sources: no extra lines, no huge numbers, no slow page", () => {
  // A date with a line break in it cannot add an "end" line: the day is dropped.
  const daily = json("daily.json");
  const days = daily[0].prediccion.dia.length;
  daily[0].prediccion.dia[1].fecha = "9\nend\nxxxx";
  assert.equal(lib.parseDaily(daily).length, days - 1);
  const hourly = json("hourly.json");
  hourly[0].prediccion.dia[0].fecha = "2026-12-28\nend";
  assert.ok(lib.parseHourly(hourly).hours.every((h) => /^\d{4}-\d\d-\d\d$/.test(h.date)));
  // Whatever gets into a line, a control character in it becomes a space.
  const text = lib.weatherText({ now: NOW, place: "A", daily: [{ date: "2099-01-01\nend", icon: "x\ry" }], warnings: [] });
  assert.deepEqual(text.split("\n").filter((l) => l === "end").length, 1);
  assert.ok(!/[\r\x00]/.test(text));
  // Numbers no instrument gives.
  assert.equal(lib.int("2147483647"), "-");
  assert.equal(lib.int("-2147483648"), "-");
  assert.equal(lib.int("20000", 10), "-");
  assert.equal(lib.int("100000"), "100000");
  // 60,000 unfinished rows took 7 s with the old pattern.
  const start = performance.now();
  assert.deepEqual(lib.parseBus("<h4>x</h4>" + "<tr".repeat(60000)), { title: "x", arrivals: [] });
  assert.deepEqual(lib.parseBus("<h4>x</h4>" + '<tr class="digital">'.repeat(3000)), { title: "x", arrivals: [] });
  assert.ok(performance.now() - start < 500, "the bus page parser is slow");
});

test("bus: a stop with nothing coming, the firewall page, and anything else", () => {
  const empty = '<h4>Poste 2002</h4><tr class="digital">\n<td colspan="3">Sin estimacion</td></tr>';
  assert.deepEqual(lib.parseBus(empty), { title: "Poste 2002", arrivals: [] });
  assert.throws(() => lib.parseBus("<title>Request Rejected</title>"), /^Error: blocked$/);
  assert.throws(() => lib.parseBus("<html></html>"), /bad answer/);
});

test("weather text: starts at this hour and today, drops expired warnings, sorts by onset", () => {
  const w = (onset, expires, text) => ({ level: "red", kind: "rain", onset, expires, text });
  const text = lib.weatherText({
    now: NOW,
    place: "Sámpletown",
    stale: false,
    observation: null,
    hourly: lib.parseHourly(json("hourly.json")),
    daily: [{ date: "2026-12-27" }, ...lib.parseDaily(json("daily.json"))],
    warnings: [w(NOW + 9e6, NOW + 9e7, "second"), w(NOW - 9e6, NOW, "expired"), w(NOW - 9e6, NOW + 6e4, "first")],
  });
  const lines = text.split("\n");
  assert.deepEqual(lines.slice(0, 4), ["kitchen 1 weather", "at 2026-12-28T14:05", "place Sampletown", "sun 08:38 17:55"]);
  assert.match(lines[4], /^h 2026-12-28 14 /);
  assert.equal(lines.filter((l) => l.startsWith("h ")).length, 10 + 24 + 7);
  assert.equal(lines.filter((l) => l.startsWith("d ")).length, 7);
  assert.deepEqual(lines.filter((l) => l.startsWith("w ")).map((l) => l.split(" ").at(-1)), ["first", "second"]);
  assert.deepEqual(lines.slice(-2), ["end", ""]);
});

test("weather text: 48 hours and 8 warnings at most; stale; nothing else needed", () => {
  const hours = Array.from({ length: 72 }, (_, i) => ({ date: `2026-12-${29 + Math.floor(i / 24)}`, hour: "00" }));
  const warnings = Array.from({ length: 12 }, () => ({ onset: NOW, expires: NOW + 6e4, text: "x" }));
  const full = lib.weatherText({ now: NOW, place: "A", hourly: { sun: {}, hours }, warnings }).split("\n");
  assert.equal(full.filter((l) => l.startsWith("h ")).length, 48);
  assert.equal(full.filter((l) => l.startsWith("w ")).length, 8);
  assert.equal(
    lib.weatherText({ now: NOW, stale: true }),
    "kitchen 1 weather\nat 2026-12-28T14:05\nstale 1\nplace -\nwarnings unknown\nend\n",
  );
  // Warnings that were read and are none: no such line.
  assert.equal(lib.weatherText({ now: NOW, warnings: [] }), "kitchen 1 weather\nat 2026-12-28T14:05\nplace -\nend\n");
});

test("transit text: every kind of line, the name from the config first", () => {
  const text = lib.transitText(NOW, [
    { kind: "tram", id: "1001", title: "MAIN SQUARE", arrivals: [{ line: "L1", minutes: 3, destination: "NORTH END" }] },
    { kind: "bus", id: "2002", name: "High Street 36", title: "Poste 2002", arrivals: [{ line: "N 6", minutes: null, destination: "RÍO" }] },
    { kind: "bus", id: "2003", error: "timeout" },
  ]);
  assert.equal(
    text,
    "kitchen 1 transit\nat 14:05\ns tram 1001 MAIN SQUARE\na L1 3 NORTH END\n" +
      "s bus 2002 High Street 36\na N6 - RIO\ns bus 2003 -\ne timeout\nend\n",
  );
});

test("photos: names and sizes", () => {
  for (const good of ["beach-01.565", "a.565", `${"a".repeat(40)}.565`]) {
    assert.ok(lib.isPhotoName(good));
  }
  for (const bad of ["Beach.565", "a.jpg", ".565", "../a.565", "a/b.565", "a.565\n", `${"a".repeat(41)}.565`]) {
    assert.ok(!lib.isPhotoName(bad));
  }
  assert.ok(lib.isPhoto({ key: "a.565", size: 153600 }));
  assert.ok(!lib.isPhoto({ key: "a.565", size: 153599 }));
  assert.equal(lib.photosText([{ key: "a.565", size: 153600 }]), "kitchen 1 photos\np a.565 153600\nend\n");
});

test("config: each part is checked", () => {
  const good = {
    place: "S", municipio: "28079", station: "3195", area: "72", lat: LAT, lon: LON,
    bus_url: "https://bus.example.com/times.php", stops: [{ kind: "bus", id: 2002 }],
  };
  const read = (o) => lib.readConfig({ CONFIG: JSON.stringify({ ...good, ...o }) });
  assert.equal(read({}).weather.municipio, "28079");
  assert.deepEqual(read({}).stops, [{ kind: "bus", id: "2002", name: undefined }]);
  for (const bad of [{ municipio: "../x" }, { station: "a/b" }, { area: "" }, { lat: "40" }, { lon: null }]) {
    assert.equal(read(bad).weather, null);
    assert.ok(read(bad).stops);
  }
  for (const stops of [undefined, {}, [{ kind: "boat", id: "1" }], [{ kind: "bus", id: "1&x=2" }], [null]]) {
    assert.equal(read({ stops }).stops, null);
  }
  // A stop needs the address of its kind, and the address must be https.
  assert.equal(read({ stops: [{ kind: "tram", id: "1" }] }).stops, null);
  for (const bus_url of [undefined, "http://bus.example.com/t", "https://bus.example.com/t?x=1", "https://user@bus.example.com/"]) {
    assert.equal(read({ bus_url }).stops, null);
  }
  assert.equal(read({ tram_url: "https://tram.example.com/stops/" }).tramUrl, "https://tram.example.com/stops");
  const none = { weather: null, stops: null, tramUrl: null, busUrl: null };
  assert.deepEqual(lib.readConfig({}), none);
  assert.deepEqual(lib.readConfig({ CONFIG: "{" }), none);
});

test("tokens: the right one names the robot, anything else gives null", async () => {
  const env = { ROBOT_TOKENS: JSON.stringify({ kitchen: "a".repeat(48), other: "b".repeat(48), "bad name": "c", empty: "" }) };
  assert.equal(await lib.resolveRobot("a".repeat(48), env), "kitchen");
  assert.equal(await lib.resolveRobot("b".repeat(48), env), "other");
  for (const bad of ["a".repeat(47), "a".repeat(49), "c", "", undefined]) {
    assert.equal(await lib.resolveRobot(bad, env), null);
  }
  for (const ROBOT_TOKENS of [undefined, "{", "[]", "null", '"x"']) {
    assert.equal(await lib.resolveRobot("a", { ROBOT_TOKENS }), null);
  }
});
