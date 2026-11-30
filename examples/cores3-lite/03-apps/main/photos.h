// photos: the Photocall photos (flash partition) and the last booth picture.
#pragma once

#include <stdint.h>
#include "esp_err.h"

#define PHOTOS_MAX  5
#define PHOTO_W     320
#define PHOTO_H     240
#define PHOTO_BYTES (PHOTO_W * PHOTO_H * 2)

esp_err_t photos_start(void);

// Photo n (0 to 4) in flash, in the screen's byte order, or NULL if empty.
const uint16_t *photos_get(int n);
int photos_count(void);
// The next photo after from, going dir (+1 or -1), or -1 if there is none.
int photos_next(int from, int dir);

// The booth picture: draw it into this buffer (320 x 240), then call done
// so GET /photo.jpg serves it.
uint16_t *photos_shot_buffer(void);
void photos_shot_done(void);
