# 05-ap

The CoreS3 Lite as a Wi-Fi access point for a lab. It makes one network with the security you pick, so you can test clients against each mode: a laptop, a phone, or another board (StickS3, CoreS3, CoreP4X).

It starts from [01-ota](../evo-01-ota) and has only this job: no talk, no photos. To go back to the knight, send [04-talk](../evo-04-talk) over Wi-Fi. All CoreS3 Lite evos use the same partition table, so an update works in both directions.

## Security profiles

With ESP-IDF 6.1, the ESP32-S3 can offer these modes as an access point. The evo has all of them.

| Profile | On the screen | What it is |
| --- | --- | --- |
| `open` | Open | No security at all |
| `owe` | OWE | Enhanced Open: no password, but each client gets its own key. PMF is required. OWE only: the ESP32-S3 cannot offer OWE transition mode |
| `wpa` | WPA (TKIP) | WPA1 with TKIP. Old and broken, for tests only. Recent macOS and iOS will not join it |
| `wpa-wpa2` | WPA/WPA2 mixed | WPA1 and WPA2, TKIP and CCMP |
| `wpa2` | WPA2-PSK | WPA2 with CCMP (AES). PMF is optional |
| `wpa2-pmf` | WPA2-PSK + PMF | The same, with PMF (802.11w) required |
| `wpa2-wpa3` | WPA2/WPA3 mixed | Transition mode: WPA2-PSK and WPA3-SAE on one network |
| `wpa3` | WPA3-SAE | WPA3-SAE, PMF required, both ways to make the password element (H2E and hunting-and-pecking). **The default** |
| `wpa3-h2e` | WPA3-SAE H2E | WPA3-SAE with hash-to-element only |
| `wpa3-hnp` | WPA3-SAE H&P | WPA3-SAE with hunting-and-pecking only |
| `wpa3-gcmp` | WPA3 GCMP-256 | WPA3 with SAE-EXT-KEY and GCMP-256, H2E. A StickS3 joins it, but its ESP32-S3 station reports the cipher as unknown |
| `wpa3-compat` | WPA3 compatible | WPA2 for most clients, and WPA3-SAE for the clients that support WPA3 compatibility mode |

Not possible as an access point on this chip: WEP, WAPI, OWE transition mode, WPA2/WPA3-Enterprise and SAE-PK. WPA2 with GCMP-256 is not here either: the radio took the setting but still offered CCMP (seen by a StickS3 on 2026-12-06).

## The screen

- **Top:** the profile, in a color for how strong it is: red for open, orange for WPA1 and TKIP, blue for WPA2, green for WPA3 and OWE. The radio channel is on the right.
- **Left:** the network name, the password and the address of the board (`192.168.4.1`).
- **Right:** a QR code. A phone camera reads it and joins the network.
- **Middle:** the clients (MAC, signal, the end of their IP and the name they give over DHCP), then the last events: joins, leaves with the reason, wrong passwords, DHCP.
- **Bottom:** `<` and `>` pick another profile. **Apply** switches to it. The profile name stays yellow, and nothing changes, until you tap Apply. Clients on the old network drop off when you apply.

The screen turns off after a minute without a touch. A touch wakes it and does nothing else, so you never press a button you cannot see. The access point keeps working while the screen is off.

## For the lab clients

A client on the lab network gets:

- **An address** from the board's DHCP server (`192.168.4.2` and up). DHCP offers no router and no DNS server, because the lab has no way out. A phone then keeps its mobile data for the Internet.
- **Ping** to `192.168.4.1`.
- **A page** at `http://192.168.4.1:8080/`, read only. It shows the client's own connection (address, MAC, signal, DHCP name, time connected) and the network (name, security, channel, number of clients). It never shows the password or the other clients.
- **`http://192.168.4.1:8080/me`**: the same as `key=value` lines (`ip`, `mac`, `rssi`, `name`, `connected_s`, `network`, `profile`, `channel`), for a board in the lab.

