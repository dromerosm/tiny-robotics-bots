// ui: the touch events, the screen the apps share, and when the board sleeps.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// A swipe to the side goes from one function to the next. A swipe up or
// down moves inside the function that is open: up for what comes after (the
// next page, the next photo), down for what was before.
typedef enum { UI_TAP, UI_SWIPE_LEFT, UI_SWIPE_RIGHT, UI_SWIPE_UP, UI_SWIPE_DOWN } ui_event_t;

typedef struct {
    const char *name;
    bool full;                                 // no header band: it gets every touch
    bool card;                                 // one of the cards: a swipe to the side goes
                                               // to the next one, and never to touch()
    void (*enter)(void);                       // draw the first screen
    void (*tick)(void);                        // every 20 ms while open
    void (*touch)(ui_event_t e, int x, int y); // taps and swipes (not the back arrow)
    void (*drag)(int dx, int dy);              // at every pass with the finger down: how far
                                               // it is from where it went down. touch() or
                                               // leave() comes when it goes up
    void (*leave)(void);                       // stop what it started
} app_t;

// app_rest is the home screen: the clock, the running timers and the quick
// timers. app_alarm opens by itself when a timer ends.
extern const app_t app_rest, app_timers, app_alarm, app_status;
// app_record teaches the door model: a guided recording (app_record.c).
// app_record_now() opens it and starts at once, from any task.
extern const app_t app_record;
void app_record_now(void);

// The cards: the rest screen and four more next to it. A swipe to the left
// or the right goes from one to the next, around and around. So does a tap
// on the dots at the bottom (left half back, right half on). The cards never
// see those touches. A swipe up or down is theirs: the pages of a card.
extern const app_t app_weather, app_transit, app_home, app_photos;
enum { CARD_REST, CARD_WEATHER, CARD_TRANSIT, CARD_HOME, CARD_PHOTOS, CARD_COUNT };
#define UI_CARD_TOP    38  // under a card's title line
#define UI_CARD_BOTTOM 224 // a card draws above this; the dots are below
// The dots, with the one of card `index` lit.
void ui_dots(int index);
// A card's title line: its name on the left, a short note on the right.
void ui_card_title(const char *title, const char *note, uint16_t note_color);
// One or two lines in the middle of a card: "Asking...", "No photos yet".
void ui_message(const char *line1, const char *line2);

// Which page the Timers app opens on: 0 to start one, 1 the running ones.
void app_timers_page(int page);

// Start the screen and the ui task.
esp_err_t ui_start(void);

// The header band of an app: the back arrow on the left and the title. The
// arrow (x < 64, y < 56) goes back to the rest screen; apps never see that
// tap. An app with `full` set has no header.
#define UI_HEADER_H 56
void ui_header(const char *title);
// The pages of an app, as dots at the right of its header, one over the
// other: the pages change with a swipe up or down, or with a tap on the dots.
void ui_page_dots(int page, int pages);
bool ui_page_dots_hit(int x, int y);

// A blue button with a label; true if (x, y) is inside it.
void ui_button(int x, int y, int w, int h, const char *label, bool pressed);
bool ui_hit(int x, int y, int bx, int by, int bw, int bh);

// A box with round corners in color c, for a button that is not the main
// one on its screen: the app draws what goes inside.
void ui_pill(int x, int y, int w, int h, uint16_t c);

// Text that ends at xr, and text cut with ".." to fit in max_w pixels.
void ui_text_right(int xr, int y, int scale, uint16_t fg, const char *text);
void ui_text_fit(int x, int y, int scale, uint16_t fg, const char *text, int max_w);
// "2026-12-28" as "Mon 28", or with `today` set and that date, "Today".
void ui_day_name(const char *date, const char *today, char *out, size_t size);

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
