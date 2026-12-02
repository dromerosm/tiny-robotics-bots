// tr_ota_parts: the pieces of tr_ota that another link can use without the
// rest of tr_ota (its Wi-Fi task, its server, its rollback). bala2_link uses
// them, so both robots have one Host guard, one token check, one way to make
// a key and one update writer. tr_ota.c uses them too.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

// Read a secret from NVS (namespace ns, key key), or make one on the first
// boot: chars random characters with no 0/o or 1/l, so it is easy to read
// from a screen. out needs chars + 1 bytes. Call after nvs_flash_init(), and
// after the radio has started if you can: only then is esp_random() truly
// random.
esp_err_t tr_ota_nvs_secret(const char *ns, const char *key, char *out, size_t chars);

// True if the request's Host header names this device (see tr_guard.h): name
// is the mDNS name without ".local", ip the device's IPv4 address as text (or
// NULL). It sends nothing.
bool tr_ota_host_is(httpd_req_t *req, const char *name, const char *ip);

// True if the header holds exactly secret, in constant time. It sends nothing.
bool tr_ota_header_is(httpd_req_t *req, const char *header, const char *secret);

// Write the request's body (an app image) to the next OTA slot and set it to
// boot. NULL when it worked; otherwise a short reason ending in "\n", and
// *status gets the HTTP status to send. With unwatch_idle0, the task watchdog
// stops watching core 0's idle task while the flash is written: a long update
// keeps core 0 busy (BALA2 Fire). A stalled upload ends after 3 receive
// timeouts in a row.
const char *tr_ota_write_image(httpd_req_t *req, bool unwatch_idle0, const char **status);

// GET /favicon.ico: the robot icon (an SVG). Both robots serve this one file.
esp_err_t tr_ota_favicon(httpd_req_t *req);

#ifdef __cplusplus
}
#endif
