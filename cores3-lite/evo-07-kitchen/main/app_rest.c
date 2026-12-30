// The rest screen: what the board shows when nobody is using an app.
//
// With no timer it is a clock, big enough to read from across the kitchen.
// With timers it shows their countdowns, and the clock moves to the top line.
// The row at the bottom starts a timer with one tap: three quick ones, and a
// plus for the Timers app with the rest. The gear opens Status. Next to the
// gear: the temperature outside and its sky, with a dot in the color of a
// weather warning when one is in force. A tap on them opens the Weather card.
// Under the clock, three small pictures open the other cards with one tap:
// the bus and the tram, the home with its plugs, and the photos. They give
// their place to the countdowns while a timer runs.
//
// It is the first of the cards: a swipe to the side goes to the weather, the
// bus and the tram, the home and the photos (ui.c).
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_timer.h"
#include "gfx.h"
#include "icons.h"
#include "net.h"
#include "sound.h"
#include "status.h"
#include "timers.h"
#include "ui.h"

#define TOP_H       36 // the date line
#define MAIN_Y      36 // the clock or the countdowns
#define MAIN_H      140
#define BTN_Y       179 // the quick timers
#define BTN_H       44
#define BTN_W       70
#define BTN_GAP     8
#define GEAR_X      296
#define BATTERY_W   22 // the battery of the top line
#define BATTERY_LOW 15 // percent: under this it is red
#define GEAR_Y      19
#define CLOCK_Y     50  // the top of the clock's text box
#define SHORT_Y     154 // the middle of the shortcuts under the clock
#define SHORT_H     40  // how high a finger may be off and still hit one
#define SHORTS      4

// The shortcuts, in the order of their cards.
static const struct {
    const app_t *app;
    void (*icon)(int cx, int cy, int size, uint16_t c, uint16_t bg);
} shorts[SHORTS] = {{&app_weather, icon_sky},
                    {&app_transit, icon_bus},
                    {&app_home, icon_plug},
                    {&app_photos, icon_photo}};

static const int quick[] = {3, 10, 18}; // minutes
#define QUICK ((int)(sizeof(quick) / sizeof(quick[0])))

static status_t st;
static int64_t st_at, tick_at;
static char top_key[64], main_key[64]; // what is on the screen now
static int wx_x;                       // where the weather starts on the top line, 0 with none

static int btn_x(int i)
{
    return BTN_GAP + i * (BTN_W + BTN_GAP);
}

static int short_x(int i)
{
    return btn_x(i) + BTN_W / 2; // each one over a button of the bottom row
}

// The middle of shortcut i: three across the screen.
static void draw_gear(void)
{
    gfx_ring(GEAR_X, GEAR_Y, 7, 3, C_INK2);
    for (int i = 0; i < 8; i++) {
        const float a = (float)i * (float)M_PI / 4.0f;
        gfx_line(GEAR_X + (int)lroundf(8 * cosf(a)), GEAR_Y + (int)lroundf(8 * sinf(a)),
                 GEAR_X + (int)lroundf(10 * cosf(a)), GEAR_Y + (int)lroundf(10 * sinf(a)), 3,
                 C_INK2);
    }
}

static void draw_buttons(void)
{
    gfx_rect(0, MAIN_Y + MAIN_H, GFX_W, GFX_H - MAIN_Y - MAIN_H, C_BG);
    for (int i = 0; i < QUICK; i++) {
        char n[8];
        snprintf(n, sizeof(n), "%d", quick[i]);
        ui_pill(btn_x(i), BTN_Y, BTN_W, BTN_H, C_BAND);
        gfx_text_center(btn_x(i) + BTN_W / 2, BTN_Y + 1, 4, C_INK, -1, n);
        gfx_text_center(btn_x(i) + BTN_W / 2, BTN_Y + 31, 1, C_INK2, -1, "min");
    }
    // The plus: the Timers app, with more times and the running timers.
    const int x = btn_x(QUICK), cx = x + BTN_W / 2, cy = BTN_Y + BTN_H / 2;
    ui_pill(x, BTN_Y, BTN_W, BTN_H, C_BAND);
    gfx_line(cx - 10, cy, cx + 10, cy, 4, C_BLUE);
    gfx_line(cx, cy - 10, cx, cy + 10, 4, C_BLUE);
    ui_dots(CARD_REST);
}

// "2:59" under 100 minutes, "125:07" above.
static void left_text(char *text, size_t size, int left_s)
{
    snprintf(text, size, "%d:%02d", left_s / 60, left_s % 60);
}

