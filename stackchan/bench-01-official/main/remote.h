// remote: the head follows the StickS3 remote (sticks3/02-remote) over
// ESP-NOW. The message is in components/tr_remote.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// Start ESP-NOW and listen. Call after tr_ota_start(), which starts the Wi-Fi.
esp_err_t remote_start(void);
// True while the stick is in remote mode: a message came in the last 1.5 s.
// Face following and the camera stop then. now is esp_timer_get_time().
bool remote_active(int64_t now);
// Once per frame from the face task, while remote_active() and nothing else
// uses the head. While the user holds the "move" button, the head goes to
// the stick's tilt. Otherwise it stays where it is.
void remote_step(int64_t now);
// Asleep: stop listening for the stick, so the radio can sleep between the
// router's beacons. With ESP-NOW's own setting (listen all the time) the
// radio never turns off. The stick works again when the robot wakes.
void remote_sleep(bool asleep);
// One line for GET /.
void remote_status(char *text, size_t size);
