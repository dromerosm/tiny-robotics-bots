# StickS3

A stick-shaped ESP32-S3 controller with a small screen, two buttons, IR in both directions, sound and a battery. It is not part of either robot. Its planned job is a voice assistant for work (see [Plan](#plan-a-voice-assistant-for-work)).

Ordered on 2026-11-15. Since 2026-11-27 it runs our own firmware, [`evo-01-ota`](../evo-01-ota): updates over Wi-Fi, a status screen and a panel (see [On the device](#on-the-device)).

- Docs: https://docs.m5stack.com/en/core/StickS3
- Store: https://shop.m5stack.com/products/m5sticks3-esp32s3-mini-iot-dev-kit

## Specs

From the official M5Stack docs.

| Part | Value |
| --- | --- |
| SoC | ESP32-S3-PICO-1-N8R8, Xtensa LX7 dual core, 240 MHz |
| Flash / PSRAM | 8 MB / 8 MB (octal) |
| Wireless | 2.4 GHz Wi-Fi |
| Screen | 1.14" 135×240 LCD (ST7789P3), no touch |
| Buttons | KEY1 (G11), KEY2 (G12) and a power button |
| IR | Transmitter (G46) and receiver (G42) |
| Audio | ES8311 codec, MEMS microphone, AW8737 amp with 1 W speaker |
| IMU | BMI270 (6-axis) |
| Power | M5PM1 power chip (I2C 0x6E), 250 mAh battery, 5 V on USB-C |
| Ports | USB-C, Grove (G9, G10), Hat2-Bus (16 pins) |
| Size / weight | 48.0 × 24.0 × 15.0 mm / 20.0 g |

## Plan: a voice assistant for work

Planned on 2026-11-21.

The idea: a small device with real buttons to ask a model something by voice and to record notes or meetings for a transcript. The back end already exists in this repo, so the stick only captures and sends audio:

- **KEY1, held:** push to talk. You ask and the model answers on the speaker. This is `12-talk` with one side talking at a time, so it needs no echo canceller.
- **KEY2:** start or stop a recording. It goes to R2 in pieces of 10 s, as in `14-record`, and the Mac app Scribe turns it into text with speakers.
- **No Wi-Fi:** keep the audio in PSRAM and send it when the network is back. At 16 kHz PCM, 8 MB holds about 4 minutes. With Opus it holds much more.
- **Screen:** status ("recording 12:34", "uploading") and a short answer.

Open points:

- **Battery:** 250 mAh. Our guess is about one hour of audio over Wi-Fi. Not measured yet. Long meetings may need USB power.
- **One microphone:** fine for dictation and questions. A whole room will sound worse than on StackChan.
- **Work network:** company Wi-Fi is often WPA2-Enterprise or has a captive portal, and it may not accept unmanaged devices. The phone's hotspot is the fallback.
- **Data policy:** sending work audio to an outside model needs the company's OK and the consent of the people in the meeting. Check this before using it with client content. The transcript can also go to a local or approved model.
- **Board layer:** the M5PM1, the buttons and the ST7789P3 already work in `01-ota`. The ES8311 (audio) is still to do.

First step on the device: a small example that records 30 s and uploads it, to check the sound quality and measure the real current.

## On the device

Tested on 2026-11-27.

- **Chip:** ESP32-S3-PICO-1 rev v0.2, 8 MB flash, 8 MB octal PSRAM. The PSRAM passes its test at boot in octal mode.
- **Factory firmware:** M5Stack UiFlow2 (MicroPython) V2.4.8. A full backup of the 8 MB flash, checked against the chip, is kept outside the repo.
- **Our firmware:** `01-ota`. It has an 8 MB partition table (two 3 MB app slots, the same as the AtomS3 Lite's) and answers at http://sticks3.local/. An update over Wi-Fi takes about 7 s. The update token is printed on the USB port at boot.
- **Screen:** KEY1 (G11, the blue button) shows the status for 15 s: name, IP, Wi-Fi, battery, uptime and firmware.
- **Panel:** http://sticks3.local/app shows the battery, the buttons live, Wi-Fi and system. `/api/state` has the same as JSON.

## Notes

- **Our firmware:** `tr_board` is written for the CoreS3 and does not fit this board. `01-ota` has a small board layer of its own (`stick.c`, `screen.c`).
- **M5PM1:** the power chip is M5Stack's own. It controls the power levels, the charging, the speaker amplifier and the IMU interrupt. Its registers come from M5Stack's M5PM1 library and M5Unified.
- **Charging:** the M5PM1 turns charging off after every reset and after download mode. The firmware must turn it back on at boot (register 0x06, bit 0).
- **Screen power:** the M5PM1's GPIO2 powers the screen, so the firmware turns it on before it starts the screen.
- **Power source:** register 0x04 is a set of bits (USB, 5V port, battery), not a number. On USB with a battery it reads 5. The voltages are 16 bits: USB reads about 5180 mV.
- **Screen offset:** used sideways, the picture starts 40 and 53 pixels into the panel's memory. With 52, the last row is noise.
- **Battery level:** the M5PM1 gives the voltage only. The percentage is our estimate, and it reads high while charging.
- **USB:** in download mode the stick disconnects from USB after a few seconds of a long transfer. Read the flash in pieces of 256 KB. A USB reset disconnects it too, so use esptool's `--before no-reset`.
- **Power:** one click on the power button turns it on or resets it. Two clicks turn it off.
- **Download mode:** hold the power button until the green LED blinks, then let go.
- **Speaker on battery:** keep the volume under 75%, or the board may restart.
- **IR receive:** turn the speaker amplifier off first, and keep the transmitter and the receiver at least 30 cm apart.
