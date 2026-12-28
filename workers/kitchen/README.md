# kitchen: weather, transit, photos and recordings for the kitchen board

A small Cloudflare Worker for CoreS3 Lite [07-kitchen](../../cores3-lite/evo-07-kitchen), a board on a fridge. The board asks for the weather, the next trams and buses, and photos. The Worker reads the sources, keeps the AEMET key and answers in short lines of plain text. The board reads them with `sscanf`, so it needs no JSON library.

```
board  -- GET, X-Robot-Token -->  Worker  -- API key -->  AEMET OpenData (weather, warnings)
                                          ------------->  the city's open data tram API, the bus operator's page
                                          ------------->  R2 bucket kitchen-photos (private)
board  -- POST a recording --->   Worker  ------------->  R2 bucket kitchen-recordings (private)
```

| Request | Answer |
| --- | --- |
| `GET /weather` | The last observation, the next 48 hours, 7 days and the active warnings |
| `GET /transit` | The next trams and buses at each stop |
| `GET /photos` | The list of photos |
| `GET /photos/<name>` | One photo: 153600 bytes, 320x240 RGB565 |
| `POST /recordings/<id>` | Keeps a recording of the board's accelerometer |
| `GET /recordings` | The list of this robot's recordings |
| `GET /recordings/<id>` | One recording, as it came |

Every request needs the header `X-Robot-Token`.

| Status | When |
| --- | --- |
| 403 | The token is missing or wrong |
| 400 | `POST /recordings/<id>`: the body is not a whole `.kdr` file |
| 404 | The path, the photo or the recording does not exist |
| 405 | The method is not GET, or it is a POST to anything but `/recordings/<id>` |
| 413 | `POST /recordings/<id>`: the body is larger than 90,528 bytes |
| 507 | `POST /recordings/<id>`: the robot already has 200 recordings |
| 500 | `CONFIG` or the AEMET key is missing or wrong, or the Worker failed |
| 502 | `/weather` only: every source failed and there is no old copy |

## Line format

This is the contract with the firmware. If you change it, change the firmware too.

- The body is pure ASCII. Accents are removed (`á` is `a`, `ñ` is `n`) and any other character is dropped.
- Lines end with `\n`. One space separates the fields.
- A missing value is `-`.
- Free text is always the last field of its line.
- Numbers are integers. Some are tenths, as the tables say.
- Times are local time in `Europe/Madrid`.
- The first line is `kitchen 1 <what>`, where `1` is the version of the format. The last line is `end`. Without `end`, the answer is not complete.

### /weather

```
kitchen 1 weather
at 2026-12-28T14:05
place Sampletown
now 13:00 155 67 33 NW 57 1027 0 SAMPLETOWN AIRPORT
sun 08:38 17:55
h 2026-12-28 14 few 15 15 0 0 19 NW 29 63
d 2026-12-28 few 10 16 0 30 NW 50 1 65 80
w yellow wind 2026-12-29T06:00 2026-12-29T17:59 Moderate wind warning: Maximum gust 80 km/h (40%-70%)
end
```

| Line | Fields, in order |
| --- | --- |
| `at` | When the Worker made the answer |
| `stale` | `1`. Only when a source failed and part of the answer is an old copy |
| `place` | The place name from `CONFIG` (free text) |
| `now` | Time of the observation, temperature (tenths of °C), humidity (%), wind (km/h), wind direction, gust (km/h), pressure at sea level (hPa), rain (tenths of mm), station name (free text) |
| `sun` | Sunrise, sunset |
| `h` | Date, hour (`00` to `23`), icon, temperature (°C), feels like (°C), rain (tenths of mm), chance of rain (%), wind (km/h), wind direction, gust (km/h), humidity (%). Up to 48 lines, from the current hour. AEMET often gives fewer |
| `d` | Date, icon, lowest and highest temperature (°C), chance of rain (%), wind (km/h), wind direction, gust (km/h), UV index, lowest and highest humidity (%). Up to 7 lines, from today |
| `w` | Level, kind, start, end, text (free text, up to 90 characters). Up to 8 lines, by start time |
| `warnings unknown` | The warnings could not be read and there is no old copy. Without this line, no `w` lines means "no warnings" |

