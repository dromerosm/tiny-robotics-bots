# Prior art: classic ESP32 firmware in a web browser

Checked on 2026-10-21. The question: has anyone already published a way to run
**classic ESP32** firmware (Xtensa LX6, for example ESP32-D0WDQ6 on the BALA2
Fire) in a web browser? We looked for any method. Above all, we looked for
ours: Espressif's QEMU fork (machine `esp32`) built to WebAssembly with
Kohei Tokunaga's qemu-wasm TCG backend.

How we checked: the GitHub API (repo metadata, file trees, build scripts,
READMEs), GitHub issue search, the forks of `ktock/qemu-wasm`, extended web
search, Hacker News, and project and vendor pages. When a claim mattered, we
read the code or the build script, not just the title.

## Short answer

- Running classic ESP32 firmware in the browser is **not new**. Wokwi has done
  it for years (hosted, closed engine). Since 2026, **esp32sim** (MIT, Rust,
  WebAssembly) also runs classic ESP32 firmware in the browser and can be
  self-hosted.
- Running **Espressif's QEMU in the browser with qemu-wasm** is **not new
  either**. Every public example we found shows only the **ESP32-S3 or C3**
  (cranpose-esp32-qemu, eink-qemu), even where the classic machine is inside.
- Running classic ESP32 on **Espressif-derived QEMU behind a website** is done
  by Velxio and 8gwifi, but QEMU runs **on their server**, not in the page.
- We found **no public project, demo, issue or post** that says it runs the
  classic `esp32` machine of Espressif's QEMU in the browser through
  WebAssembly. But **eink-qemu's published wasm build can already do it**. We
  tested it (see below). It lists `esp32` and boots an ESP-IDF v6.1
  hello_world for the classic ESP32 up to `app_main()`. Its author does not
  show, test or document this. Our own build also starts from the eink-qemu
  0.8.1 source (`versions.env`).

## Test: eink-qemu's published wasm with `-machine esp32`

Done on 2026-10-21, under Node 26.12.0 on macOS, not in a browser page.

- Files: `qemu-system-xtensa.js` (499,164 bytes) and `qemu-system-xtensa.wasm`
  (18,539,540 bytes) from https://serialx.github.io/eink-qemu/, the same files
  its web page loads. Last-Modified 2026-10-19 13:25 GMT. SHA-256 of the wasm:
  `6c4890cb845c30316d861a99281f8c44fa25eafa062ee7b8184b323bceeca344`.
- `-machine help` lists `esp32  Espressif ESP32 machine` next to `esp32s3`,
  `x4pro` and `picco`.
- Command: `node qemu-system-xtensa.js -L <bios> -machine esp32 -m 4M -drive
  file=<flash.bin>,if=mtd,format=raw -display none -chardev
  file,id=uart0,path=<uart.log> -serial chardev:uart0 -monitor none`. The ROM is
  `esp32-v3-rom.bin` from QEMU's `pc-bios`. The flash image is our ESP-IDF
  v6.1 `hello_world` built for `esp32` (`.work/fw/hello_world`).
- Result in 60 s: ROM banner (`ets Jul 29 2019`), 2nd stage bootloader,
  "This chip is ESP32-D0WD", 4 MB PSRAM found, `Calling app_main()`,
  `Hello world!`, the 10-second countdown, then a software reset and a second
  boot.
- With `-serial stdio` instead of a file, nothing printed after "Adding SPI
  flash device" in 40 s. The cranpose fork documents the same stdio problem.

So this has been public since at least 2026-10-19, but nobody points to it.
No one has published a page, post or test that runs a classic ESP32 with it.

## Candidates

