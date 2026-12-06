# 03-lab-client

The StickS3 as a Wi-Fi client for the CoreS3 Lite's lab network ([evo-05-ap](../../cores3-lite/evo-05-ap)). The access point has 13 security profiles, from open to WPA3 with GCMP-256. The stick joins each one and shows what happened: the auth mode, the cipher, PMF, the time to join and to get an address, and the reason when it fails.

| | |
| --- | --- |
| **Device** | StickS3 (ESP32-S3) |
| **Level** | Intermediate |
| **Emulator** | No: the emulator has no access point to join and no power chip |
| **Hardware used** | KEY1 and KEY2, ST7789P3 screen, M5PM1 (power), Wi-Fi |

## Buttons

| | |
| --- | --- |
| **KEY2** (the side button) | Picks the next test: all profiles, auto, then each profile |
| **KEY1** (the blue button) | Starts the test on the screen |

When the screen is off, the first press only wakes it. The screen turns off after a minute with no test.

The tests:

| Test | What it does |
| --- | --- |
| All profiles | For each of the 13 profiles: switch the access point to it, join, keep the result. At the end the access point goes back to the profile it had. About 4 minutes |
| Auto | Joins the access point as it is now, with what it offers |
| One profile | Switches the access point to that profile, joins, and puts the access point back |

