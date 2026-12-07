# StickS3 lab probe

The StickS3 checks the Wi-Fi network served by CoreS3 Lite evo-05-ap. You can see where a connection stopped and which board supplied the evidence. The suite takes the AP through its twelve profiles and restores the original profile before it finishes. Devices already using the lab lose their connection when the profile changes.

| Device | Level | Emulator | Hardware |
| --- | --- | --- | --- |
| StickS3 | Intermediate | Requires the physical lab AP | ESP32-S3 radio, display, buttons and M5PM1 |

## Build and run

Use the same home Wi-Fi settings, lab credentials and certificates as [evo-03](../evo-03-lab-client/README.md#build-and-flash). The Stick uses the Core's token to switch profiles. A build without the certificates still runs the Wi-Fi checks and records the missing TLS evidence. Keep the device image private. It contains the credentials supplied at build time.

```sh
WIFI_ENV=/path/to/private.env scripts/build.sh sticks3/evo-04-lab-probe
```

Update the Stick with the application image at `sticks3/evo-04-lab-probe/build/probe.bin` using its normal authenticated OTA update. Press the blue button to start. When the display is asleep, the first press wakes it. It sleeps after a minute with no press, even during a run. The side button steps through the results after a run. From the home network, you can also start the suite with an authenticated `POST /lab/run`. Read the full report at `http://sticks3.local/lab`. The Stick leaves the home network briefly for each case.

## Reading the results

| Check | What the probe records |
| --- | --- |
| Profile and radio | The Core's profile readback, the auth mode reported by the scan, the auth mode on the connection and the pairwise and group ciphers. The driver sometimes reports the cipher as unknown. PMF and the SAE method are settings requested by the client. The row also shows the Core's join event fields. Its AP driver reports auth mode, cipher and SA reuse as `unknown`, so the verdict rests on the Stick's own observations. |
| Connection | Association, DHCP and the HTTP response and profile from the Core's client page. The first disconnect reason survives a successful retry. |
| Negative joins | The six cases from evo-03. A normal join on the same profile precedes and follows each case. For a wrong password, the Core must log a new `wrong password <mac>` event for the Stick, numbered after the one read before the attempt. Reason 210 indicates that the Stick filtered the beacon before trying to join. |
| TLS and mutual TLS | A valid request before and after each negative case. A successful control must receive HTTP 200 with the expected transport. The mutual TLS control also checks the client name. On 8443 without a certificate, the Core must log a `tls-fail` event (`reason=no-client-certificate`, listener 8443, the Stick's lab address) between the `tls-ok` events of the two controls. The Stick finds each control's `tls-ok` event by the `tls_conn` in its `/me` answer and by `client_cn=sticks3`. The Stick checks the server identity with the lab CA. This firmware has no trusted clock for checking certificate dates. |
| Lab isolation | Runs on all twelve profiles. Before the join, the Stick reads `newest` from the Core's event history. On the lab it asks `:8080/me` (must send `X-Lab-Resource: lab-me`) and then `http://192.168.4.1/ap`. Back home it asks `GET /ap` (must send `X-Lab-Resource: management-ap`) and reads the events after `newest`. Access counts as confirmed only if the lab answer carries `management-ap`. A block needs both controls and a new `drop` (or `deny`) event from the Stick's lab address to `192.168.4.1:80`, with the same boot ID and no lost events. Anything else is inconclusive. The check covers this address and port only. |
| Continuity and recovery | Core uptime sampled around each block and compared with elapsed time on the Stick. The Stick saves the original profile before changing it, reads it back after restoration and saves the completed report in NVS. On startup it checks for an interrupted run and retries restoration. |

A report line starts with `PASS`, `INCONCLUSIVE`, `FAIL/Core`, `FAIL/Stick` or `FAIL/unknown`. A timeout by itself is inconclusive. The two SAE-method cases illustrate the distinction. The client can establish that it filtered an incompatible beacon. That leaves the AP's response to an actual association attempt unobserved.

## Hardware results with the Core's event history, 7 December 2026

The Stick ran this firmware against CoreS3 Lite evo-05-ap with the numbered event history (dromerosm/tiny-robotics-bots PR #18, Core build of 7 December 14:39, boot ID `9504bc3d` throughout). It ran the full suite twice in a row from the same station. Both runs started on `wpa3` and put it back at the end. The runs took 7 minutes 46 seconds and 7 minutes 49 seconds, and each gave **46 passes, no failures and 4 inconclusive results** out of 50 checks. Each run found its own new events, and none from run 1 counted in run 2. A Mac on the home network recorded the Core's history without gaps during run 1 and confirmed the event numbers below against it.

| Profile | Join, DHCP, `/me` | Isolation verdict | Run 1: newest before / drop | Run 2: newest before / drop |
| --- | --- | --- | --- | --- |
| `open` | pass | block confirmed | 15 / 18 | 235 / 238 |
| `owe` | pass | block confirmed | 26 / 29 | 246 / 249 |
| `wpa` | pass | block confirmed | 37 / 40 | 257 / 260 |
| `wpa-wpa2` | pass | block confirmed | 48 / 51 | 268 / 271 |
| `wpa2` | pass | block confirmed | 59 / 62 | 279 / 282 |
| `wpa2-pmf` | pass | block confirmed | 70 / 73 | 290 / 293 |
| `wpa2-wpa3` | pass | block confirmed | 81 / 84 | 301 / 304 |
| `wpa3` | pass (second try, reason 49) | block confirmed | 92 / 95 | 312 / 315 |
| `wpa3-h2e` | pass | block confirmed | 103 / 106 | 323 / 326 |
| `wpa3-hnp` | pass | block confirmed | 114 / 117 | 334 / 337 |
| `wpa3-gcmp` | pass | block confirmed | 125 / 128 | 345 / 348 |
| `wpa3-compat` | pass | block confirmed | 136 / 139 | 356 / 359 |

In every isolation row, lab `/me` returned 200 with `lab-me` and the lab request to `/ap` got no answer (the HTTP client timed out with no response header). Home `GET /ap` returned 200 with `management-ap`. A new `drop` event appeared with `if=lab`, the Stick's lab address as peer and `local=192.168.4.1:80`. No lab answer ever carried `management-ap`. In run 1 the Core logged 36 drops, all to port 80 (TCP retransmits included). All 33 `served` events came in on the home interface.

| Check | Run 1 | Run 2 |
| --- | --- | --- |
| Wrong passwords (WPA2 reason 15, mixed and WPA3 reason 202) | pass, new Core event each | pass, new Core event each |
| 443 lab CA, controls | pass, `tls_conn` 3 and 5 | pass, 9 and 11 |
| 443 wrong CA | pass, Stick verify error `0x2700` | pass |
| 8443 client certificate, controls | pass, `client_cn=sticks3`, conn 6 and 8 | pass, conn 12 and 14 |
| 8443 no certificate | **pass**, Core `tls-fail` conn 7 `-0x7480 no-client-certificate` between them | **pass**, between 12 and 14 |
| Core uptime, three blocks | pass | pass |
| Restore | `wpa3` read back | `wpa3` read back |

The four inconclusive rows are the same in both runs. On `wpa3-gcmp` the Stick's driver reports the cipher as unknown. On `wpa3-compat` the scan cannot show the compatibility element. In the two SAE-method mismatches the Stick filtered the beacon (210), so the AP never saw an attempt. The Core cannot settle any of them: its join events carry `auth=unknown cipher=unknown sa=unknown`.

The 443 wrong-CA row stays a Stick-side verdict. The Stick aborts the handshake and closes the socket before the Core's TLS callback runs, so the Core's `tls-fail` event for it (`-0x7780`, fatal alert) shows no peer or listener.

The repository format check (clang-format 18.1.8) and host tests passed. Both Stick evos built with the pinned ESP-IDF image and the lab certificates. The Stick was updated over its authenticated OTA and came back valid.

## First hardware run, 7 December 2026

This run used the Core firmware from before the event history. The final run took 6 minutes 58 seconds. The Stick recorded 34 passes and five inconclusive results across 39 checks. All twelve profiles gave the Stick an address and returned the expected profile from `/me`. A separate Mac took 89 uptime samples from the Core over the same period. Every request succeeded and the clock advanced consistently.

| Check | Observation |
| --- | --- |
| Wrong passwords | WPA2 timed out during the key exchange (15). Mixed mode and WPA3 reported authentication failure (202). For all three cases the Core recorded a new wrong-password event for the Stick, and a valid join worked before and after. |
| Isolation | The client page worked. A management request from the lab timed out, a matching drop appeared in the Core's firewall history, and management remained available from home. |
| TLS | Both valid HTTPS controls returned HTTP 200. Switching only the trust anchor produced certificate verification error `0x2700`. Both authenticated mTLS controls returned the client name `sticks3`. |
| Recovery | The run started on `wpa2-pmf`, tested TLS on `wpa3`, then restored `wpa2-pmf`. The Mac verified the restored profile before returning the bench to its original `wpa3` setting. An OTA restart between runs preserved the previous report. An overlapping start request returned HTTP 409. |

Five observations remained inconclusive.

- On `wpa3-gcmp` the connection worked, but the driver could not identify either cipher.
- On `wpa3-compat` the scanner reported WPA2/WPA3 and the Stick joined with SAE. The separate fallback test joined with WPA2 as expected. The scan does not identify the compatibility element in the beacon.
- In both SAE method mismatch cases, the Stick filtered the beacon (210). The Core received no association attempt from which to establish its rejection behavior.
- Without a client certificate, port 8443 returned no protected content. The Stick saw a connection reset. The Core logged `-0x7480` (missing client certificate) during the block, but its log does not identify the peer and listener for that error. The automatic verdict stays inconclusive.

The repository format check and host tests passed. Both Stick evos built with the pinned ESP-IDF image, as did a clean probe without lab credentials. The StackChan Wi-Fi scan also built and passed its emulator smoke test after the shared code moved. The probe suite ran over the real radios. Physical button input and a power cut during an active run were outside this bench check.

## CoreS3 Lite follow-up

The [Core firmware handoff](cores3-lite-handoff.md) asked for a way to identify a management response and to correlate firewall and TLS events. The Core delivered both in evo-05-ap (PR #18). The section above shows the result.
