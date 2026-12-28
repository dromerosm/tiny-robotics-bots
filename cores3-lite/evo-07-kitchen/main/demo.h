// demo: made-up data for a build with no Worker and no bridge (the emulator,
// CI), in the same formats the real ones send, so the same parsers and
// screens run. The place is not a real one.
#pragma once

#include <stddef.h>
#include <stdint.h>

#define DEMO_PHOTOS 3

// The Worker's answers, as text. `hour` is the local hour now (0 to 23) and
// `date` the day as "2026-12-28": the hours start there.
void demo_weather_text(char *text, size_t size, const char *date, int hour);
void demo_transit_text(char *text, size_t size, int hour, int minute);
// The bridge's JSON; bit i of `on` is outlet i.
void demo_plugs_json(char *json, size_t size, unsigned on, unsigned reads);
// A picture drawn with sums: 320 x 240 pixels in the screen's byte order.
void demo_photo(int index, uint16_t *canvas);
