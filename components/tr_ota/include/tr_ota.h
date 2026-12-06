// tr_ota: home Wi-Fi, updates over Wi-Fi and rollback for StackChan examples.
//
// Every example that runs on the robot needs this. An app sent over Wi-Fi
// boots "on trial" and must mark itself valid, or the robot goes back to the
// old app on the next restart. An app without this code also can't take the
// next update.
//
// After tr_ota_start() the robot:
// - joins the strongest of the two networks set at build time (see README.md),
//   and joins again when the link drops
// - is at http://stackchan.local/ (mDNS)
// - serves GET / (status: firmware, uptime, memory, Wi-Fi, and lines the
//   example adds with tr_ota_add_status()) and POST /update (a new app image, with
//   the header "X-Token: <token>"; the token is shown only on the USB port)
// - serves GET /log: the last 4 KB of ESP_LOG lines, kept across restarts
//   (not power cuts). printf output is not in it, and neither is the token.
// - answers 403 to any request whose Host header is not this device
//   (<hostname>.local, its IP, or localhost), so a page on another site cannot
//   read it through DNS rebinding
// - marks an app on trial valid once it has Wi-Fi and the web server runs, or
//   goes back to the old app if there is no Wi-Fi within 60 seconds
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

// Start all of the above. It returns at once and does not wait for Wi-Fi, so
// the example can go on without a network. It sets up NVS, esp_netif and the
// default event loop if the example has not done it yet. Call it once.
esp_err_t tr_ota_start(void);

// Add a line (or a few) to the status on GET /. fn writes text ending in "\n"
// into text. It runs in the web server's task each time someone asks. Up to
// 4 functions; call before or after tr_ota_start().
typedef void (*tr_ota_status_fn)(char *text, size_t size);
esp_err_t tr_ota_add_status(tr_ota_status_fn fn);

// Add an endpoint of the example to the web server (up to 20), before or after
// tr_ota_start(). For anything that changes the robot, check the token first:
//   if (!tr_ota_token_ok(req)) return ESP_OK;   // it has sent the 403 answer
// Return ESP_OK after an error answer too: ESP_FAIL makes the server close the
// connection and log "uri handler execution failed", with no reason.
esp_err_t tr_ota_add_uri(const httpd_uri_t *uri);
bool tr_ota_token_ok(httpd_req_t *req);

// Send an error answer, like tr_ota_send_error(req, "409 Conflict", "no servos\n").
// It closes the connection after it when the request has a body.
void tr_ota_send_error(httpd_req_t *req, const char *status, const char *text);

// The status text of GET / (one item per line), for a screen.
void tr_ota_status_text(char *text, size_t size);

// The update token, for the robot's own screen only. Never log it or send
// it over the network: whoever has it can flash the robot.
const char *tr_ota_token(void);

// Lend the Wi-Fi station to the example, for a test on another network. tr_ota
// leaves the home network and stops joining it until tr_ota_wifi_resume().
// Meanwhile the example may set its own station config and connect; updates
// work only when the stick is back home. Returns ESP_OK once the station is
// free, ESP_ERR_TIMEOUT if the Wi-Fi task did not let go in time, or
// ESP_ERR_INVALID_STATE before tr_ota_start() or while the app is on trial.
esp_err_t tr_ota_wifi_pause(int timeout_ms);
// Give the station back: tr_ota scans and joins the home network again.
void tr_ota_wifi_resume(void);
// Wait until the station has an address on the home network. False after
// timeout_ms, or while the station is lent.
bool tr_ota_wifi_wait(int timeout_ms);

// The running app's state ("valid", "on trial", ...) and why the robot last
// restarted ("power on", "crash", ...), as GET / shows them.
const char *tr_ota_state(void);
const char *tr_ota_last_restart(void);

#ifdef __cplusplus
}
#endif
