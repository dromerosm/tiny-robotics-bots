# 01-ota

The CoreS3 Lite on the home Wi-Fi, with updates over Wi-Fi and rollback. This is the base for every CoreS3 Lite app. All the work is in [tr_ota](../../../components/tr_ota).

- Name on the network: http://cores3-lite.local/
- 16 MB of flash: the same two 5 MB app slots as StackChan (`components/tr_ota/partitions.csv`)
- 8 MB of quad PSRAM

It does not use tr_board or tr_web. Their status reads chips in StackChan's body (the INA226), and this board has no body. The screen stays off.

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh examples/cores3-lite/01-ota
```

The first flash goes over USB. The board takes esptool's normal reset, so you don't need download mode:

```bash
esptool --port /dev/cu.usbmodem101 write-flash 0 out/cores3-lite-01-ota-esp32s3.bin
```

At boot the board prints its update token on the USB port. After that, send new apps over Wi-Fi:

```bash
curl -m 300 -H "X-Token: <token>" --data-binary @examples/cores3-lite/01-ota/build/ota.bin http://cores3-lite.local/update
```

A flash over USB with the merged image erases NVS, so the token changes. To keep it, write only the app: `esptool write-flash 0x20000 examples/cores3-lite/01-ota/build/ota.bin` (this works while the board runs from `ota_0`).

Tested on the board on 2026-11-29: it found 8 MB of PSRAM, joined the Wi-Fi in about 5 s at -41 dBm, and an update over Wi-Fi took 7 s and came back valid on the other slot.