| Project | Classic ESP32 (LX6) in the browser? | How it works | Open source | Real ESP-IDF / Arduino binaries | Self-hostable | Last activity |
|---|---|---|---|---|---|---|
| [Wokwi](https://wokwi.com) | **Yes** | Hosted simulator, own engine; internals not public | No (only side libraries such as avr8js and rp2040js are MIT; no ESP32 engine repo in the `wokwi` org) | Yes (ESP-IDF, Arduino, MicroPython, ...) | No. Runs on wokwi.com; VS Code extension and CLI use Wokwi's service | Active |
| [mikroverk/esp32sim](https://github.com/mikroverk/esp32sim) | **Yes, status "early"** (LilyGO TTGO T-Display, stock MicroPython 1.29.0 from the mask ROM; users can load their own flash image in the page) | Own emulator in Rust, built to WebAssembly in a Web Worker. Not QEMU ("QEMU was consulted only to confirm instruction semantics") | Yes, MIT | Yes, unmodified images from mask ROM and 2nd-stage bootloader; Arduino not mentioned | Yes (GitHub Pages demo, CLI) | Created 2026-08-25, pushed 2026-10-21, 562 stars; Show HN around 2026-10-17 |
| [Xorlev/esp32sim](https://github.com/Xorlev/esp32sim), [joakimeriksson/esp32sim-dev](https://github.com/joakimeriksson/esp32sim-dev) | Same as above | Forks of mikroverk/esp32sim | MIT | Same | Yes | Pushed 2026-10-20/21 |
| [samoylenkodmitry/cranpose-esp32-qemu](https://github.com/samoylenkodmitry/cranpose-esp32-qemu) | **No, ESP32-S3 only** | Fork of ktock/qemu-wasm (`wasm64-tcg-b-demo-2`) with Espressif's ESP32 machines (`esp-develop-9.2.2-20260417`). `configs/devices/xtensa-softmmu/esp32s3.mak` "builds that board only" | Yes, GPL-2.0 (QEMU) | Yes (Cranpose firmware on ESP32-S3) | Yes (release ships `qemu-system-xtensa.js/.wasm`) | Created and pushed 2026-10-14 |
| [serialx/eink-qemu](https://github.com/serialx/eink-qemu) | **Works, but not exposed.** Its web UI only offers X4 Pro (S3), X3/X4 (C3), BOOX Picco (S3). Its published wasm boots our classic ESP32 hello_world (tested, see above) | Upstream QEMU 11.1.2 + Espressif's ESP32/S3/C3/C6 machines + ktock's wasm64 TCG JIT. `wasm/build.sh` builds `xtensa-softmmu` with the default board list, where `CONFIG_XTENSA_ESP32` is on. The web runner and smoke tests use only `x4pro`, `x3`, `x4` and `picco` | Yes, GPL-2.0 (some parts MIT) | Yes (stock e-reader firmware, Arduino-ESP32 partition layout) | Yes | Created 2026-10-08, pushed 2026-10-20 |
| [Velxio](https://github.com/davidmonterocrespo24/velxio) | **Not in the browser.** Classic ESP32 is supported, but "Server boards (ESP32 family, ...) boot a real QEMU machine on the backend" | lcgamboa's QEMU fork (`picsimlab-esp32`, based on Espressif's) as `.so` libraries in a Docker image; GPIO and serial streamed to the page. Only AVR and RP2040 run in the page | Yes, AGPLv3 + commercial dual license | Compiled through its own pipeline; uploading your own binary was not supported at the HN launch | Yes, with Docker (server needed) | Pushed 2026-10-20, about 3.4k stars. Its issue #4 (closed 2026-03-26) lists "QEMU-WASM" only as a "very high" effort idea |
| [8gwifi Arduino & ESP32 simulator](https://8gwifi.org/electronics/arduino-simulator.jsp) | **Not in the browser** | "run on Espressif's QEMU on our server" | No | Sketches compiled by the site | No | Live |
| [Cirkit Designer](https://www.cirkitdesigner.com/blog/2026-05-05-esp32-s3-simulator) | **No, ESP32-S3 only** ("our first supported ESP32 target") | Own Rust emulator in WebAssembly; QEMU only for offline golden tests | Not stated | Arduino sketches compiled on their server | No | Post 2026-05-05 |
| [levkropp/flexe](https://github.com/levkropp/flexe) | **No browser build** | Own C emulator with a tracing JIT, classic ESP32 and S3 | Yes, MIT | Yes, "unmodified esp-idf or arduino firmware" | Desktop only | Pushed 2026-10-12 |
| [Espressif esp-emulator](https://github.com/espressif/esp-emulator) | **No** (ESP32-S3 and RISC-V chips) | Espressif's wasm engine | Engine from Espressif | Yes | Yes | Espressif: "no plan for Xtensa architecture support" for classic ESP32 ([issue #4](https://github.com/espressif/esp-emulator/issues/4)) |
| [ktock/qemu-wasm](https://github.com/ktock/qemu-wasm) and its ~40 public forks | **No ESP32 machine** in upstream demos (x86_64, AArch64, RISC-V Linux, ...) | The Wasm TCG backend we use | Yes, GPL-2.0 | n/a | Yes | Only ESP32 fork found: cranpose-esp32-qemu (S3) |
| [espressif/qemu](https://github.com/espressif/qemu), [lcgamboa/qemu](https://github.com/lcgamboa/qemu) | **No browser build** | Native QEMU. Issue search for "wasm", "browser", "emscripten" on espressif/qemu found nothing relevant | Yes, GPL-2.0 | Yes | Native only | Active |

Not checked in depth: Reddit, X and the Espressif forum. Web search found
nothing relevant there. Search tools can miss very new posts, and some of the
projects above are only days or weeks old. Check again just before you
announce anything.

## Wokwi vs our approach

Wokwi is the main reason we cannot say "first ESP32 emulator in the browser".
The difference:

- Wokwi is a hosted product with its own closed engine. You use it on
  wokwi.com or through its VS Code extension and CLI, which depend on
  Wokwi's service and license. You cannot put the emulator on your own domain
  or read and change its source.
- Our proof of concept is Espressif's own open QEMU fork (GPL-2.0), built to
  WebAssembly and served as static files from our own site. The whole stack is
  open. The visitor's browser does all the work, and no server runs the
  emulation.

## Verdict

**Is "open-source, self-hosted, Espressif QEMU-based classic ESP32 in the
browser" new?** Only as a published demo. The engine is not new: eink-qemu's
public wasm build already boots classic ESP32 firmware, and our build comes
from its source. What nobody has done yet (as far as we can find on
2026-10-21) is show it: a page that runs classic ESP32 firmware this way.
Each part on its own already exists:

- classic ESP32 in the browser: Wokwi (closed) and esp32sim (open, MIT, Rust)
- open-source and self-hosted classic ESP32 in the browser: esp32sim
- Espressif QEMU in the browser through qemu-wasm: cranpose-esp32-qemu and
  eink-qemu, both ESP32-S3/C3
- classic ESP32 on Espressif-based QEMU behind a website: Velxio and 8gwifi,
  on their servers

The combination we found nowhere: Espressif's QEMU **`esp32` (classic, LX6)
machine** running **fully inside the browser** as WebAssembly, served from
your own site.

### Claims we can safely make

- "We run real ESP-IDF firmware for the classic ESP32 (Xtensa LX6) in the
  browser on Espressif's own QEMU, compiled to WebAssembly with qemu-wasm. No
  server runs the emulation."
- "As far as we know, this is the first public demo of Espressif's QEMU
  `esp32` (classic) machine running entirely in the browser." Keep the "as far
  as we know" and the date. Say "demo", not "port" or "build".
- "Open source and self-hosted: static files on our own domain, no account,
  no cloud service."
- Credit the parts: Espressif's QEMU, Kohei Tokunaga's qemu-wasm, and
  eink-qemu (serialx), whose source we build. Say clearly that its wasm build
  already runs the classic ESP32 machine.

### Claims we cannot make now

- "We ported Espressif's QEMU (classic ESP32) to WebAssembly" or "first wasm
  build of the classic ESP32 machine." False: eink-qemu's published build
  already boots it, and we use its source.

### Claims we must not make

- "First ESP32 emulator in the browser." False: Wokwi, and esp32sim, Cirkit
  and Espressif's esp-emulator for other chips.
- "First classic ESP32 emulator in the browser" or "first open-source one."
  False: Wokwi, and esp32sim (MIT, classic ESP32 in the browser since 2026).
- "First time Espressif's QEMU runs in the browser." False:
  cranpose-esp32-qemu and eink-qemu (ESP32-S3/C3), October 2026.
- "First QEMU-based ESP32 simulator on a web page." False: Velxio and 8gwifi,
  with QEMU on a server.
- "The only way to run BALA2 Fire (classic ESP32) firmware without hardware."
  False: native Espressif QEMU, flexe, Wokwi and esp32sim also run classic
  ESP32 firmware.
- Anything that sounds like Espressif endorses or ships it. Espressif said it
  has no Xtensa plans for esp-emulator.

### Risk

eink-qemu's wasm build already boots the classic `esp32` machine. Anyone who
sees this, its author too, could publish a classic ESP32 demo very fast. If
someone does it before us, we lose the "first demo" claim. The claims without
"first" still hold.

## Sources

- https://github.com/mikroverk/esp32sim
- https://mikroverk.github.io/esp32sim/
- https://github.com/Xorlev/esp32sim
- https://github.com/joakimeriksson/esp32sim-dev
- https://daily.dev/posts/show-hn-esp32sim-run-esp32-firmware-in-the-browser-knunqisap
- https://1023jack.com/news/show-hn-esp32sim-run-esp32-firmware-in-the-browser/
- https://github.com/samoylenkodmitry/cranpose-esp32-qemu (file `ESP32S3-WASM.md`, branch `esp32s3-wasm`)
- https://github.com/samoylenkodmitry/cranpose-esp32
- https://github.com/serialx/eink-qemu (files `eink-qemu/wasm/build.sh`, `eink-qemu/wasm/run-node.sh`, `eink-qemu/porting/machines.md`, `configs/devices/xtensa-softmmu/default.mak`)
- https://serialx.github.io/eink-qemu/ (published wasm build we tested)
- https://github.com/davidmonterocrespo24/velxio
- https://github.com/davidmonterocrespo24/velxio/issues/4
- https://developer.espressif.com/blog/2026/07/velxio-browser-based-esp32-simulation/
- https://velxio.dev/esp32-simulator/
- https://hn.svelte.dev/item/47548013 (Show HN: Velxio 2.0)
- https://8gwifi.org/electronics/arduino-simulator.jsp
- https://www.cirkitdesigner.com/blog/2026-05-05-esp32-s3-simulator
- https://www.cirkitdesigner.com/compare/best-esp32-simulators
- https://github.com/levkropp/flexe
- https://github.com/espressif/esp-emulator/issues/4
- https://github.com/espressif/qemu
- https://github.com/espressif/esp-toolchain-docs/blob/main/qemu/esp32/README.md
- https://github.com/lcgamboa/qemu
- https://github.com/ktock/qemu-wasm
- https://archive.fosdem.org/2025/events/attachments/fosdem-2025-6290-running-qemu-inside-browser/slides/238760/slides_1dDtpcS.pdf
- https://docs.wokwi.com/guides/esp32
- https://github.com/wokwi
- https://docs.espressif.com/projects/esp-idf/en/stable/esp32/third-party-tools/wokwi.html
- https://marketplace.visualstudio.com/items?itemName=Wokwi.wokwi-vscode
