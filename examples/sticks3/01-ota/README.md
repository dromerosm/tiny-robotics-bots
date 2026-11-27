# 01-ota

The StickS3 on the home Wi-Fi, with updates over Wi-Fi and rollback. This is the base for every StickS3 app: all the work is in [tr_ota](../../../components/tr_ota).

- Name on the network: http://sticks3.local/
- 8 MB of flash: two 3 MB app slots (`partitions.csv`, the same as the AtomS3 Lite's)
- 8 MB of octal PSRAM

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
