# 03-lab-client

The StickS3 as a Wi-Fi client for the CoreS3 Lite's lab network ([evo-05-ap](../../cores3-lite/evo-05-ap)). The access point has 12 security profiles, from open to WPA3 with GCMP-256. The stick joins each one and shows what happened: the auth mode, the cipher, PMF, the time to join and to get an address, and the reason when it fails. It also checks the access point's HTTPS servers, with and without a client certificate.

| | |
| --- | --- |
| **Device** | StickS3 (ESP32-S3) |
| **Level** | Intermediate |
| **Emulator** | No: the emulator has no access point to join and no power chip |
| **Hardware used** | KEY1 and KEY2, ST7789P3 screen, M5PM1 (power), Wi-Fi |

## Buttons

| | |
| --- | --- |
| **KEY2** (the side button) | Picks the next test: all profiles, auto, TLS, negative, then each profile |
| **KEY1** (the blue button) | Starts the test on the screen |

When the screen is off, the first press only wakes it. The screen turns off after a minute with no press, even while a test runs. Only a press wakes it.

The tests:

| Test | What it does |
| --- | --- |
| All profiles | For each of the 12 profiles: switch the access point to it, join, keep the result. At the end the access point goes back to the profile it had. About 4 minutes |
| Auto | Joins the access point as it is now, with what it offers |
| TLS | Joins as Auto does, then runs four TLS checks against the access point (see [TLS](#tls)) |
| Negative | Six joins that should fail, or show a known downgrade (see [Negative joins](#negative-joins)). About 1.5 minutes |
| One profile | Switches the access point to that profile, joins, and puts the access point back |

To switch the access point, the stick needs its token (see [Build and flash](#build-and-flash)). Without the token, only Auto and TLS are in the list.

## The screen

- **Before a test:** the name of the test, what it does, and its last result. For "all profiles" it is a table, one small line per profile.
- **During a test:** the step (for example `All 5/12  4 ok`), what the stick does now (`AP to wpa2`, `joining the lab`, `joined, waiting for DHCP`, `pinging the AP`, `going back home`), the seconds since the start, and the last try.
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

## Negative joins

The other tests check that the stick gets in when it should. This one checks that it stays out when it should not. For each case the stick switches the access point to a profile, then asks for it the wrong way:

| Case | Access point | The stick | Should |
| --- | --- | --- | --- |
| wpa2 bad pass | `wpa2` | A wrong password | be refused |
| mixed bad pass | `wpa2-wpa3` | A wrong password | be refused |
| wpa3 bad pass | `wpa3` | A wrong password | be refused |
| h2e to h&p AP | `wpa3-hnp` | Hash-to-element only | be refused |
| h&p to h2e AP | `wpa3-h2e` | Hunting-and-pecking only | be refused |
| compat as wpa2 | `wpa3-compat` | WPA3 compatible mode off | join, with WPA2 |

A refusal counts only if the radio gave a reason, and not "AP not found". So a missing access point does not pass as a refusal. The last case is a downgrade on purpose: it shows that a client without WPA3 compatible mode gets WPA2 on that profile.

The stick cannot be a client without PMF. In ESP-IDF 6.1 the station always offers PMF (`pmf_cfg.capable` is deprecated), so "a client with no PMF is refused" needs another device.


The access point serves its page for lab clients over HTTPS too ([evo-05-ap](../../cores3-lite/evo-05-ap)): on port 443 it checks only the server, and on port 8443 it also wants a client certificate signed by the lab CA. The TLS test runs four cases and checks that each one ends as it should:

| Case | The stick sends | Should |
| --- | --- | --- |
| 443 lab CA | Verifies the server with the lab CA | connect, and `/me` says `transport=https` |
| 443 wrong CA | Verifies the server with another CA | fail the server check |
| 8443 cert | The lab CA, and its own client certificate (`CN=sticks3`) | connect, and `/me` says `transport=mtls` and `client_cn=sticks3` |
| 8443 no cert | The lab CA, no client certificate | be refused by the server |

The server certificate names the address (`192.168.4.1`), and the stick checks that name. The stick has no clock, so certificate dates are not checked (`CONFIG_MBEDTLS_HAVE_TIME_DATE` is off).

The certificates come from a folder given at build time, `LAB_TLS_DIR`, and are built into the app: `ca.pem` (the lab CA), `wrong-ca.pem` (any other CA, for the second case), `client.pem` and `client.key` (the stick's certificate). They never go into git. Docker sees only the repo, so put the folder under `.tools/`, which git ignores, and give its path from the repo root. Without `LAB_TLS_DIR` the app builds without the TLS test. A wrong CA is easy to make:

```bash
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout /dev/null \
  -subj "/CN=not the lab CA" -days 3650 -out .tools/lab-tls/wrong-ca.pem
```

The client key is in the app image, as the tokens are. Do not share the image.

## Web

| | |
| --- | --- |
| `GET /` | tr_ota's status, with a line about the last try |
| `GET /lab` | The last try, the TLS and negative results, and a table of the last run: auth, cipher, PMF, PWE, join time, time to an address, RSSI, address, pings, what the access point says, and the reason for a failure |
| `POST /lab/test?profile=all` | Starts a test, with the stick's token (`X-Token`). `profile` is `all`, `auto`, `tls`, `neg` or a profile key (`wpa2`, `wpa3-h2e`, ...) |
| `POST /update` | A new app, with the token, as in 01-ota |

## Build and flash

The lab settings come from an env file at build time, like `wifi.env`. They never go into git:

```
LAB_SSID=cores3-lab
LAB_PASS=<the lab password: GET /ap on the CoreS3 Lite, with its token>
LAB_AP_TOKEN=<the CoreS3 Lite's update token>
LAB_AP_HOST=cores3-lite.local
LAB_TLS_DIR=.tools/lab-tls   # optional, for the TLS test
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
- All profiles, three runs: **13 of 13 passed** every time (the access point still had `wpa2-gcmp` then). At the end the access point went back to `wpa3`.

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
- **`wpa2-gcmp` gave CCMP.** The access point's beacon said CCMP, not GCMP-256, so the profile did not set GCMP under WPA2. The access point has dropped this profile since.
- **`wpa3-gcmp` joins, but the station cannot name the cipher.** ESP-IDF reports `WIFI_CIPHER_TYPE_UNKNOWN` (12) for SAE-EXT-KEY with GCMP-256.
- **No router from DHCP.** The access point's DHCP offers no router, since the lab has no way out, so the gateway is 0.0.0.0. The stick then uses the access point's fixed address, `192.168.4.1`, for the ping and the page. Before this fix the ping and the page went to 0.0.0.0 and failed. After it: 5 of 5 pings, and the page named the right profile.
- **The access point restarts sometimes** (an update). It then answers 503 "starting", or nothing. The stick tries again for up to 30 seconds before it gives up.

TLS, on the access point's `wpa3` profile: **4 of 4 as expected**.

| Case | Result | Time |
| --- | --- | --- |
| 443 lab CA | connected, `/me` says `transport=https` | 2.0 s |
| 443 wrong CA | refused by the stick, `-0x2700` (server certificate not trusted) | 0.25 s |
| 8443 cert | connected, `/me` says `transport=mtls` and `client_cn=sticks3` | 2.5 s |
| 8443 no cert | refused by the server, `-0x0050` (connection reset) | 1.6 s |

The time covers the TCP connect, the handshake and the `/me` request. A good connection takes about 2 s on the stick. With the first access point build of 2026-12-06, the access point restarted three times during TLS runs. The cause was a stack overflow in its TLS server task during the handshake. With the fixed build (bigger stacks, page buffers on the heap), three runs in a row gave 4 of 4, with no crash. In one run, `8443 no cert` ended with `-0x7280` (the server closed the connection) instead of `-0x0050`. It is still a refusal.

Negative joins, two runs: **6 of 6 as expected** both times. At the end the access point went back to `wpa3`.

| Case | Result | Reason |
| --- | --- | --- |
| wpa2 bad pass | refused | 15, 4-way handshake timeout |
| mixed bad pass | refused | 202, auth failed |
| wpa3 bad pass | refused | 202, auth failed |
| h2e to h&p AP | refused | 210, no AP with this security |
| h&p to h2e AP | refused | 210, no AP with this security |
| compat as wpa2 | joined with WPA2 | - |

What this shows, and what it does not:

- **A wrong password does not get in,** with WPA2 (the 4-way handshake fails) or with SAE (the SAE exchange fails). On `wpa2-wpa3` the stick chose SAE, so this run did not try a wrong WPA2 password on the mixed profile.
- **The SAE method cases are refused by the stick, not by the access point.** Reason 210 means the stick read the beacon, saw that the method does not match, and did not try. That shows the beacon advertises the method right. It does not show that the access point would refuse a client that tries the other method anyway.
- **`wpa3-compat` gives WPA2 to a client without compatible mode.** That is how the mode is meant to work, and it is the price of using it.

Not tested yet: a client without PMF, a hidden network, and a client that sends the wrong SAE method anyway.