The words the board can get:

| Field | Values |
| --- | --- |
| Icon | `clear`, `few`, `partly`, `cloudy`, `overcast`, `drizzle`, `rain`, `snow`, `storm`, `fog`, `haze`, or `-`. At night: `clear-n`, `few-n` and `partly-n` |
| Wind direction | `N`, `NE`, `E`, `SE`, `S`, `SW`, `W`, `NW`, or `-` (calm or no data) |
| Level | `yellow`, `orange`, `red`. Green means no warning, so it is not sent |
| Kind | `wind`, `rain`, `snow`, `storm`, `heat`, `cold`, `fog`, `avalanche`, `coast`, `thaw`, `dust`, `other` |

A warning is sent only if the point in `CONFIG` is inside its area and it has not ended.

If a source fails and there is no old copy, its lines are left out and the rest is sent. For the warnings that is not enough, because no `w` lines also means "no warnings". So in that case the answer has a `warnings unknown` line, and the board says so.

No line has a control character: the Worker turns each one into a space, so text from a source can never start a new line or end the answer. A number further from 0 than 100,000 is sent as `-`.

### /transit

```
kitchen 1 transit
at 14:05
s tram 1001 MAIN SQUARE
a L1 3 NORTH END
a L1 9 NORTH END
s bus 2002 HIGH STREET 36
a 25 4 OLD TOWN
a 51 - RIVERSIDE
s bus 2003 -
e timeout
end
```

| Line | Fields, in order |
| --- | --- |
| `at` | When the Worker made the answer (`HH:MM`) |
| `s` | `tram` or `bus`, stop id, stop name (free text). One for each stop, in the order of `CONFIG` |
| `a` | Line, minutes (`-` when there is no estimate), destination (free text). Up to 4 for each stop, the soonest first |
| `e` | Why the stop failed (free text): `timeout`, `http <status>`, `blocked` or `bad answer`. It comes in place of the `a` lines |

A stop with no `a` and no `e` lines has nothing coming.

The stop name is the `name` in `CONFIG`. Without one, it is the title from the source. The bus page has no street name, only the stop number, so give each bus stop a `name`.

### /photos

```
kitchen 1 photos
p beach-01.565 153600
end
```

`p` has the name and the size in bytes. The list has up to 100 photos, sorted by name. It leaves out any file with another size, or with a name that does not match `[a-z0-9-]{1,40}.565`.

### /recordings

A recording is what the board's accelerometer felt in a guided session ("Teach the door" in 07-kitchen). The board sends it when the session ends, and [tools/door-nn](../../tools/door-nn) takes the recordings from here to train the door model. The file format (`.kdr`) is in that tool's README.

```
POST /recordings/0123456789abcdef      (the body is the .kdr file)

kitchen 1 recording
saved 0123456789abcdef 65966
end
```

The board makes up the id: 16 hex digits. Sending the same id again replaces the file, so a second try never makes a second copy.

```
GET /recordings

kitchen 1 recordings
r 0123456789abcdef 65966 2026-12-28T16:28:22Z
end
```

`r` has the id, the size in bytes and when the file came in (UTC). The oldest is first.

- Each robot has its own folder in the bucket, named after its entry in `ROBOT_TOKENS`. A robot only lists, reads and writes its own files.
- The Worker only keeps a whole file: the right magic, 50 readings a second, 1 s to 5 minutes of readings, 1 to 64 requests, and exactly the size its header says.
- There is no delete. Use Wrangler: `npx wrangler r2 object delete kitchen-recordings/<robot>/<id>.kdr --remote`.

## Secrets

Set them with `wrangler secret put`, never in git:

