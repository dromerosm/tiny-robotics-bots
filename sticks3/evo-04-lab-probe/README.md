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

Update the Stick with the application image at `sticks3/evo-04-lab-probe/build/probe.bin` using its normal authenticated OTA update. Press the blue button to start. When the display is asleep, the first press wakes it. The side button steps through the results after a run. From the home network, you can also start the suite with an authenticated `POST /lab/run`. Read the full report at `http://sticks3.local/lab`. The Stick leaves the home network briefly for each case.

## Reading the results

| Check | What the probe records |
| --- | --- |
| Profile and radio | The Core's profile readback, the auth mode reported by the scan, the auth mode on the connection and the pairwise and group ciphers. The driver sometimes reports the cipher as unknown. PMF and the SAE method are settings requested by the client. |
| Connection | Association, DHCP and the HTTP response and profile from the Core's client page. The first disconnect reason survives a successful retry. |
| Negative joins | The six cases from evo-03. A normal join on the same profile precedes and follows each case. The Stick also reads the Core's recent wrong-password events. Reason 210 indicates that the Stick filtered the beacon before trying to join. |
| TLS and mutual TLS | A valid request before and after each negative case. A successful control must receive HTTP 200 with the expected transport. The mutual TLS control also checks the client name. The Stick checks the server identity with the lab CA. This firmware has no trusted clock for checking certificate dates. |
| Lab isolation | An ordinary client request to the Core's management page on the lab address, with working client and home-management controls. A timeout needs a newly observed matching entry in the Core's recent firewall drops. This check covers the lab address and management port used in the test. |
| Continuity and recovery | Core uptime sampled around each block and compared with elapsed time on the Stick. The Stick saves the original profile before changing it, reads it back after restoration and saves the completed report in NVS. On startup it checks for an interrupted run and retries restoration. |

A report line starts with `PASS`, `INCONCLUSIVE`, `FAIL/Core`, `FAIL/Stick` or `FAIL/unknown`. A timeout by itself is inconclusive. The two SAE-method cases illustrate the distinction. The client can establish that it filtered an incompatible beacon. That leaves the AP's response to an actual association attempt unobserved.

## Hardware results, 7 December 2026

The final run took 6 minutes 58 seconds. The Stick recorded 34 passes and five inconclusive results across 39 checks. All twelve profiles gave the Stick an address and returned the expected profile from `/me`. A separate Mac took 89 uptime samples from the Core over the same period. Every request succeeded and the clock advanced consistently.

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

The Core already publishes its active profile, uptime, recent firewall drops and some Wi-Fi events. These additions to its management interface would let a later Stick firmware resolve more cases.

- Give TLS handshakes a boot-relative timestamp, listener port, peer address and outcome. Record the server's reason when a client omits its certificate. A client should be able to match its refusal to one server event between its two successful controls.
- Give firewall drops and Wi-Fi authentication events a monotonic sequence number and boot ID. Keep the existing source and destination fields. Two runs from the same station should be able to identify their own events even when the last eight entries look alike.
- Report the advertised security settings separately from the active profile name. Where the driver exposes them, include per-client authentication and cipher details and state whether it reused an existing security association. Mark unavailable fields explicitly. A second receiver is still needed for an independent observation of the beacon.