- **HTTPS** with the lab's own CA, for TLS tests:
  - `https://192.168.4.1/` (port 443): the board proves who it is with a certificate for `192.168.4.1`.
  - `https://192.168.4.1:8443/` (mutual TLS): the client must show a certificate from the lab CA too. `/me` then names it (`client_cn=`).
  - `http://192.168.4.1:8080/ca.pem`: the lab CA, to install on a phone or a laptop so it trusts the board.
    On an iPhone, open it in Safari, install the profile in Settings, then turn it on in Settings > General > About > Certificate Trust Settings. The profile must be `cores3-lab CA` (valid to 2036). If you install the certificate from Safari's warning page instead, you get the board's own certificate (`192.168.4.1`), and iOS never trusts that.

  On every port, `/me` says how the client came in (`transport=http`, `https` or `mtls`).

Nothing else answers on the lab side.

## Certificates

The lab has a CA of its own. [`tls/make-certs.sh`](tls/make-certs.sh) makes it, with the board's server certificate and one client certificate per name. Keys are EC P-256. They go to a folder outside this repo, because the folder holds private keys:

```bash
tls/make-certs.sh ~/.secrets/lab-tls sticks3 cores3 corep4x laptop
CORES3_LITE_OTA_TOKEN=<token> tls/send-certs.sh ~/.secrets/lab-tls
```

[`tls/send-certs.sh`](tls/send-certs.sh) sends the CA, the server certificate and its key to the board over the home network, with the update token. The board keeps them in NVS (never in the firmware) and starts HTTPS at once. Run `make-certs.sh` again with new names to add clients: it keeps the CA. `GET /tls` shows what the board holds (never the key). `tls/send-certs.sh --delete` removes them all, and HTTPS stops.

A board in the lab builds the CA into its firmware to check the server, and its own client certificate and key for port 8443.

## Over Wi-Fi

From the home network, at `http://cores3-lite.local/`:

```bash
curl http://cores3-lite.local/ap                                 # settings, clients, events
curl -H "X-Token: <token>" http://cores3-lite.local/ap           # the same, with the password
curl -X POST -H "X-Token: <token>" "http://cores3-lite.local/ap?profile=wpa2-wpa3"
curl -X POST -H "X-Token: <token>" "http://cores3-lite.local/ap?ssid=lab-01&password=new-pass-123&hidden=1&max=4"
```

POST changes only what you give: `profile`, `ssid` (1 to 32 characters), `password` (8 to 63), `hidden` (0 or 1), `channel` (1 to 13) and `max` (1 to 15 clients). The values are kept in NVS. On the first boot the board makes a random 12-character password. `GET /` has one line about the lab network, and `GET /log` keeps the events.

## How it works

- **One radio, two networks.** The board stays on the home Wi-Fi (tr_ota, for updates) and runs the lab network at the same time. One radio means one channel, so the lab network uses the home network's channel. The `channel` setting counts only while the board is off the home network.
- **The two networks stay apart.** Nothing is routed between them (`CONFIG_LWIP_IP_FORWARD=n`, no NAT). That alone is not enough: lwIP takes a packet for any of the board's addresses, on any interface. So a lab client could still reach the board's home address, and tr_ota's web server, by sending to it through the AP. A small firewall in lwIP's input hooks (`firewall.c`) stops this:
  - From the lab, only ping, DHCP and TCP 8080, 443 and 8443 to the AP's own address get through. IPv6 from the lab is dropped (the lab has none).
  - From home, a packet must be for the home address, so home devices cannot reach the AP's address or the lab page.
  - The lab page also checks that each request comes from `192.168.4.x`, and mDNS runs only on the home network.
  - `GET /ap` counts what the firewall dropped, and lists the last 8 packets it dropped from the lab (source, destination, protocol, port), to see why something is blocked.
- **Separate web servers.** tr_ota's server (port 80: status, `/ap`, `/ap/events`, `/tls`, `/log`, updates) is for the home network. The lab pages have servers of their own: port 8080 (`lab.c`), and 443 and 8443 (`tls.c`).
- **Up to 15 clients**, the chip's limit. ESP-NOW is off, so its keys do not take client slots.
- **DHCP names.** ESP-IDF 6.1's DHCP server keeps the last name a client sent and never clears it. So a client that sends no name, like an iPhone, came out with the name of the board before it. The firewall now reads the name (option 12) in each DHCP request, per MAC, and the evo uses that one. A client that sends no name shows none.
- **The password stays out of the log.** The QR library logs the text it encodes, password included, and `GET /log` is open on the home network, so its log is turned off.

