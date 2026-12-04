# 02-csi

Wi-Fi as a motion sensor, on the second AtomS3 Lite. The Atom pings the router about 100 times a second and reads the channel state information (CSI) of each answer. CSI says how the signal arrived on each Wi-Fi subcarrier. When someone moves in the room, the signal takes other paths, and the numbers change. No camera and no other sensor.

This is the first step of a longer project. Today it gives a motion score. Presence, breathing and a second Atom come later.

- Name on the network: http://atom2.local/
- Wi-Fi, updates and rollback come from [tr_ota](../../components/tr_ota), as in [evo-01-ota](../evo-01-ota)

| | |
| --- | --- |
| `GET /` | tr_ota's status, with a `csi:` line: frames per second, motion score, signal, frames, dropped |
| `GET /api/csi` | The same as JSON |
| `POST /csi/udp?port=N` | With the token. Streams every frame over UDP to the computer that asks, on port N. Only to that computer's IPv4 address. `port=0` stops it |

## How it works

- **Frames:** a ping session asks the router every 10 ms. The CSI callback keeps only frames sent by the router (its MAC address), so the rate is steady at about 100 per second.
- **What we keep:** the legacy long training field (LLTF), which every frame has: 64 subcarriers, an imaginary and a real part (int8) for each. 52 of them carry signal (1 to 26 and 38 to 63). The others are the DC and the guard bands. The channel filter is off, so the subcarriers stay independent.
- **Power save is off.** With it on, the chip skips frames and the rate is uneven.
- **Motion score:** each frame's amplitudes are divided by their mean, so the chip's own gain changes do not count. Then, for each subcarrier, the standard deviation over the last 100 frames (about 1 s). The score is the mean of those, times 1000.
- **Tasks:** the Wi-Fi task calls the CSI callback, so the callback only copies the frame to a queue. A task of ours scores it and sends it over UDP.

The UDP packet is 142 bytes: `CSI1`, a sequence number (uint32), the chip's receive time in µs (uint32), the RSSI (int8), the channel (uint8), and the 128 bytes of CSI (pairs of imaginary, real). All little-endian.

## On the computer

`csi-rx.py` asks the Atom to stream, then prints the rate, lost packets and the motion score once a second. It can also save every frame to a CSV. It uses Python's standard library only.

```bash
ATOM2_OTA_TOKEN=<token> ./csi-rx.py --csv still.csv
```

It finds the Atom's IPv4 address from `atom2.local` by itself: the Atom sends only to the IPv4 address the request came from.

## Build and send

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh atoms3-lite/evo-02-csi
curl -m 300 -H "X-Token: <token>" --data-binary @atoms3-lite/evo-02-csi/build/csi.bin http://atom2.local/update
```

## First test

On the Atom on 2026-12-04, 2 m from the router at -43 dBm:

- 100 to 107 frames per second, none dropped on the Atom, none lost over UDP in 20 s
- the motion score with a person sitting near the Atom: 40 to 70, with one jump to 114

We still need a walk test, and a score for an empty room, to know what the numbers mean.

## Limits

- CSI is noisy. A score from one room may not hold in another.
- The emulator has no real Wi-Fi radio, so this evo only makes sense on the Atom.
