# AtomS3 Lite ×2

Two small ESP32-S3 controllers with no screen and no battery. They are not part of either robot. The first one runs a home project that lives in another repo. The second one runs our evos, as `atom2` ([evo-01-ota](../evo-01-ota)).

Ordered on 2026-11-15. The first one arrived and was checked over USB on 2026-11-26 (see [First check](#first-check-on-the-device)). The second one got its first app on 2026-12-04.

- Docs: https://docs.m5stack.com/en/core/AtomS3-Lite
- Store: https://shop.m5stack.com/products/atoms3-lite-esp32s3-dev-kit

## Specs

From the official M5Stack docs. The LED, button and IR pins are not on the docs page: they come from the pin table in the M5Unified README.

| Part | Value |
| --- | --- |
| SoC | ESP32-S3FN8, Xtensa LX7 dual core, 240 MHz |
| Flash / PSRAM | 8 MB / none |
| Wireless | 2.4 GHz Wi-Fi |
| Screen | None |
| Input and output | 1 button (G41), 1 RGB LED WS2812C (G35), IR transmitter (G4) |
| Ports | USB-C, Grove (G2, G1), 6 pins on the bottom: G5, G6, G7, G8, G38, G39 |
| Power | 5 V on USB-C, SY8089 regulator to 3.3 V. No battery |
| Size / weight | 24.0 × 24.0 × 9.5 mm / 5.3 g |

## First check on the device

Done on 2026-11-26 on the first Atom, with esptool 5.6.0. We only read from the board. Nothing was written to it.

| Item | Value |
| --- | --- |
| USB | Espressif `303a:1001`, "USB JTAG_serial debug unit". It shows up as `/dev/cu.usbmodem*` on macOS |
| Chip | ESP32-S3 (QFN56), revision v0.2, 40 MHz crystal |
| Flash | 8 MB embedded, XMC (ID 20/4017), quad mode, 3.3 V |
| PSRAM | None, as in the docs |

The board uses the chip's own USB (USB-Serial/JTAG), with no USB-to-serial chip in between. esptool puts it in download mode by itself, so you do not need the button for that.

### Factory firmware

The board comes with an M5Stack test program, built with Arduino on ESP-IDF v4.4.3 (2022-12-20). Its partition table:

| Name | Type | Offset | Size |
| --- | --- | --- | --- |
| nvs | data | 0x9000 | 20 KB |
| otadata | data | 0xE000 | 8 KB |
| app0 | app (OTA 0) | 0x10000 | 3,264 KB |
| app1 | app (OTA 1) | 0x340000 | 3,264 KB |
| spiffs | data | 0x670000 | 1,536 KB |
| coredump | data | 0x7F0000 | 64 KB |

This table fits in 8 MB, so it is a good starting point for our own.

On the serial port, it repeats the same loop: it updates a BLE advertisement, sends NEC codes through the IR LED (the address comes from the MAC, the command goes up by one each time), scans the Wi-Fi and sends a UDP broadcast. So the BLE, IR and Wi-Fi all work.

Flashing our own firmware erases this program. We saved a full copy of the flash of the first Atom on 2026-11-26, and esptool's `verify-flash` matched it against the chip. The file is `factory/atoms3-lite-factory.bin` (8 MB). It is not in git, only its checksum is (`factory/SHA256SUMS`). To restore it:

```bash
cd atoms3-lite/docs/factory && shasum -a 256 -c SHA256SUMS
esptool -p /dev/cu.usbmodem101 write-flash 0 atoms3-lite-factory.bin
```

The copy includes the NVS partition of this board, so use it on this Atom.

The second Atom came with the same factory program. We saved and checked its full flash the same way on 2026-12-04, before the first flash. That copy is kept outside the repo (SHA-256 `82d308b6a11e29810ac0d229a259100ea5c86b361cc8459ca5ee3daac1f8985d`).

## Notes

- **Download mode:** esptool enters it by itself over USB. If that fails (for example, if the firmware turned USB off), hold the button until the green LED inside lights, then let go.
- **Partition table:** the `tr_ota` table ends at 10 MB and does not fit in 8 MB of flash. An app for this board needs its own table, for example two 3 MB app slots.
