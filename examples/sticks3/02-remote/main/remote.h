// The remote: the stick's tilt, sent over ESP-NOW (components/tr_remote).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    bool on;         // remote mode (the screen's remote app)
    bool live;       // KEY1 held: the robot follows
    float roll;      // degrees, right side down is positive
    float pitch;     // degrees, nose up is positive
    uint32_t sent;   // messages handed to the radio
    uint32_t failed; // esp_now_send() errors
    int channel;     // Wi-Fi channel the messages go out on (0 = unknown)
} remote_state_t;

// Starts ESP-NOW and the task that sends. Call after tr_ota_start(), which
// starts the Wi-Fi.
esp_err_t remote_start(void);
// Turn remote mode on or off. The screen calls it when the remote app opens
// or closes. Remote mode also ends by itself after 2 min without KEY1.
void remote_enable(bool on);
void remote_get(remote_state_t *out);
// GET /api/remote (JSON) and a line for GET /.
esp_err_t remote_web_start(void);
void remote_status(char *text, size_t size);
