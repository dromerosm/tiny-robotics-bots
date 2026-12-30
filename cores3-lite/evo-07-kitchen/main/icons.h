// icons: the weather and the cards as small pictures, drawn with gfx's
// circles, lines and boxes, so they are sharp at any size and need no image
// files.
#pragma once

#include <stdint.h>
#include "kdata.h"

// The sky, in a box of `size` pixels centered on (cx, cy), on a background of
// color bg. Sizes from 20 to 80 look right.
void icon_weather(int cx, int cy, int size, wx_icon_t icon, uint16_t bg);

// The cards as pictures, for the shortcuts of the rest screen: the sky (a sun
// behind a cloud), a bus seen from the front, a plug and a photo. Each in a box of `size` pixels
// centered on (cx, cy), in color c on a background of color bg. Sizes from 20 to 40.
void icon_sky(int cx, int cy, int size, uint16_t c, uint16_t bg);
void icon_bus(int cx, int cy, int size, uint16_t c, uint16_t bg);
void icon_plug(int cx, int cy, int size, uint16_t c, uint16_t bg);
void icon_photo(int cx, int cy, int size, uint16_t c, uint16_t bg);

// How full the battery is: a cell `size` pixels wide centered on (cx, cy),
// drawn in color c, with its charge in color fill. Sizes from 18 to 40.
void icon_battery(int cx, int cy, int size, int percent, uint16_t c, uint16_t fill, uint16_t bg);
