# 01-ota

The StickS3 on the home Wi-Fi, with updates over Wi-Fi and rollback, a status screen and a panel. This is the base for every StickS3 app. Wi-Fi and updates are in [tr_ota](../../../components/tr_ota).

- Name on the network: http://sticks3.local/
- 8 MB of flash: two 3 MB app slots (`partitions.csv`, the same as the AtomS3 Lite's)
- 8 MB of octal PSRAM

## What it does

| | |
| --- | --- |
| KEY1 (G11, the blue button) | Shows the status on the screen for 15 s: name, IP, Wi-Fi signal, battery, power, uptime and firmware. Press it again to turn the screen off |
| `GET /app` | The panel: battery, the two buttons live, Wi-Fi and system. A browser that opens `/` goes there |
| `GET /api/state` | The same as JSON |
| `GET /` | tr_ota's status as text, with a battery line |

`stick.c` is the board: the M5PM1 power chip and the buttons. `screen.c` is the screen and `web.c` the panel. The M5PM1 registers, the screen settings and the start-up steps come from M5Stack's M5PM1 library, M5Unified and M5GFX (MIT license).

Notes from the stick:

- **Charging:** the M5PM1 turns charging off after every reset and after download mode. The app turns it back on at boot.
- **Screen power:** the M5PM1's GPIO2 powers the screen, so the screen starts after the power chip.
- **Power source** (register 0x04) is a set of bits: USB, 5V port, battery. On USB with a battery it reads 5. The voltages are 16 bits (USB is about 5180 mV).
- **Screen offset:** sideways, the picture starts 40 and 53 pixels in. With 52, the last row was noise.
- **Battery %** is an estimate from the voltage. It reads high while charging.

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh examples/sticks3/01-ota
```

The first flash goes over USB. Put the stick in download mode first: hold the power button until the green LED blinks. The stick drops off USB when esptool resets it, so use `--before no-reset`:

```bash
esptool --port /dev/cu.usbmodem101 --before no-reset --after watchdog-reset write-flash 0 out/sticks3-01-ota-esp32s3.bin
```

At boot the stick prints its update token on the USB port. After that, send new apps over Wi-Fi:

```bash
curl -m 300 -H "X-Token: <token>" --data-binary @examples/sticks3/01-ota/build/ota.bin http://sticks3.local/update
```

Tested on the stick on 2026-11-27: it joined the Wi-Fi in about 7 s, and an update over Wi-Fi took 7 s and came back valid on the other slot.

A flash over USB with the merged image erases NVS, so the token changes.
