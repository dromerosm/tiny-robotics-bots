# tr_ota

Home Wi-Fi, updates over Wi-Fi (OTA) and rollback for StackChan examples. [05-ota](../../stackchan/evo-05-ota) shows it on its own.

Every example that runs on the robot needs it. An app sent over Wi-Fi boots "on trial" and must mark itself valid. If it does not, the robot goes back to the old app on the next restart. An app without this component also can't take the next update.

## Use it

1. Add the components folder to the project's `CMakeLists.txt`, before `project()`:

   ```cmake
   set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../components")
   ```

2. Require it in `main/CMakeLists.txt` with `PRIV_REQUIRES tr_ota`.

3. Add these lines to `sdkconfig.defaults`. They set 16 MB flash, the two app slots and rollback:

   ```
   CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y
   CONFIG_PARTITION_TABLE_CUSTOM=y
   CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="../../../components/tr_ota/partitions.csv"
   CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
   ```

4. Call it once at boot:

   ```c
   #include "tr_ota.h"

   ESP_ERROR_CHECK(tr_ota_start());
   ```

`tr_ota_start()` returns at once. It does not wait for Wi-Fi, so the example keeps running with or without a network. It sets up NVS, `esp_netif` and the default event loop if the example has not done it yet.

## Wi-Fi networks

Up to three networks are set at build time from a file outside the repo. The third one is optional:

```sh
SSID_01=first-network
PWD_SSID_01=its-password
SSID_02=second-network
PWD_SSID_02=its-password
SSID_03=My iPhone
PWD_SSID_03=its-password
```