| Secret | What |
| --- | --- |
| `AEMET_API_KEY` | The [AEMET OpenData](https://opendata.aemet.es) key |
| `ROBOT_TOKENS` | One token for each robot, as JSON: `{"cores3-lite-evo07": "<48 hex>"}`. Make one with `openssl rand -hex 24` |
| `CONFIG` | The place and the stops, as JSON. It says where the board lives, so it is a secret too |

An example of `CONFIG`, with made-up stops:

```json
{
  "place": "Sampletown",
  "municipio": "28079",
  "station": "3195",
  "area": "72",
  "lat": 40.4,
  "lon": -3.7,
  "tram_url": "https://tram.example.com/stops",
  "bus_url": "https://bus.example.com/times.php",
  "stops": [
    { "kind": "tram", "id": "1001" },
    { "kind": "bus", "id": "2002", "name": "High Street 36" }
  ]
}
```

| Field | What |
| --- | --- |
| `place` | The name on the screen |
| `municipio` | AEMET's code of the town, 5 digits |
| `station` | AEMET's code of the weather station |
| `area` | AEMET's code of the warnings area |
| `lat`, `lon` | The point that decides which warnings apply |
| `tram_url` | Where a tram stop's times are: the Worker asks for `<tram_url>/<id>.json`. Needed if there is a tram stop |
| `bus_url` | The bus operator's page for a stop: the Worker asks for `<bus_url>?poste=<id>`. Needed if there is a bus stop |
| `stops` | `kind` is `tram` or `bus`, `id` is the stop number, `name` is optional |

Both addresses must start with `https://`. They are in `CONFIG` and not in the code because they name the town.

## Photos

The bucket is private. Create it once, then upload each photo with Wrangler:

```bash
npx wrangler r2 bucket create kitchen-photos
npx wrangler r2 bucket create kitchen-recordings
npx wrangler r2 object put kitchen-photos/beach-01.565 --file beach-01.565 --remote
```

The Worker does not change the pictures and has no upload for them. It sends the bytes as they are in the bucket. The second bucket is for the recordings, which the board uploads itself.

## Deploy

```bash
cd workers/kitchen
npm ci
npm test
npx wrangler deploy
```

`npm run dry-run` builds without uploading. The routes and the cache are in `src/index.js`. The parsers and the lines are in `src/lib.js`, with no runtime imports. The tests in `test/` run in Node, and the names, ids and coordinates in their data are made up.

## Cache and limits

| Source | Fresh for | If a refresh fails |
| --- | --- | --- |
| Forecasts | 30 min | The old copy, up to 12 h, with `stale 1` |
| Observation and warnings | 10 min | The same |
| Each stop | 20 s | An `e` line. Old arrival times are of no use |

- **The Worker only answers on its own domain.** `workers_dev` is off in `wrangler.jsonc`: Cloudflare's Cache API does nothing at `workers.dev`, so every request there would go to the sources, and there would be no old copies.
- **The board must speak HTTP/2 if the zone challenges HTTP/1.1.** Ours does, to stop scrapers, and a challenge is a 403 for a board. So 07-kitchen has its own small HTTP/2 client.
- The cache belongs to one Cloudflare location, and Cloudflare can delete a copy early.
- The Worker reads at most 64 KB of a stop's answer and 4 MB of AEMET's. A longer one counts as a failed source.
- Each request to a source has a 10 s limit. AEMET needs two requests for each piece, so a slow `/weather` can take 20 s. Give the board a longer timeout than that.
- There is no limit on requests per robot. To stop a robot, take its token out of `ROBOT_TOKENS`. A robot can fill at most 200 recordings of 90,528 bytes, about 18 MB.
- A recording says when somebody opened and closed a fridge during a session that the person started. It has no names and no place, but it is still data from a home: keep the bucket private.
- The bus times come from a web page, not from an API. If the operator changes the page, the stops show `e bad answer`. Its firewall refuses some clients (`e blocked`), so the Worker sends its own name as `User-Agent`.

## Data source

The weather data comes from AEMET (Agencia Estatal de Meteorología). © AEMET. You can reuse it if you name AEMET as the source, so show that name wherever you show the data.