To switch the access point, the stick needs its token (see [Build and flash](#build-and-flash)). Without the token, only Auto is in the list.

## The screen

- **Before a test:** the name of the test, what it does, and its last result. For "all profiles" it is a table, one small line per profile.
- **During a test:** the step (for example `All 5/13  4 ok`), what the stick does now (`AP to wpa2`, `joining the lab`, `joined, waiting for DHCP`, `pinging the AP`, `going back home`), the seconds since the start, and the last try.
- **A result:** PASS or FAIL, the auth mode, the cipher, PMF (required or optional), the PWE for WPA3 (`H2E`, `H&P` or `both`), the address and RSSI, the time to join and to get an address, or the reason for the failure.

## How it works

The stick has one radio and one Wi-Fi station, so it is on one network at a time. Most of the time it is on the home network, where updates work (tr_ota). For each try it borrows the station:

1. `tr_ota_wifi_pause()`: tr_ota leaves home and stops joining it.
2. Join `cores3-lab` with the security of the profile, and wait for an address from DHCP.
3. Ping the access point (`192.168.4.1`) and ask its page for lab clients (`:8080/me`). The page says which profile the access point runs and how it hears the stick.
4. Leave, then `tr_ota_wifi_resume()`: the stick is back home in about 4 seconds.

When a test switches profiles, the stick first sends `POST http://cores3-lite.local/ap?profile=<key>` from home, with the access point's token.

The trade-off: during a try the stick is not on the home network, so updates and its web page do not answer. A try takes a few seconds. All profiles take about 4 minutes, with short visits home in between. A second station would need a second radio.

**A pass** means the stick joined with the profile's security and got an address from DHCP. DHCP already sends data both ways over the new keys. The ping and the page are extras, because the access point's firewall decides what gets through. If the page names another profile, the try fails.

**The stick asks for exactly the profile's security,** not "anything that works". For WPA3 profiles, WPA3 is the weakest mode it accepts, and PMF is required. For `wpa3-h2e` it uses only hash-to-element, and for `wpa3-hnp` only hunting-and-pecking. For OWE it turns on `owe_enabled`. So a pass means the stick really used that mode. Auto is different: it scans first and takes what the access point offers. ESP-IDF refuses open and OWE networks when a password is set, so Auto leaves the password out for them.

## Web

| | |
| --- | --- |
| `GET /` | tr_ota's status, with a line about the last try |
| `GET /lab` | The last try, and a table of the last run: auth, cipher, PMF, PWE, join time, time to an address, RSSI, address, pings, what the access point says, and the reason for a failure |
| `POST /lab/test?profile=all` | Starts a test, with the stick's token (`X-Token`). `profile` is `all`, `auto` or a profile key (`wpa2`, `wpa3-h2e`, ...) |
| `POST /update` | A new app, with the token, as in 01-ota |

## Build and flash

The lab settings come from an env file at build time, like `wifi.env`. They never go into git:

```
LAB_SSID=cores3-lab
LAB_PASS=<the lab password: GET /ap on the CoreS3 Lite, with its token>
LAB_AP_TOKEN=<the CoreS3 Lite's update token>
LAB_AP_HOST=cores3-lite.local
```

`LAB_AP_TOKEN` is only needed to switch profiles. It is the CoreS3 Lite's update token: anyone who reads it from the stick's flash can flash the CoreS3 Lite. Do not share the stick's image (`build/`, `out/`).

```bash
cat path/to/wifi.env path/to/lab.env > /tmp/lab.env   # home Wi-Fi + the lab lines
WIFI_ENV=/tmp/lab.env scripts/build.sh sticks3/evo-03-lab-client
curl -m 300 -H "X-Token: <token>" --data-binary @sticks3/evo-03-lab-client/build/lab.bin http://sticks3.local/update
```

It uses the same name (`sticks3`), partition table and token as 01-ota and 02-remote, so you can switch between them over Wi-Fi. To go back to the remote, build [02-remote](../evo-02-remote) with its pairing keys and send `build/remote.bin` the same way.

## Tested

On the stick on 2026-12-06. The access point was on the home network's channel (1).

- The update over Wi-Fi came back valid, and the stick went back home after each try.
- All profiles, three runs: **13 of 13 passed** every time. At the end the access point went back to `wpa3`.

| Profile | Auth the stick saw | Cipher (pairwise/group) | Join | Address |
| --- | --- | --- | --- | --- |
| open | open | none | 24 ms | 1.0 s |
| owe | OWE | CCMP | 1.1 s | 2.1 s |
| wpa | WPA | TKIP | 0.1 s | 1.1 s |
| wpa-wpa2 | WPA2 | CCMP/TKIP | 0.1 s | 1.1 s |
| wpa2 | WPA2 | CCMP | 0.1 s | 1.1 s |
| wpa2-pmf | WPA2 | CCMP | 0.1 s | 1.1 s |
| wpa2-gcmp | WPA2 | CCMP (see below) | 0.1 s | 1.1 s |
| wpa2-wpa3 | WPA3-SAE | CCMP | 0.9 s | 1.9 s |
| wpa3 | WPA3-SAE | CCMP | 3.5 s (2nd try) | 4.5 s |
| wpa3-h2e | WPA3-SAE | CCMP | 0.9 s | 1.9 s |
| wpa3-hnp | WPA3-SAE | CCMP | 0.8 s | 1.8 s |
| wpa3-gcmp | WPA3-SAE | unknown (see below) | 0.9 s | 1.9 s |
| wpa3-compat | WPA3-SAE | CCMP | 0.9 s | 1.9 s |

What we learned:

- **Transition modes pick WPA3.** In `wpa2-wpa3` and `wpa3-compat`, the stick accepted WPA2 or better, and joined with SAE.
- **SAE takes about 0.8 s more than WPA2.** WPA2 joins in about 50 ms.
- **A second try after another SAE network.** When a WPA3 profile comes right after another SAE one, the first try fails with reason 49 (invalid PMKID). The stick offers the key it saved from the last SAE join. The access point has just restarted, so it no longer has that key. The second try does a full SAE and passes.
- **`wpa2-gcmp` gives CCMP.** The access point's beacon says CCMP, not GCMP-256. The profile does not seem to set GCMP under WPA2.
- **`wpa3-gcmp` joins, but the station cannot name the cipher.** ESP-IDF reports `WIFI_CIPHER_TYPE_UNKNOWN` (12) for SAE-EXT-KEY with GCMP-256.
- **No router from DHCP.** The access point's DHCP offers no router, since the lab has no way out, so the gateway is 0.0.0.0. The stick then uses the access point's fixed address, `192.168.4.1`, for the ping and the page. Before this fix the ping and the page went to 0.0.0.0 and failed. After it: 5 of 5 pings, and the page named the right profile.
- **The access point restarts sometimes** (an update). It then answers 503 "starting", or nothing. The stick tries again for up to 30 seconds before it gives up.

Not tested yet: a profile the stick should fail (a wrong password, or H2E only against hunting-and-pecking only), and a hidden network.
