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
| `wpa2-gcmp` | WPA2-PSK GCMP | WPA2 with GCMP-256 in place of CCMP |
| `wpa2-wpa3` | WPA2/WPA3 mixed | Transition mode: WPA2-PSK and WPA3-SAE on one network |
| `wpa3` | WPA3-SAE | WPA3-SAE, PMF required, both ways to make the password element (H2E and hunting-and-pecking). **The default** |
| `wpa3-h2e` | WPA3-SAE H2E | WPA3-SAE with hash-to-element only |
| `wpa3-hnp` | WPA3-SAE H&P | WPA3-SAE with hunting-and-pecking only |
| `wpa3-gcmp` | WPA3 GCMP-256 | WPA3 with SAE-EXT-KEY and GCMP-256, H2E |
| `wpa3-compat` | WPA3 compatible | WPA2 for most clients, and WPA3-SAE for the clients that support WPA3 compatibility mode |

Not possible as an access point on this chip: WEP, WAPI, OWE transition mode, WPA2/WPA3-Enterprise and SAE-PK.

## The screen

- **Top:** the profile, in a color for how strong it is: red for open, orange for WPA1 and TKIP, blue for WPA2, green for WPA3 and OWE. The radio channel is on the right.
- **Left:** the network name, the password and the address of the board (`192.168.4.1`).
- **Right:** a QR code. A phone camera reads it and joins the network.
- **Middle:** the clients (MAC, signal, the end of their IP and the name they give over DHCP), then the last events: joins, leaves with the reason, wrong passwords, DHCP.
- **Bottom:** `<` and `>` pick another profile. **Apply** switches to it. The profile name stays yellow, and nothing changes, until you tap Apply. Clients on the old network drop off when you apply.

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
- **No routing.** Clients get an address from the board's DHCP server (`192.168.4.x`) and can reach only the board. Nothing goes between the lab and the home network (`CONFIG_LWIP_IP_FORWARD=n`, no NAT). The web server (tr_ota's) answers only when a request names `cores3-lite.local` or the board's home address. So a lab client that opens `http://192.168.4.1/` gets `403 Forbidden`: `/ap` is for the home network. Lab clients can still ping `192.168.4.1`.
- **Up to 15 clients**, the chip's limit. ESP-NOW is off, so its keys do not take client slots.
- **The password stays out of the log.** The QR library logs the text it encodes, password included, and `GET /log` is open on the home network, so its log is turned off.

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh cores3-lite/evo-05-ap
curl -m 300 -H "X-Token: <token>" --data-binary @cores3-lite/evo-05-ap/build/ap.bin http://cores3-lite.local/update
```

## Tested

On the board on 2026-12-06:
- The update over Wi-Fi came back valid. The board joined the home network, and the lab network moved to its channel.
- The radio took all 13 profiles, and each one started (an `up:` event).
- A Mac nearby saw the network as None (`open`), WPA Personal (`wpa`), WPA2 Personal (`wpa2`), WPA2/WPA3 Personal (`wpa2-wpa3`) and WPA3 Personal (`wpa3`).
- In esp-emu, the network starts (`ap: up`).

Not tested yet: a client joining each profile, the QR code with a phone, and the touch buttons.
