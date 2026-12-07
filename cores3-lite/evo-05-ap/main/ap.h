// ap: the lab access point. One security profile at a time (open, OWE, WPA,
// WPA2, WPA3...), kept in NVS. The board stays on the home Wi-Fi at the same
// time (tr_ota), but nothing is routed between the two networks.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define AP_MAX_CLIENTS 15 // the ESP32-S3's limit, with no ESP-NOW keys

typedef struct {
    const char *key;    // for HTTP: "wpa3", "wpa2-pmf"...
    const char *label;  // for the screen, at most 17 characters
    const char *detail; // one line for GET /ap
    bool password;      // needs a password (8 to 63 characters)
} ap_profile_t;

int ap_profile_count(void);
const ap_profile_t *ap_profile(int index);
int ap_profile_find(const char *key); // -1 if no such profile

typedef struct {
    int profile;
    char ssid[33];
    char password[64];
    bool hidden;
    int channel;     // used while the board is off the home Wi-Fi
    int max_clients; // 1 to AP_MAX_CLIENTS
} ap_settings_t;

// Start the access point with the saved settings (a new random password on
// the first boot). Call after tr_ota_start().
esp_err_t ap_start(void);
// True once ap_start() has run. The web server starts before it (tr_ota), so
// the HTTP handlers and the status line check this first.
bool ap_ready(void);
void ap_get(ap_settings_t *settings);
// Check, save and use new settings. Clients on the old network drop off.
// NULL when it worked, else a short reason ending in "\n".
const char *ap_apply(const ap_settings_t *settings);

typedef struct {
    uint8_t mac[6];
    int rssi;
    uint32_t ip; // 0 until DHCP gave one
    char name[24];
    uint32_t joined_s; // uptime when it joined
} ap_client_t;
int ap_clients(ap_client_t *out, int max);

// The access point's channel and IPv4 address (network byte order).
int ap_channel(void);
uint32_t ap_ip(void);

// The firewall saw a DHCP request from mac, with the name it sent in option
// 12 (len 0 if it sent none). Safe from lwIP's task.
void ap_dhcp_seen(const uint8_t *mac, const char *name, size_t len);

// The profile running now (an index), without taking the lock.
int ap_active_profile(void);

// The last events (join, leave, wrong password...), oldest first, one line each.
#define AP_EVENT_LEN 64
int ap_events(char (*lines)[AP_EVENT_LEN], int max);

// Goes up on every change of settings, clients or events, so the screen
// knows when to draw again.
uint32_t ap_version(void);

// One line for GET / (tr_ota_add_status).
void ap_status(char *text, size_t size);
