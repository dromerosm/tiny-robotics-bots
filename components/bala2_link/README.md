# bala2_link

Wi-Fi, updates over Wi-Fi (OTA) and a small web server for BALA2 Fire firmware. It is one component, because the three parts need each other: the update comes in through the web server, and the web server needs Wi-Fi.

It is for the BALA2 Fire only (ESP32). StackChan has its own module, [tr_ota](../tr_ota). The two share the security parts of tr_ota (`tr_ota_parts.h`): the Host check, the token check, the code that makes a key, the update writer and the page icon. Only those files go into the BALA2 app, not tr_ota's own Wi-Fi or web server.

[06-balance](../../examples/bala2-fire/06-balance) uses it.

## What the robot does with it

- **Wi-Fi.** At boot it scans for the home networks set at build time and joins the strongest one. If none is in range, or it can't join in 10 s, it makes its own network: `BALA2-xxxx`, at 192.168.4.1. Either way it is `bala2.local`.
- **Key.** 12 random characters, made on the first boot and kept in the robot. It is the password of the robot's own network, and it opens the command link (UDP and `POST /cmd`). It is never in the code. Show it on the screen with `link_password()`.
- **Token.** 16 other random characters, made and kept the same way, for updates only. The robot prints it on the serial port at each boot (`update token: ...`) and never shows it on the screen.
- **UDP link, port 4210.** Send `key <key>` first. Then send a line to the robot (a command, or `hb` as a heartbeat), and it sends its telemetry back to you.
- **Updates.** `POST /update` with the app image and the header `X-Token: <token>`.
- **Web server.** `GET /` gives the firmware's page, `GET /state` its state as JSON, `POST /cmd` takes a command line (header `X-Key: <key>`), and `GET /info` says which firmware runs and why the robot last restarted (`power on`, `brownout`, `crash`, `watchdog` or `software`).

## Key, token and who can drive the robot

The key and the token are two different secrets. Before, one key did both jobs, and it was on the screen. So anyone who saw the screen, or joined the robot's own network, could also flash new firmware.

| Secret | Kept in NVS | Shown | What it does |
| --- | --- | --- | --- |
| Key | `link` / `ap_pass` | Screen and serial port | Password of `BALA2-xxxx`, opens UDP and `POST /cmd` |
| Token | `link` / `token` | Serial port only | `POST /update` |

A robot that already has a key keeps it. On the first boot of this version it makes a token and prints it on the serial port. Read it there once (`idf.py monitor`), and use it for the next update. The old key no longer works for updates.

With `CONFIG_BALA2_LINK_NEED_KEY=y` (the default):

- **UDP.** The robot listens only to the computer (address and port) that sent the right `key <key>` last. It ignores lines from anyone else, and answers them `need key` at most once a second. A heartbeat from someone else does not keep the link alive either. A new `key` line from another computer takes the link over. After a wrong key, the robot ignores new tries for 1 second, so guessing the key would take far too long.
- **`POST /cmd`** needs the header `X-Key: <key>`, or the robot answers 403.

Tools and pages that do not send the key stop working. Update them, or build with `CONFIG_BALA2_LINK_NEED_KEY=n` for a while. Then the robot works as before: anyone on the network can drive it over UDP, and `POST /cmd` only needs the `X-Bala2` header.

The key is not in every packet. Someone on the same network who can see the traffic and fake the computer's address can still send commands. That is fine on a home network.

**Host check.** Every web request must name the robot in its `Host` header: `bala2.local`, its address, or `localhost`. Otherwise the robot answers 403. A web page on another site can point its own name at the robot's address (DNS rebinding) and then talk to it as if it were that site. Its requests still carry its own name in `Host`, so they stop here. A page you open from the robot (`http://bala2.local/` or `http://192.168.4.1/`) works as before.

## Use it

1. In the project's `CMakeLists.txt`, before `project()`:

   ```cmake
   set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../components")
   set(COMPONENTS main)
   ```

   The second line builds only what the firmware uses. Without it, StackChan's modules are built too.

2. Require it in `main/CMakeLists.txt` with `PRIV_REQUIRES bala2_link`.

