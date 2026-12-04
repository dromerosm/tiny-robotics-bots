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

## First tests

On the Atom on 2026-12-04, in a room with a desk. The router is under the desk, and the Atom is on the desk, about 50 cm from it. The signal at the Atom is about -45 dBm.

- 100 to 107 frames per second, none dropped on the Atom, none lost over UDP
- the room still: the score stays at 30 to 33

### Walk tests

One person, with spoken cues from the computer. The motion score once a second: the median, the 10th and 90th percentiles, and the share of seconds above 45.

Second run, with cleaner phases:

| Phase | Time | Median | p10 | p90 | Above 45 |
| --- | --- | --- | --- | --- | --- |
| Room empty | 60 s | 31 | 30 | 32 | 0% |
| Sit still at the desk, over the router | 40 s | 53 | 50 | 96 | 100% |
| Walk around the room, past the desk | 40 s | 104 | 55 | 247 | 94% |
| Stand still at the far end of the room | 30 s | 31 | 29 | 43 | 6% |

The first run had a shorter empty phase (40 s) with the person passing the Atom in it. Sitting at the desk gave a median of 152, and walking a median of 70.

What we learned:

- **An empty room is very flat:** 30 to 34 for a whole minute.
- **Any walking shows up**, wherever it is in the room: above 45 in 94% of the seconds.
- **Sitting still at the desk shows up too**, as a steady 50 to 55, well above the empty room. The Atom and the router are only 50 cm apart, so the strongest paths of the signal stay around the desk. A person sitting there is in those paths, and breathing moves the body a little.
- **Standing still far from the desk does not show up.** It reads 31, the same as the empty room.
- So today a high score for a few seconds means: someone is moving, or someone is near the router. A person who stays still elsewhere is invisible. Moving the Atom away from the router (a longer link across the room) may change that; it is worth a test.

### Third run: the Atom 2 m from the router

The same test, with the Atom moved across the room, about 2 m from the router.

| Phase | Atom 50 cm away | Atom 2 m away |
| --- | --- | --- |
| Room empty | 31 (max 34) | 43 (40 to 51, steady) |
| Sit still at the desk | 53 | 32 |
| Walk around the room | 104 (94% above 45) | 63 (87% above 45) |
| Stand still at the far end | 31 | 31 |

- **Walking still shows up**, a little weaker.
- **Sitting still at the desk no longer shows up.** The router is under the desk, and with the Atom 2 m away the body is no longer in the short path between them.
- **The empty room read higher than a person sitting at the desk.** Just before the test, with the person at the desk, it read 33. When they left, it rose to about 42 and stayed there for the whole minute, until they came back. The person waited far from the door. We do not know the cause. Maybe a neighbour on the other side of the wall near the Atom, maybe a door or a device. A longer run will tell.

### Ten minutes of empty room

Right after the third run, with the Atom still 2 m from the router, the room stayed empty for 10 minutes (600 scores, 100 frames per second, none lost):

| Min | p10 | Median | p90 | p99 | Max |
| --- | --- | --- | --- | --- | --- |
| 27.3 | 28.2 | 28.7 | 29.3 | 32.5 | 36.4 |

Each minute had a median between 28.6 and 29.0, and the signal stayed at -45 dBm. Not one second went above 40.

So the steady 43 of the third run was not the room itself. Something was there during that minute only: the signal then was 8 dB weaker (-53 dBm), which fits a body or a door in the path. A neighbour behind the wall is still possible.

**A first rule:** with this setup, a score above 40 for a few seconds means someone is moving in the room, or (with the Atom near the router) someone is at the desk. In 10 minutes of empty room it never happened.

## Limits

- CSI is noisy. A score from one room may not hold in another.
- The emulator has no real Wi-Fi radio, so this evo only makes sense on the Atom.

## Next steps

Cheap checks first. Each step must earn the next one.

1. **More tests, no new code.** A person sitting still away from the router, the same tests in another room, and the door open and closed. Why: it shows whether the rule "above 40 for a few seconds" holds outside this room, and it may explain the -53 dBm minute of the third run.
2. **Presence on the Atom.** The rule as a state on the Atom's web page, and the RGB LED to show it. Why: then the Atom works alone, with no computer and no `csi-rx.py`.
3. **Breathing, on the computer.** Someone sits at the desk; look for a slow rhythm (0.1 to 0.5 Hz) in the saved CSV. Why: others have done it with normal Wi-Fi, and it needs no new firmware. Move it to the Atom only if it works.
4. **Labels from a ToF4M.** A laser distance sensor across the room says when someone passes. Why: hours of labelled data, with nobody following voice cues. A trained model needs this first.
5. **A second link.** Another board (the StickS3) in another corner. Why: another path through the room may catch the person who sits still at the far end.
6. **Only then, something smarter.** A trained model, a comparison with Espressif's [esp-csi](https://github.com/espressif/esp-csi), and a presence sensor in the Home app. Why: none of them makes sense without the labels from step 4.
