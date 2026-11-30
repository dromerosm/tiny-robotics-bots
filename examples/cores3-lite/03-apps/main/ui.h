// ui: the menu, the touch events and the screen the apps share.
#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef enum { UI_TAP, UI_SWIPE_LEFT, UI_SWIPE_RIGHT } ui_event_t;

typedef struct {
    const char *name;
    void (*enter)(void);                       // draw the first screen
    void (*tick)(void);                        // every 20 ms while open
    void (*touch)(ui_event_t e, int x, int y); // taps and swipes (not the back arrow)
    void (*leave)(void);                       // stop what it started
} app_t;

extern const app_t app_status, app_wifi, app_photo, app_talk;

// Start the screen and the ui task.
esp_err_t ui_start(void);

// The header band of an app: the back arrow on the left and the title. The
// arrow (x < 64, y < 56) goes back to the menu; apps never see that tap.
#define UI_HEADER_H 56
void ui_header(const char *title);

// A blue button with a label; true if (x, y) is inside it.
void ui_button(int x, int y, int w, int h, const char *label, bool pressed);
bool ui_hit(int x, int y, int bx, int by, int bw, int bh);

// Back to the menu (also what the back arrow does).
void ui_home(void);

// The screen turns off after UI_SCREEN_OFF_S seconds with no touch, and a
// touch turns it on (that touch does nothing else). An app that is watched
// without touching (the slideshow, the photo booth) keeps it on meanwhile.
#define UI_SCREEN_OFF_S 60
void ui_keep_awake(bool on);