3. Add these lines to `sdkconfig.defaults`:

   ```
   CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y
   CONFIG_PARTITION_TABLE_CUSTOM=y
   CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="../../../components/bala2_link/partitions.csv"
   CONFIG_LWIP_IPV6=n
   CONFIG_MDNS_ENABLE_CONSOLE_CLI=n
   ```

4. Call it at boot:

   ```c
   #include "bala2_link.h"

   void app_main(void)
   {
       link_guard(); // first: see "A new app is on trial"
       // ... start the robot ...
       const link_callbacks_t cb = {.on_command = handle_command};
       if (link_start(&cb) != ESP_OK) {
           // no link: the robot still works
       }
   }
   ```

Every field of `link_callbacks_t` can be left out. With no page, `GET /` gives the info line. With no `state_json` or `on_command`, `/state` and `/cmd` are not there.

`link_start()` takes up to about 15 s (the scan and the join). It never stops the firmware: on an error it returns it, and the robot goes on without a link.

## Home networks

The networks come from a file outside the repo, the same one StackChan uses:

```sh
WIFI_ENV=~/wifi.env scripts/build.sh examples/bala2-fire/06-balance
```

The file has `SSID_01`, `PWD_SSID_01`, `SSID_02` and `PWD_SSID_02`. With none set, as in CI, the robot makes its own network. A network with a password must be WPA2 or better: the robot does not join an open network with the same name.

## In QEMU

QEMU has no Wi-Fi radio for the ESP32, but it has an Ethernet card (`open_eth`). With `CONFIG_BALA2_LINK_QEMU_ETH=y` the link runs over that card: the web server and the UDP port work as on the robot, and Wi-Fi stays off. The option is off by default. Never set it in a build for the robot: the real chip has no such card.

[06-balance](../../examples/bala2-fire/06-balance) has it in `sdkconfig.qemu`:

```sh
VARIANT=qemu scripts/build.sh examples/bala2-fire/06-balance
```

## Partitions

`partitions.csv` has two app slots of 3 MB each. It is the table already on our robot. A new table can only go in over USB, because an update over Wi-Fi writes only the app. So do not change the offsets unless you plan to flash over USB. The last 6 MB of the flash are free.

## Safety for a robot that moves

- **Heartbeat.** Once a computer has talked to the robot over UDP, `link_alive()` turns false if it is quiet for 1 second. The firmware decides what that means: 06-balance stops the servo and keeps balancing in place, because a robot that cuts its motors falls over. The web page does not start this rule.
- **No update while it moves.** `can_update()` returns false, and the robot answers 409. `link_updating()` is true while an update is written, so the firmware can refuse to start: flash writes stall both cores for a few milliseconds at a time.
- **Core 0 only.** Wi-Fi, the web server and the UDP task run on core 0. A control loop on core 1 only calls `link_alive()` and `link_updating()`, which read one word each.
- **A bad request does no harm.** A wrong token gives 401, a wrong `Host` or a missing `X-Key` gives 403, an image that is too large or empty gives 400, and the connection closes at once. A stalled upload ends after 3 receive timeouts in a row (30 s).

## A new app is on trial

The Fire's bootloader has no rollback, and a new bootloader can only go in over USB. So the app does it:

1. The update writes `trial = 1` before the restart.
2. `link_guard()` adds 1 at each start of the new app.
3. When the link has been up for 15 s, the app sets `trial` back to 0. `GET /info` shows `on trial` until then.
4. A new app that gets to its third start without that sets the old app to boot again, and restarts.

So a new app that crashes, or cannot bring the link up, gives way to the old one. Pressing reset three times does the same by hand.

Two limits:

- It cannot help when the new app crashes before `link_guard()` runs. Call it first.
- It counts starts. A new app that hangs with no link and never restarts stays there until someone presses reset.

## What we checked on the robot (2026-11-12)

- Wi-Fi join, the page, `/state`, `/cmd`, UDP telemetry and commands, and four updates in a row.
- A new app showed `on trial` and was accepted after 15 s.
- A wrong key, no key and a bad image gave 401, 401 and 400, and the robot did not restart.
- A real rollback: we sent an app that fails on purpose at each start. 12 s after the upload the robot was back on the app it had before, with no help.
- The robot's own network: an app built with no home networks made `BALA2-xxxx`, and a phone on it opened the page at `http://192.168.4.1/`.
- A rollback by hand: that app never left its trial, and two presses of reset brought the old app and the home network back.