static void draw_top(const struct tm *lt, int running)
{
    static const char *const days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    gfx_rect(0, 0, GFX_W, TOP_H, C_BG);
    // On the right, next to the gear: the weather outside, or "no Wi-Fi" in
    // its place. `right` is where the next thing to its left may end.
    int right = GEAR_X - 22;
    int temp, warn;
    wx_icon_t icon;
    wx_x = 0;
    if (!st.online) {
        right -= gfx_text_width(2, "no Wi-Fi") + 2;
        gfx_text(right, 11, 2, C_RED, -1, "no Wi-Fi");
    } else if (net_weather_now(&temp, &icon, &warn)) {
        char text[12];
        snprintf(text, sizeof(text), "%d" GFX_DEG, temp);
        const int tx = right - gfx_text_width(2, text);
        gfx_text(tx, 11, 2, C_INK, -1, text);
        icon_weather(tx - 16, 19, 24, icon, C_BG);
        if (warn) {
            gfx_circle(tx - 36, 19, 4, warn >= 3 ? C_RED : warn == 2 ? C_ORANGE : C_AMBER);
        }
        right = warn ? tx - 40 : tx - 28;
        wx_x = tx - 44; // the dot, the sky and the number, with room for a finger
    }
    // On the left: the time, when the timers took the big clock's place, and
    // the date.
    int x = 14;
    char date[24] = "";
    if (st.clock_set) {
        if (running) {
            x = gfx_text(x, 11, 2, C_INK, -1, st.time) + 12;
        }
        snprintf(date, sizeof(date), "%s %d %s", days[lt->tm_wday % 7], lt->tm_mday,
                 months[lt->tm_mon % 12]);
    }
    // On the battery: how much is left, before the weather. The number goes
    // with it when there is room, and the date gives up its weekday before
    // the battery gives up its place.
    if (st.battery && !st.usb) {
        const uint16_t c = st.percent < BATTERY_LOW ? C_RED : C_INK2;
        right -= 10 + BATTERY_W;
        icon_battery(right + BATTERY_W / 2, 19, BATTERY_W, st.percent, c,
                     st.percent < BATTERY_LOW ? C_RED : C_INK, C_BG);
        char text[8];
        snprintf(text, sizeof(text), "%d%%", st.percent);
        const int w = gfx_text_width(2, text);
        if (right - 5 - w >= x + gfx_text_width(2, date) + 8) {
            right -= 5 + w;
            gfx_text(right, 11, 2, c, -1, text);
        }
        if (date[0] && x + gfx_text_width(2, date) + 8 > right) {
            snprintf(date, sizeof(date), "%d %s", lt->tm_mday, months[lt->tm_mon % 12]);
        }
    }
    gfx_text(x, 11, 2, C_INK2, -1, date);
    draw_gear();
}

static void draw_main(int n, const int slots[TIMERS_MAX], int64_t now_ms)
{
    gfx_rect(0, MAIN_Y, GFX_W, MAIN_H, C_BG);
    char text[28];
    if (n == 0) {
        if (st.clock_set) {
            ui_time(GFX_W / 2, CLOCK_Y, true, C_INK, st.time);
        } else {
            gfx_text_center(GFX_W / 2, MAIN_Y + 52, 2, C_INK2, -1, "Waiting for the time");
        }
        for (int i = 0; i < SHORTS; i++) {
            shorts[i].icon(short_x(i), SHORT_Y, 28, C_INK2, C_BG);
        }
        return;
    }
    if (n == 1) {
        const cook_timer_t *t = timers_get(slots[0]);
        const int left = timers_left_s(slots[0], now_ms);
        left_text(text, sizeof(text), left);
        const bool big = left < 100 * 60; // "100:00" does not fit in the big font
        ui_time(GFX_W / 2, MAIN_Y + (big ? 2 : 26), big, C_AMBER, text);
        snprintf(text, sizeof(text), "%d min", t->minutes);
        gfx_text_center(GFX_W / 2, MAIN_Y + 92, 2, C_INK2, -1, text);
        // How much is left, as a bar that empties.
        const int w = 272 * left / (t->minutes * 60);
        gfx_rrect(24, MAIN_Y + 120, 272, 6, 3, C_BAND);
        if (w >= 6) {
            gfx_rrect(24, MAIN_Y + 120, w, 6, 3, C_AMBER);
        }
        return;
    }
    // Two or three: one row each, the one that ends first at the top.
    const int h = n == 2 ? 62 : 42, gap = n == 2 ? 8 : 5;
    for (int i = 0; i < n; i++) {
        ui_timer_row(12, MAIN_Y + (n == 2 ? 6 : 2) + i * (h + gap), 296, h,
                     timers_left_s(slots[i], now_ms), timers_get(slots[i])->minutes);
    }
}

