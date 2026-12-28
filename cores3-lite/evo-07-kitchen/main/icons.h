// icons: the weather as small pictures, drawn with gfx's circles, lines and
// boxes, so they are sharp at any size and need no image files.
#pragma once

#include <stdint.h>
#include "kdata.h"

// The sky, in a box of `size` pixels centered on (cx, cy), on a background of
// color bg. Sizes from 20 to 80 look right.
void icon_weather(int cx, int cy, int size, wx_icon_t icon, uint16_t bg);
