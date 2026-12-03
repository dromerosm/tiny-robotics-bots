// look: one picture from the camera for the talk's look tool (talk.c).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define LOOK_W 640
#define LOOK_H 480

// Start the camera at 640 x 480, let its exposure settle, take one frame,
// make it a JPEG and stop the camera. *jpg is heap memory: free() it.
// hold(true) is called just before the camera starts and hold(false) just
// after the frame it keeps (the audio must be off then); NULL for none.
esp_err_t look_capture(uint8_t **jpg, size_t *len, void (*hold)(bool on));

// GET /look.jpg (token): a test picture, as look takes it.
esp_err_t look_start(void);
// The steps of the last picture, in ms (for GET /talk).
const char *look_info(void);