// Draw what changed since the last pass, and send only that to the screen.
static void refresh(bool all)
{
    const int64_t now = esp_timer_get_time();
    if (all || now - st_at > 5000000) { // Wi-Fi and battery: every 5 s
        st_at = now;
        status_get(&st, false);
    }
    const time_t tt = time(NULL); // the time: every pass
    struct tm lt;
    localtime_r(&tt, &lt);
    strftime(st.time, sizeof(st.time), "%H:%M", &lt);
    st.clock_set = tt > 1700000000;
    int slots[TIMERS_MAX];
    const int n = timers_running(slots);
    const int64_t now_ms = ui_now_ms();

    char key[64];
    int temp = 0, warn = 0;
    wx_icon_t icon = {WX_UNKNOWN, false};
    const bool weather = net_weather_now(&temp, &icon, &warn);
    snprintf(key, sizeof(key), "%s %d %d %d %d %d %d %d %d %d %d %d", st.time, st.clock_set,
             lt.tm_yday, n > 0, st.online, st.battery && !st.usb, st.percent, weather, temp,
             icon.sky, icon.night, warn);
    const bool top = all || strcmp(key, top_key) != 0;
    if (top) {
        strlcpy(top_key, key, sizeof(top_key));
        draw_top(&lt, n);
    }
    int at = snprintf(key, sizeof(key), "%s %d", n ? "" : st.time, st.clock_set);
    for (int i = 0; i < n && at < (int)sizeof(key); i++) {
        at += snprintf(key + at, sizeof(key) - at, " %d:%d", slots[i],
                       timers_left_s(slots[i], now_ms));
    }
    const bool body = all || strcmp(key, main_key) != 0;
    if (body) {
        strlcpy(main_key, key, sizeof(main_key));
        draw_main(n, slots, now_ms);
    }
    if (all) {
        gfx_flush_all();
    } else if (top && body) {
        gfx_flush(0, MAIN_Y + MAIN_H);
    } else if (top) {
        gfx_flush(0, TOP_H);
    } else if (body) {
        gfx_flush(MAIN_Y, MAIN_H);
    }
}

static void enter(void)
{
    gfx_fill(C_BG);
    draw_buttons();
    refresh(true);
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (now - tick_at > 200000) { // five looks a second are plenty for a clock
        tick_at = now;
        refresh(false);
    }
}

static void touch(ui_event_t e, int x, int y)
{
    if (e != UI_TAP) {
        return;
    }
    if (x >= GEAR_X - 32 && y < TOP_H + 8) {
        sound_click();
        ui_open(&app_status);
        return;
    }
    if (wx_x && x >= wx_x && y < TOP_H + 8) {
        sound_click();
        ui_open(&app_weather);
        return;
    }
    int slots[TIMERS_MAX];
    if (y >= MAIN_Y + MAIN_H) {
        for (int i = 0; i <= QUICK; i++) {
            if (!ui_hit(x, y, btn_x(i), BTN_Y - 4, BTN_W, BTN_H + 8)) {
                continue;
            }
            if (i == QUICK) { // the plus
                sound_click();
                app_timers_page(0);
                ui_open(&app_timers);
            } else if (timers_start(quick[i], ui_now_ms()) >= 0) {
                sound_click();
                refresh(false);
            } else { // three already run: show them
                sound_beep(400, 200);
                app_timers_page(1);
                ui_open(&app_timers);
            }
            return;
        }
    } else if (y >= MAIN_Y && timers_running(slots) > 0) {
        sound_click();
        app_timers_page(1); // where a timer can be stopped
        ui_open(&app_timers);
    } else if (y >= SHORT_Y - SHORT_H / 2) { // the shortcuts: the nearest one
        int i = 0;
        while (i < SHORTS - 1 && x >= (short_x(i) + short_x(i + 1)) / 2) {
            i++;
        }
        sound_click();
        ui_open(shorts[i].app);
    }
}

const app_t app_rest = {
    .name = "rest", .full = true, .card = true, .enter = enter, .tick = tick, .touch = touch};
