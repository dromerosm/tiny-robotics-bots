# CoreS3 Lite handoff for the Wi-Fi lab

Implement these changes in `cores3-lite/evo-05-ap` in the bots repository. The paired client is `sticks3/evo-04-lab-probe`. The first deliverable is enough evidence to answer one question for each profile: **did a client connected only to the lab Wi-Fi receive the Core's management page without sending a management token?**

The management resource used by the probe is `GET /ap` on port 80. The public client resource is `GET /me` on port 8080. On 7 December 2026, the Stick received the expected public response on all twelve profiles. It checked the management resource only on WPA3. That request timed out, the Core recorded a matching firewall drop, and management remained available from home. Management access on the other eleven profiles is untested. The suite's 34 passes cover several kinds of checks.

## 1. Make management access measurable

Start in `main/web.c` and `main/firewall.c`. Preserve the existing separation between the home and lab interfaces. Give a successful management response a stable, non-secret identifier, such as a response header specific to the management handler. Keep the existing response body compatible with evo-03 and evo-04. The public page and generic error responses must have distinct identities.

On the home management interface, expose a bounded history that can distinguish a firewall drop, an explicit denial and a management handler serving a response. Record a boot ID, increasing event number, uptime, active profile, ingress interface, peer address, local address and port, and outcome. Include the route and HTTP status when the request reaches the web handler. A packet dropped by the firewall has no HTTP route or status. Expose the oldest and newest retained event numbers so a reader can detect a gap. Keep tokens, passwords, private keys and response bodies out of the history.

Use these decisions when reviewing the hardware results:

| Verdict for management exposure | Evidence required |
| --- | --- |
| Access confirmed | The lab client received identifiable management content. The response identifier and a fresh home-side event can corroborate which handler served it. An HTTP 200 alone is insufficient. |
| Block confirmed for this request | The public client control and the home management control worked, and a fresh matching Core event shows a drop or denial. Record which interface, address and port were checked. |
| Inconclusive | A timeout without a matching event, a missing control, or an event overwritten before it could be read. |

**Acceptance.** Run the WPA3 check twice from the same station. Each run must identify its own new event even if both requests look identical. Confirm that home still serves the identifiable management response and that the public client page still works. Record one row per profile when extending coverage. Evo-04 currently schedules the isolation check only on WPA3. Covering the other eleven requires a separate bench run or a later Stick change. The Core implementation can ship with those rows explicitly marked untested.

## 2. Identify the TLS connection that failed

In `main/tls.c`, record the listener port, peer address, connection ID, boot ID, uptime and handshake outcome. Preserve the TLS library's error code. If a client identity was verified, record its certificate name. A missing certificate has no verified name.

**Acceptance.** On port 8443, bracket a request without a client certificate with two valid requests. The two controls should receive HTTP 200 and report `client_cn=sticks3`. The middle request should receive no protected content. Its server event should identify the peer, listener and missing-certificate reason. The existing firmware logged `-0x7480` during this test, but the error line lacked the peer and listener needed for automatic attribution.

## 3. Report what the radio can establish

In `main/ap.c` and the management output in `main/web.c`, label the configured profile and driver-reported connection details separately. Include authentication mode, cipher and security association reuse where the driver exposes them. Give association and wrong-password events the same boot ID and event numbering as firewall events. Use an explicit unknown value for unavailable fields.

**Acceptance.** On `wpa3-gcmp`, a successful join and an unknown cipher must remain distinguishable. On `wpa3-compat`, retain the observed authentication mode for both the SAE join and the WPA2 fallback. For the two SAE method mismatches, the Stick filtered the beacon before association. An absent Core event cannot establish how the AP would handle an attempt.

## Deliver with the Core change

Run the repository format check, host tests and firmware build. Record the firmware revision, tested profiles, results and any missing evidence in the Core evo README. On hardware, verify that the original AP profile is restored after the test. The [Stick bench results](README.md#hardware-results-7-december-2026) provide the comparison point.
