# evo-05-ap: security tests from the lab

**7 December 2026.** We attacked the CoreS3 Lite lab access point ([evo-05-ap](../evo-05-ap/)) the way a lab client could. The attacker knows the lab password and is on the lab Wi-Fi. A second view watched the board from the home network the whole time.

**Result:** the board never restarted. Its boot ID stayed the same through 47 minutes of scans, broken packets and held connections. From the lab, only the three lab services answer. We found two problems:

1. Lab clients can reach each other. The access point passes traffic between them. **Accepted:** ESP-IDF has no way to stop it, so we wrote it down and asked Espressif for one.
2. Any lab client could block HTTPS for the others by holding three connections open. **Fixed** in the same change: shorter timeouts make each idle connection cost about 3 seconds instead of 14.

## Setup

- **Board:** evo-05-ap with the event history (#18), the review fixes (#21) and the screen timer (#22), on profile `wpa3`.
- **Attacker:** a Mac. Its Wi-Fi joined the lab (`192.168.4.x`) and its Ethernet stayed on the home network. Each test socket was bound to the Wi-Fi interface, so lab traffic never went out the wrong way.
- **Tools:** short Python scripts that use only the standard library: a TCP connect scan, a UDP probe and a broken-input sender. No `nmap` or `scapy`: without root they cannot send raw packets on macOS, and the scripts needed none. The scripts lived in a temporary folder and were deleted after the tests.
- **Crash check:** after each block, the Mac read the boot ID and uptime from `GET /ap/events` on the home network. A new boot ID would mean the board restarted.
- **Second client:** an iPhone that joined with the QR code on the screen, and the StickS3 running [evo-04-lab-probe](../../sticks3/evo-04-lab-probe/).

## What we tested

| Test | What we did | Result |
| --- | --- | --- |
| TCP ports | Connect to all 65,535 ports of `192.168.4.1` | Only 443, 8080 and 8443 answer. The firewall dropped the rest without a reply (131,030 packets, SYNs and their retries) |
| UDP ports | Send to all 65,535 ports | Nothing answers, and no "port unreachable" comes back to show which ports exist. DHCP (67) answers only real DHCP |
| IPv6 | Ping all nodes on the lab link | The board does not answer. The firewall counts and drops IPv6 from the lab |
| Lab to home | A host route on the Mac sent packets for the board's home address and for the home router to `192.168.4.1`, out the lab Wi-Fi only. Then TCP to 80, 443, 8080 and 8443, UDP and ping | Nothing came back. The board got every packet and dropped it: one `drop` event per try, with `if=lab` and the home address as `local`. The firewall drops every lab packet whose destination is not `192.168.4.1` or a broadcast, and lwIP has no IP forwarding |
| DHCP input | 539 broken DHCP packets: cut short, options that run past the end, a 255-byte name, binary names, wrong magic, 400 random option blocks, 100 random packets | No restart. The new name reader (#21) skips what it cannot trust |
| HTTP on 8080 | 77 requests: an 8 KB request line, 300 headers, an 8 KB header, a NUL in the path, `/../`, `%2e%2e`, false lengths, and the management routes | No restart. `/ap`, `/ap/events`, `/update` and `/tls` give 404 on 8080, also with a spoofed `Host`. Long lines give 414, a NUL gives 400 |
| TLS on 443 and 8443 | 80 broken handshakes: random bytes, a record that promises 64 KB, a huge handshake length, a real ClientHello cut short | No restart |
| Held connections | Open 10 connections and send nothing | 8080: a new request still works (old ones are dropped first). 443 and 8443: see finding 2 |
| Client to client | Mac and iPhone on the lab at the same time | The Mac pinged the iPhone and learned its MAC by ARP. See finding 1 |
| DHCP names | The iPhone sends no DHCP name | It shows with no name. The Mac shows its own. No name left over from another client (the #21 fix) |
| Home: no token | `GET /ap`, `/ap/events`, `/log`, `/tls` without `X-Token` | They answer, as designed for the home network. `/ap` hides the lab password (`send X-Token to see it`). `/log` and `/tls` hold no token, password or private key |
| Home: guess the token | 100 `POST /update` with random tokens | Each wrong try takes about 5 seconds. The token has 128 bits, so guessing is not practical |
| StickS3 probe | A full evo-04 run during the tests | 46 pass, 0 fail, 4 inconclusive (the known ones: GCMP-256 cipher, compat element, two SAE method mismatches) |

## Findings

### 1. Lab clients can reach each other (accepted)

The ESP32-S3 access point passes frames from one station to another inside the Wi-Fi driver. They never reach lwIP, so the firewall hook does not see them. ESP-IDF 6.1 has no setting to stop this (we checked the `esp_wifi` headers).

**Risk:** one lab client can scan or attack another. The board itself and the home network stay safe.

We checked the driver: the forwarding happens inside its binary library, before any hook we can use. ESP-IDF has no setting for it in its headers or its Kconfig.

**Decision:** accept it. The lab is for testing clients, and many home routers do the same. We did not give clients a `/32` netmask over DHCP: it only stops clients that follow the rules (an attacker adds a route, as we did for the lab to home test), and it gives phones a fake router. We asked Espressif for a client isolation setting on the access point ([esp-idf#19584](https://github.com/espressif/esp-idf/issues/19584)). If they add one, we will turn it on.

### 2. HTTPS could be blocked from the lab (fixed)

The HTTPS servers on 443 and 8443 keep at most 3 open connections each. If a client opens 3 and sends nothing, new clients get no answer. The board closes one held connection about every 14 seconds, so the block lasts about 55 seconds. A client that keeps reconnecting can hold it for as long as it likes. The management page on the home network kept working, and HTTPS came back on its own when the client stopped.

**Risk:** only availability, and only from a client that knows the lab password.

**Cause:** in ESP-IDF 6.1 the TLS handshake runs in the server's only task. So one client that connects and sends nothing holds every other client off until the handshake times out. Each read in the handshake also waits `recv_wait_timeout` (5 s by default) before the timeout is checked.

**Fix** (`tls.c`): `tls_handshake_timeout_ms = 2000` and `recv_wait_timeout = 1` on both HTTPS servers. Measured from the lab, on 443:

| Case | Before | After |
| --- | --- | --- |
| Normal request | 0.5 s | 0.5 s |
| New request with 1 idle connection held | about 14 s | 3.3 s |
| New request with 3 idle connections held | no answer | 9.4 s |
| A client that keeps 3 idle connections open for 30 s | half the requests failed | 7 of 7 answered, most in under 4 s |

**What is left:** a client that keeps opening idle connections can still slow HTTPS down by a few seconds. A full fix needs a handshake that does not block the server task, which `esp_https_server` does not offer. A limit per client in the firewall would also hit Safari, which opens up to six connections at once, so we did not add one. We went down to 2 s and 1 s, not lower, so that the StickS3's mutual TLS (it signs with its ESP32) still has time.

## Not tested

- **Wi-Fi frame attacks** (deauthentication against `wpa2-pmf`, SAE flooding): they need a radio that can send raw frames. The Mac cannot, and ESP-IDF blocks deauthentication frames.
- **Physical access:** secure boot and flash encryption are off, and the serial console prints the update token. Anyone holding the board can read everything. This is accepted for a desk lab.
