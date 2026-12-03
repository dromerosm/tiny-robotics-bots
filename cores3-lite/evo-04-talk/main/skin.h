// skin: the avatar's pictures. The built-in one is our knight
// (skin_helmet.bin, made by skin/knight.py and skin/make_skin.py). A private
// skin sent over Wi-Fi (skin/skin.sh) goes in its own flash partition, never
// in git, and is used instead while it is there.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// The eye frames, in the order make_skin.py writes them.
typedef enum {
    EYES_OPEN,
    EYES_HALF,
    EYES_CLOSED,
    EYES_LEFT,
    EYES_RIGHT,
    EYES_UP,
    EYES_DIM,
    EYES_SQUINT,
    EYES_N
} eyes_t;

typedef struct {
    int x, y, w, h;
} skin_rect_t;

esp_err_t skin_start(void);

// Changes each time the skin in use changes: the avatar draws all of it again.
int skin_generation(void);

// Draw into the canvas (gfx); the caller sends it to the screen.
void skin_draw_base(void);              // the whole screen
void skin_draw_base_rows(int y, int h); // rows y to y + h - 1 of it
void skin_draw_eyes(eyes_t e);          // only the eyes' rect
void skin_draw_mouth(int n);            // 0 shut .. skin_mouths() - 1 wide open
void skin_draw_icon(int cx, int cy);    // the menu icon, centered on cx, cy
int skin_mouths(void);
int skin_icon_h(void); // the menu icon's height
skin_rect_t skin_eyes_rect(void);
skin_rect_t skin_mouth_rect(void);
