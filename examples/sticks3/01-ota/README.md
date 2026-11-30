# 01-ota

The StickS3 on the home Wi-Fi, with updates over Wi-Fi and rollback, a status screen, a bubble level and a panel. This is the base for every StickS3 app. Wi-Fi and updates are in [tr_ota](../../../components/tr_ota).

- Name on the network: http://sticks3.local/
- 8 MB of flash: two 3 MB app slots (`partitions.csv`, the same as the AtomS3 Lite's)
- 8 MB of octal PSRAM

## What it does

| | |
| --- | --- |
| KEY1 (G11, the blue button) | Shows the status on the screen for 15 s: name, IP, Wi-Fi signal, battery, power, uptime and firmware. Press it again to turn the screen off |
| KEY2 (G12) | Shows a round bubble level for 2 min. Lay the stick on a surface: the bubble goes to the high side, and it turns green below 0.5 degrees. Press it again to turn the screen off |
| Screen text | Turns with the stick, in steps of 90 degrees, from the IMU. Upright, the lines are shorter |
| `GET /app` | The panel: battery, the two buttons live, motion (a spirit level and the IMU values), Wi-Fi and system. A browser that opens `/` goes there |
| `GET /api/state` | The same as JSON |
| `GET /` | tr_ota's status as text, with a battery line |

[tr_stick](../../../components/tr_stick) is the board: the M5PM1 power chip, the BMI270 IMU and the buttons. It is shared with the other StickS3 apps. `screen.c` is the screen and `web.c` the panel. The M5PM1 registers, the screen settings and the start-up steps come from M5Stack's M5PM1 library, M5Unified and M5GFX (MIT license). The BMI270 setup is the same as tr_board's, with Bosch's config file (`bmi270_config.h`, BSD-3-Clause).

Notes from the stick:

- **Charging:** the M5PM1 turns charging off after every reset and after download mode. The app turns it back on at boot.
- **Screen power:** the M5PM1's GPIO2 powers the screen, so the screen starts after the power chip.
- **Power source** (register 0x04) is a set of bits: USB, 5V port, battery. On USB with a battery it reads 5. The voltages are 16 bits (USB is about 5180 mV).
- **Screen offset:** sideways, the picture starts 40 and 53 pixels in. With 52, the last row was noise.
- **Battery %** is an estimate from the voltage. It reads high while charging.
- **IMU:** the BMI270 shares the I2C bus with the M5PM1. The app reads it every 100 ms. It turns the chip's axes the way M5Unified does (x = chip y, y = -chip x). Lying face up it reads z = +1 g. With the screen as at turn 0, +x points up and +y left. We checked the four turns on the stick.
- **Level offset:** on a table it reads about 1.9 degrees, probably the sensor's own error. There is no zero calibration yet.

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