Write the names with no quotes, exactly as the network shows them (spaces too). The Docker build reads the file as it is.

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh stackchan/<evo>
```

`scripts/build.sh` passes the file's lines to the build as environment variables, and the component's `Kconfig` reads them. The passwords end up in `sdkconfig`, `build/` and `out/`, which git ignores. Without `WIFI_ENV` (as in CI), the robot joins esp-emu's built-in network, `myssid`.

At boot the robot scans and joins the known network with the strongest signal. When the link drops, it scans again. While it has a network it does not scan, so it does not move to a stronger one.

The third network is a fallback, for a phone's hotspot. The robot joins it only when neither of the first two is in range, so at home it never uses the phone's data. For an iPhone hotspot:

- Turn on **Maximize Compatibility** (Settings → Personal Hotspot). Without it, an iPhone 12 or later may use only 5 GHz, and the ESP32-S3 only sees 2.4 GHz.
- iOS shows the network only while the Personal Hotspot screen is open, or while something is connected. Open that screen until the robot joins. With no network it scans about every 7.5 s.
- Your Mac must join the same hotspot to reach `stackchan.local`.

### Lend the station to the example

An example can borrow the Wi-Fi station for a test on another network, as [StickS3 evo-03-lab-client](../../sticks3/evo-03-lab-client) does:

```c
if (tr_ota_wifi_pause(10000) == ESP_OK) {  // tr_ota leaves home and stops joining it
    // set your own station config, esp_wifi_connect(), test ...
    esp_wifi_disconnect();
    tr_ota_wifi_resume();                  // tr_ota scans and joins home again
}
tr_ota_wifi_wait(30000);                   // true once home gives an address
```

The radio has one station, so the device is on one network at a time. While the example has the station, updates and the web pages do not work from home. `tr_ota_wifi_pause()` does not lend the station while a new app is on trial: the new app must reach home first, or it goes back to the old one.

## On the network

| | |
| --- | --- |
| Name | `stackchan.local` (mDNS). Another device sets its own name with `CONFIG_TR_OTA_HOSTNAME`, for example `bridge` for `bridge.local` |
| `GET /` | Status as plain text: firmware, slot and its state, uptime, why it last restarted, free memory, Wi-Fi (network, signal, channel, IP), plus lines the example adds |
| `GET /log` | The last 4 KB of `ESP_LOG` lines, oldest first. Kept in RTC memory, so they survive a restart, a crash or a rollback (not a power cut). Each boot adds a line `--- boot, last restart: ... ---` |
| `GET /favicon.ico`, `GET /apple-touch-icon.png` | The robot icon: an SVG for the browser tab, and a 180 x 180 PNG for Safari, which asks for it (also as `apple-touch-icon-precomposed.png`) when you save the page to the home screen. `touch-icon.py` draws the PNG from the same shapes as `favicon.svg` |
| `POST /update` | A new app image (`build/<project>.bin`, not the merged image), with the header `X-Token: <token>` |

An example adds its own endpoints with `tr_ota_add_uri()`, up to 24. Endpoints that change the robot call `tr_ota_token_ok(req)` first: it checks `X-Token`, sends the 403 answer and writes a line to `/log`. The token must match exactly, with no letter more or less. The web server cuts a longer header to fit and still says it is fine, so the length is checked first. The handler then returns `ESP_OK`, because the answer is sent. With `ESP_FAIL` the server closes the connection and logs only `uri handler execution failed`, with no reason. `tr_ota_send_error()` sends other errors the same way. [07-head](../../stackchan/evo-07-head-web) does this.

An example adds its own lines to `GET /` with `tr_ota_add_status(fn)`, up to 4. `fn` writes text that ends in `\n`. It runs in the web server's task each time someone asks. For example, `tr_ota_add_status(tr_board_status)` adds the battery (see [tr_board](../tr_board)).

A browser that opens `/` goes to `/app` when the example has a page there. `curl` still gets the text.

`GET /log` only has `ESP_LOG` lines, not `printf` output. The token is printed with `printf` on purpose, so it never reaches `/log`, which anyone on the network can read.

`GET /` and `GET /log` are open to anyone on the network by default, so a browser can read them. A robot with a microphone or a camera can close them: with `CONFIG_TR_OTA_PRIVATE_READS=y` they need the `X-Token` header too, like `POST /update` (cores3-lite evo-06 does this). The icons stay open. The Wi-Fi driver's own logs are cut to warnings, so the 4 KB hold more useful lines. The log does show the network name.

Every endpoint, ours and the example's, first checks the `Host` header. It must be `<hostname>.local`, the device's IP or `localhost` (the emulator), with or without a port. Anything else gets a 403. This stops DNS rebinding: a web page on another site points its own name at the robot's address and reads the open pages, like `/log`, through the visitor's browser. Its requests still carry its own name in `Host`. A request with no `Host` at all (HTTP/1.0) passes, because browsers always send one.

The token is made at random on the first boot, after Wi-Fi starts (`esp_random()` is only truly random once the radio runs), and saved in NVS. It is shown only on the USB port. A new flash over USB erases it and makes a new one.

```bash
curl -H "X-Token: <token>" --data-binary @stackchan/<evo>/build/<project>.bin http://stackchan.local/update
```

An empty image, or one larger than the app slot, gets 400 before the flash is touched. An upload that stalls ends after 3 receive timeouts in a row (30 s).

## Shared with BALA2

The checks above live in two small files, so [bala2_link](../bala2_link) uses the same code:

- `tr_guard.c` (`tr_guard.h`): the `Host` check and the constant-time compare. It is plain C, with no ESP-IDF, so `scripts/test-host.sh` tests it on a computer (`tests/host/test_guard.c`).
- `tr_ota_parts.c` (`tr_ota_parts.h`): read or make a secret in NVS, check `Host` or a secret header without sending an answer, write an app image to the next slot, and serve the page icon.

A firmware that uses only these does not link `tr_ota.c`, so tr_ota's Wi-Fi task, web server and log stay out of it.

## Rollback

An app on trial is marked valid once it has Wi-Fi, because the web server already runs. With no Wi-Fi within 60 seconds, it goes back to the old app. If it crashes before that, the bootloader goes back on the next boot. An app flashed over USB is not on trial.

Tested on the robot on 2026-10-31, with this component inside `05-ota`: an update was back in 6 s and marked valid. A build for a network that does not exist was back on the old app after 67 s.

## stackchan.local and IPv6

The robot has an IPv6 link-local address (`fe80::...`) next to its IPv4 address. Without it, mDNS answered the IPv6 question (AAAA) with no IPv6 address and without saying there is none. macOS (curl, ssh) then waited 5 s on every lookup of `stackchan.local`. Safari did not wait, because it uses the IPv4 address as soon as it has it. Now the lookup takes about 7 ms, also while the robot sleeps, and the requests go over IPv6.

The examples set `CONFIG_LWIP_IPV6_DUP_DETECT_ATTEMPTS=0`. With the duplicate address check, the address never became valid on our network. **[inference]** The router may send the robot's own check back to it. The address comes from the robot's MAC address, so a duplicate is very unlikely.