## Event history, for tests

A test client needs to know which board event belongs to its own request. Two requests can look the same, so a matching line alone proves nothing. The board keeps one numbered history of the last 64 events. Read it from the home network:

```bash
curl http://cores3-lite.local/ap/events            # all 64
curl "http://cores3-lite.local/ap/events?since=41" # only events after number 41
```

The first line is `boot=<id> built="<date time>" uptime_ms=... oldest=<n> newest=<n> since=<n> count=<n>`. The boot ID is random and new on every start. Numbers only go up. If `oldest` is higher than `since + 1`, events were lost before you read them.

Then one line per event, oldest first:

```text
n=6 t=22961 profile=wpa3 kind=served if=home peer=<home-ip>:62743 local=<home-ip>:80 route=/ap status=200
n=12 t=37500 profile=wpa3 kind=tls-ok if=home peer=... local=...:8443 listener=8443 conn=2 client_cn=laptop
n=14 t=37922 profile=wpa3 kind=tls-fail if=home peer=... local=...:8443 listener=8443 conn=3 code=-0x7480 reason=no-client-certificate
```

| `kind` | When | Extra fields |
| --- | --- | --- |
| `drop` | The firewall dropped a TCP connection attempt (a SYN) | `peer`, `local` (no route or status: the request never reached a web server) |
| `deny` | A lab page refused a request (403: not from the lab) | `peer`, `local`, `route`, `status` |
| `served` | `GET /ap` answered | `peer`, `local`, `route`, `status` |
| `tls-ok` | A TLS handshake worked on 443 or 8443 | `listener`, `conn`, `client_cn` (`none` when no certificate was checked) |
| `tls-fail` | A TLS handshake failed | `listener`, `conn`, `code` (the TLS library's error), `reason` |
| `wifi` | Join, leave, wrong password, DHCP, profile change | `detail`, the same text as the event list in `GET /ap`. A join adds `auth=unknown cipher=unknown sa=unknown`: the AP driver does not report them |

Every line has `if` (`lab` or `home`, the interface the request came in on) and the profile that was active. The history never holds tokens, passwords, keys or response bodies. Other dropped packets (mDNS, IPv6, retries) are only counted in `GET /ap`, so they cannot push the useful events out.

To tie a response to its event:
- `GET /ap` sends `X-Lab-Resource: management-ap` and `X-Lab-Event: <boot>-<n>`, the number of its own `served` event. `GET /ap/events` sends `X-Lab-Resource: management-events`.
- The lab pages send `X-Lab-Resource: lab-page`, `lab-me` or `lab-ca`. An error answer sends none.
- Over HTTPS, `/me` adds `tls_conn=<n>`, the `conn` of its `tls-ok` event.

ESP-IDF gives the TLS error code in an event of its own, with no connection in it. The board puts it on a `tls-fail` line only when that failure and that code are the only ones within one second. When two handshakes fail close together, both show `code=unknown reason=unknown`: no code is better than the code of another connection.

One limit: when the client closes the connection itself during the handshake (for example, it does not trust the server), the socket can be gone before the board reads it. That `tls-fail` line then shows `listener=0` and no peer, but it keeps its code. On the bench this happened in one of two runs.

So a lab client that tries `http://192.168.4.1/ap` can show that it was blocked: it reads `newest` first, sends the request, then finds a new `drop` line with its own address and `local=192.168.4.1:80`. If it ever got an answer with `X-Lab-Resource: management-ap`, that would prove it reached the management page.

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh cores3-lite/evo-05-ap
curl -m 300 -H "X-Token: <token>" --data-binary @cores3-lite/evo-05-ap/build/ap.bin http://cores3-lite.local/update
```

## Tested

On the board on 2026-12-06:
- The update over Wi-Fi came back valid. The board joined the home network, and the lab network moved to its channel.
- The radio took all 13 profiles of that day, and each one started (an `up:` event). One of them, WPA2 with GCMP-256, was removed later: it still offered CCMP.
- A Mac nearby saw the network as None (`open`), WPA Personal (`wpa`), WPA2 Personal (`wpa2`), WPA2/WPA3 Personal (`wpa2-wpa3`) and WPA3 Personal (`wpa3`).
- In esp-emu, the network starts (`ap: up`).
- The firewall and the lab page (2026-12-06, later): from home, the lab page at the board's home address answers 403. tr_ota's pages work as before. A StickS3 joined, got `192.168.4.2` by DHCP, and the firewall dropped 7 IPv4 and 7 IPv6 packets from it (none of them ping, DHCP or port 8080).

- A phone joined the lab network by scanning the QR code and opened the lab page (the owner, 2026-12-06).
- The same iPhone, with the lab CA installed and trusted, opened `https://192.168.4.1/` with no warning (the owner, 2026-12-06).

- HTTPS, from home (2026-12-06; the pages answer 403 there, but the TLS part is the same). 443 verified against the lab CA, with TLS 1.2 (ECDHE-ECDSA-AES256-GCM-SHA384) in about 0.7 s. 8443 with a lab client certificate passed in about 1.5 s, and the board logged its name. 8443 with no client certificate, or with one from another CA, failed in the handshake. Without the lab CA, the client did not trust the server.
- The four web servers need more than lwIP's default 10 sockets: with 10, the server on 8443 could not start (`ENFILE`). `CONFIG_LWIP_MAX_SOCKETS` is 24.
- HTTPS from a lab client: a StickS3 ran four TLS cases five times in a row (443 with the lab CA, 443 with a wrong CA, 8443 with its client certificate, 8443 with none). Each one gave the expected result, and the board logged `CN=sticks3`. Two requests on one connection (keep-alive) also work, on 443 and 8443.
- Stack: with 8 KB, the server on 443 crashed during the TLS handshake (a stack overflow, seen on the USB console). The handshake needs about 9.3 KB, so the HTTPS servers now have 12 KB. The lab pages log the stack each server has left (`lab: stack left`), and the page buffers come from the heap.

- Event history, from home (2026-12-07): each `GET /ap` named its own new `served` event. On 8443, a request with no client certificate between two valid ones gave `tls-fail` with `code=-0x7480 reason=no-client-certificate`, its own port, peer and connection number. The two valid ones gave `tls-ok` with `client_cn=laptop`. The boot ID changed after an update.

- Bench run with the StickS3 lab probe (evo-04), 2026-12-07, this build (commit on the `cores3-lite-evo-05-events` branch, built Dec 7 14:39:12). Two full runs in a row from the same Stick, 46 pass, 0 fail, 4 inconclusive each. I recorded the event history every 10 s during both runs, with no gap.
  - **Lab isolation, all 12 profiles, both runs: blocked.** On each profile, the Stick's `GET http://192.168.4.1/ap` from the lab got no answer, and a new `drop` event showed its own lab address and `local=192.168.4.1:80`, on that profile. Each run found its own events (run 1: events 18 to 139, run 2: 238 to 359). The public page (`lab-me`) and management from home (`management-ap`) worked as controls. All 72 drops went to port 80. All 66 `served` events came from home, none from the lab.
  - **TLS:** on 8443, the request with no client certificate gave `tls-fail` with `reason=no-client-certificate`, from the Stick's address, between two `tls-ok` controls with `client_cn=sticks3`. The Stick now passes this case.
  - **Still inconclusive** (the Stick cannot see them): the GCMP-256 cipher, the WPA3 compatibility element, and the two SAE method mismatches, where the Stick drops the beacon before it tries to join.

- Security tests from the lab (2026-12-07): full TCP and UDP scans, broken DHCP, HTTP and TLS input, held connections, a second client, and the home pages without a token. The board never restarted. Lab clients can reach each other: the Wi-Fi driver passes frames between them, so we accept it and asked Espressif for a setting. Held connections could block HTTPS for others: shorter timeouts fixed most of it. Details in [evo-05-ap-security-tests.md](../docs/evo-05-ap-security-tests.md).

Not tested yet: the touch buttons.
