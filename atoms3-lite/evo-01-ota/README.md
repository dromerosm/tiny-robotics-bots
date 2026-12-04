# 01-ota

The second AtomS3 Lite on the home Wi-Fi, with updates over Wi-Fi and rollback. It does nothing else. This is the base for the next evos on this Atom. Wi-Fi and updates are in [tr_ota](../../components/tr_ota).

- Name on the network: http://atom2.local/ (the first Atom runs a home project from another repo)
- 8 MB of flash: two 3 MB app slots (`partitions.csv`, the same as the StickS3's)
- No PSRAM, no screen. The LED and the button are not used yet

| | |
| --- | --- |
| `GET /` | tr_ota's status as text: firmware, slot, uptime, memory, Wi-Fi |
| `GET /log` | The last 4 KB of log lines |
| `POST /update` | A new app, with the header `X-Token: <token>` |

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh atoms3-lite/evo-01-ota
```

The first flash goes over USB. esptool puts the Atom in download mode by itself:

```bash
esptool --port /dev/cu.usbmodem101 write-flash 0 out/atoms3-lite-evo-01-ota-esp32s3.bin
```

At boot the Atom prints its update token on the USB port. After that, send new apps over Wi-Fi:

```bash
curl -m 300 -H "X-Token: <token>" --data-binary @atoms3-lite/evo-01-ota/build/ota.bin http://atom2.local/update
```

Tested on the Atom on 2026-12-04: it joined the Wi-Fi in about 6 s at -42 dBm. An update over Wi-Fi took 4 s and came back valid on the other slot.

A flash over USB with the merged image erases NVS, so the token changes.
