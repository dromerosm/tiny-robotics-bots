// ui: the touch events, the screen the apps share, and when the board sleeps.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum { UI_TAP, UI_SWIPE_LEFT, UI_SWIPE_RIGHT } ui_event_t;

typedef struct {
    const char *name;
    bool full;                                 // no header band: it gets every touch
    void (*enter)(void);                       // draw the first screen
    void (*tick)(void);                        // every 20 ms while open
    void (*touch)(ui_event_t e, int x, int y); // taps and swipes (not the back arrow)
    void (*leave)(void);                       // stop what it started
} app_t;

// app_rest is the home screen: the clock, the running timers and the quick
// timers. app_alarm opens by itself when a timer ends.
extern const app_t app_rest, app_timers, app_alarm, app_status;

// Which page the Timers app opens on: 0 to start one, 1 the running ones.
void app_timers_page(int page);

// Start the screen and the ui task.
esp_err_t ui_start(void);

// The header band of an app: the back arrow on the left and the title. The
// arrow (x < 64, y < 56) goes back to the rest screen; apps never see that
// tap. An app with `full` set has no header.
#define UI_HEADER_H 56
void ui_header(const char *title);

// A blue button with a label; true if (x, y) is inside it.
void ui_button(int x, int y, int w, int h, const char *label, bool pressed);
bool ui_hit(int x, int y, int bx, int by, int bw, int bh);

// A box with round corners in color c, for a button that is not the main
// one on its screen: the app draws what goes inside.
void ui_pill(int x, int y, int w, int h, uint16_t c);

// A time such as "18:42" or "125:07", centered on cx: in the clock's font
// (digits 70 px high, in a box of 96 rows from y) with `big`, or in the next
// one down (38 px, 48 rows).
void ui_time(int cx, int y, bool big, uint16_t fg, const char *text);

// A running timer as a row: the time left on the left, in amber, and what it
// was set to on the right.
void ui_timer_row(int x, int y, int w, int h, int left_s, int minutes);

// Open an app, or go back to the rest screen, on the next pass of the ui
// task. Safe to call from an app's own touch or tick.
void ui_open(const app_t *app);
void ui_home(void);

// The clock the timers use: milliseconds since boot. It only goes forward.
int64_t ui_now_ms(void);

// The board sleeps (screen off, the chip in light sleep) after
// UI_SLEEP_AFTER_S seconds with no touch, unless a timer runs. A touch, a
// hand near the screen, the room's light turned on, a move or a timer that
// ends wakes it. An app that is watched without touching can keep it awake.
#define UI_SLEEP_AFTER_S 300
void ui_keep_awake(bool on);
