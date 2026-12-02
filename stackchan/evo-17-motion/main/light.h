// light: the LTR553 next to the camera. Light in lux, and its proximity
// sensor (an infrared LED and a sensor that see about 2 cm). track.c uses
// both to decide when movement in the camera means something:
// - too dark: the camera's picture is mostly noise, so no turns;
// - the light changed (a lamp went on or off): the whole picture changes,
//   so the frames around it don't count;
// - something right in front of the camera (a hand): no turns, and the
//   eyes close.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// Add the sensor on tr_board's I2C bus and set up proximity. After
// tr_web_start() (which sets up the light part).
esp_err_t light_start(void);
// From the face task, every frame. Reads the sensor every LIGHT_EVERY_MS.
// True if the light changed a lot since the last read.
bool light_poll(int64_t now);
// The last reading: lux (-1 if none), and if the room is too dark for
// movement, and if something is right in front of the camera.
float light_lux(void);
bool light_dark(void);
bool light_near(void);
// Below this many lux the room is too dark for movement (default 0.5). To
// try it on the robot; kept until a restart. Less than 0: no change.
void light_set_dark(float lux_limit);
// One line for GET /face. Returns its length.
int light_status(char *text, size_t size);
