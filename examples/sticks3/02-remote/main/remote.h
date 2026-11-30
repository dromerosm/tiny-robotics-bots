// The remote: the stick's tilt, sent over ESP-NOW (components/tr_remote).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    bool on;         // remote mode (KEY2)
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
// A key press from tr_stick: KEY2 (1) turns remote mode on and off.
void remote_key(int key);
void remote_get(remote_state_t *out);
// GET /api/remote (JSON) and a line for GET /.
esp_err_t remote_web_start(void);
void remote_status(char *text, size_t size);
