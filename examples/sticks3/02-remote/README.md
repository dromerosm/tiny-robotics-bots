# 02-remote

The StickS3 with mini apps on the side button: a status screen and a remote control for StackChan's head. In the remote, you tilt the stick and the head follows. The stick sends its tilt over ESP-NOW, so there is no server and no IP address to find. The robot only has to be on the same Wi-Fi channel.

StackChan listens in [15-follow](../../stackchan/15-follow) (`remote.c`).

| | |
| --- | --- |
| **Device** | StickS3 (ESP32-S3) |
| **Level** | Intermediate |
| **Emulator** | No: the emulator has no ESP-NOW and no power chip |
| **Hardware used** | BMI270 (IMU), KEY1 and KEY2, ST7789P3 screen, M5PM1 (power), Wi-Fi |

## Mini apps

Each press of **KEY2** (the side button) goes to the next app:

| | |
| --- | --- |
| Status | Name, IP, Wi-Fi signal, battery, power, uptime and firmware, as in 01-ota. It turns off after 15 s |
| Remote | Moves StackChan's head (see below). It turns off after 2 min without KEY1 |
| Off | The screen sleeps |

With the screen off, **KEY1** (the blue button) also opens the status, and a second press closes it.

## The remote

1. Press KEY2 until the screen turns upright and says "hold KEY1".
2. Hold the stick like a remote, screen up. The nose is the end away from the blue button.
3. Hold **KEY1**. The screen says "live" and the robot follows:
   - nose up or down: the head looks up or down
   - turn your wrist right or left: the head turns right or left
4. Let go of KEY1 and the head stays where it is.
5. Press KEY2 to leave.

On the screen, a dot shows the tilt in a square that goes to 45 degrees. The dot rolls to the low side, like a marble. Under it are the roll (R), the pitch (P) and the number of messages sent.

## What it sends

The message is in [tr_remote](../../../components/tr_remote/include/tr_remote.h), so the robot side can use the same header. It is 10 bytes: a magic number, a version, a "live" flag, a sequence number, and roll and pitch in hundredths of a degree (up to ±60 degrees).

- It goes to the broadcast address, on the channel the Wi-Fi is on. Both the stick and StackChan stay on the home network.
- While KEY1 is held it sends 50 messages a second with the "live" flag. While KEY1 is up it sends 5 a second without the flag, which means "hold still".
- It sends angles, not servo positions. Each robot maps them to its own joints and limits.
- The robot must stop following when nothing comes for 300 ms (`TR_REMOTE_TIMEOUT_MS`).
- The messages are not encrypted or signed yet. Anyone nearby with an ESP32 could send the same messages.

The IMU is read every 20 ms (`CONFIG_TR_STICK_IMU_MS=20`, 100 ms in 01-ota) and smoothed with a simple low-pass filter. The angles come from the accelerometer only, so turning the stick flat on a table (yaw) does nothing.

## Web

| | |
| --- | --- |
| `GET /` | tr_ota's status, with a battery line and a remote line |
| `GET /api/remote` | `on`, `live`, `roll`, `pitch`, `sent`, `failed`, `channel` as JSON |
| `POST /update` | A new app, with the token, as in 01-ota |

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh examples/sticks3/02-remote
curl -m 300 -H "X-Token: <token>" --data-binary @examples/sticks3/02-remote/build/remote.bin http://sticks3.local/update
```

It uses the same name (`sticks3`), partition table and token as 01-ota, so you can switch between the two over Wi-Fi. To go back, send `examples/sticks3/01-ota/build/ota.bin` the same way.

Tested on the stick on 2026-11-30: it came back valid after the update, KEY2 stepped through the apps, KEY1 made the remote live, and about 440 messages went out with no errors. With StackChan on 15-follow, the head followed the stick, and 2000 messages came in with none lost.
