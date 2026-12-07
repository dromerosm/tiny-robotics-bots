// events: one numbered history of what happened on the board, for tests.
//
// Firewall drops, refused and served requests, TLS handshakes and Wi-Fi
// events all go into one ring, with the same boot ID and one increasing
// number. A client that tests the board (the StickS3 lab probe) can then
// tell its own new event from an old one that looks the same. GET /ap/events
// shows the ring on the home network. It never holds tokens, passwords, keys
// or response bodies.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    EV_DROP,     // the firewall dropped a TCP connection attempt
    EV_DENY,     // a web handler refused the request
    EV_SERVED,   // the management handler (GET /ap) answered
    EV_TLS_OK,   // a TLS handshake worked
    EV_TLS_FAIL, // a TLS handshake failed
    EV_WIFI,     // join, leave, wrong password, DHCP, profile change
} event_kind_t;

typedef enum {
    EV_IF_NONE,
    EV_IF_LAB,  // the lab network (the AP)
    EV_IF_HOME, // the home network (the station)
} event_if_t;

typedef struct {
    uint32_t n;          // set by events_add
    uint32_t uptime_ms;  // set by events_add
    uint8_t profile;     // set by events_add: the active profile
    uint8_t kind;        // event_kind_t
    uint8_t ingress;     // event_if_t
    uint8_t proto;       // IP protocol, 0 if none
    uint32_t peer_ip;    // network byte order, 0 if none
    uint32_t local_ip;   // network byte order, 0 if none
    uint16_t peer_port;  // 0 if none
    uint16_t local_port; // 0 if none
    uint16_t status;     // HTTP status, 0 if none
    int32_t code;        // TLS library error, 0 if none
    uint32_t conn;       // TLS connection number, 0 if none
    char route[16];      // HTTP route, "" if none
    char detail[80];     // free text: client name, Wi-Fi event
} event_t;

// Call once, early. The boot ID is random, new on every start.
void events_init(void);
uint32_t events_boot_id(void);

// Copy *e into the ring and return its number. Safe from any task,
// including lwIP's (the firewall), but not from an interrupt.
uint32_t events_add(event_t *e);

// The error code of a failed TLS handshake, which ESP-IDF reports in an event
// of its own. events_read puts it on its EV_TLS_FAIL event when that is sure.
void events_tls_code(int32_t code);

// Events numbered after `since`, oldest first, at most max. *oldest and
// *newest are the numbers the ring holds now (both 0 when it is empty), so
// a reader can see if events were lost.
int events_read(uint32_t since, event_t *out, int max, uint32_t *oldest, uint32_t *newest);

// The ingress of a request that came to local address ip (network order).
event_if_t events_ingress(uint32_t local_ip);

// Fill peer and local address and port from a connected socket.
void events_from_socket(int fd, event_t *e);
