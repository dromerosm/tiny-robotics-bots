// The Weather card: AEMET's forecast for the town, from the kitchen Worker.
//
//   Now     the sky and the temperature, the weather station's last reading,
//           and a line when a warning is in force
//   Hours   the next hours in columns of six; a tap on the right half moves
//           on six hours, on the left half back
//   Days    the week, with each day's range of temperatures as a bar
//   Alerts  AEMET's warnings for this place
//
// A tap on a name at the top changes the page. A swipe up goes on through
// all of it, as one long page: Now, each six hours, Days, each page of
// Alerts. A swipe down goes back the same way. It stops at both ends.
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "gfx.h"
#include "icons.h"
#include "net.h"
#include "sound.h"
#include "ui.h"

enum { TAB_NOW, TAB_HOURS, TAB_DAYS, TAB_ALERTS, TABS };
#define TAB_W     (GFX_W / TABS)
#define HOUR_COLS 6
#define HOUR_X    44 // the labels are to the left of this
#define HOUR_W    46
#define WARN_ROWS 3

static weather_t wx;
static net_info_t info;
static unsigned seen;
static bool drawn_loading, drawn_failed;
static int tab, hour_page, warn_page;
static int64_t tick_at;

static uint16_t level_color(int level)
{
    return level >= 3 ? C_RED : level == 2 ? C_ORANGE : C_AMBER;
}

static int worst_warning(void)
{
    int worst = 0;
    for (int i = 0; i < wx.n_warns; i++) {
        if (wx.warns[i].level > worst) {
            worst = wx.warns[i].level;
        }
    }
    return worst;
}

// "15" and a degree sign, or "-" when the number is missing.
static void degrees(char *text, size_t size, int value)
{
    if (value == KD_NONE) {
        snprintf(text, size, "-");
    } else {
        snprintf(text, size, "%d" GFX_DEG, value);
    }
}

static void number(char *text, size_t size, int value, const char *unit)
{
    if (value == KD_NONE) {
        snprintf(text, size, "-");
    } else {
        snprintf(text, size, "%d%s", value, unit);
    }
}

static void draw_tabs(void)
{
    static const char *const names[TABS] = {"Now", "Hours", "Days", "Alerts"};
    gfx_rect(0, 0, GFX_W, UI_CARD_TOP, C_BG);
    for (int i = 0; i < TABS; i++) {
        const int cx = i * TAB_W + TAB_W / 2;
        uint16_t color = i == tab ? C_INK : C_INK2;
        char name[24];
        snprintf(name, sizeof(name), "%s", names[i]);
        if (i == TAB_ALERTS && wx.n_warns) { // in the color of the worst one
            color = level_color(worst_warning());
            snprintf(name, sizeof(name), "Alerts %d", wx.n_warns);
        }
        gfx_text_center(cx, 9, 2, color, -1, name);
        if (i == tab) {
            gfx_rrect(cx - 18, 31, 36, 3, 1, C_BLUE);
        }
    }
}

// One number of the Now page: a small label and its value under it.
static void stat(int x, int y, const char *label, const char *value)
{
    gfx_text(x, y, 1, C_INK2, -1, label);
    gfx_text(x, y + 12, 2, C_INK, -1, value);
}

static void draw_now(void)
{
    char text[48];
    // The first hour of the forecast has the sky. The station has the rest;
    // without it, the forecast for this hour stands in.
    const wx_hour_t *h = wx.n_hours ? &wx.hours[0] : NULL;
    const wx_icon_t icon = h ? h->icon : (wx_icon_t){WX_UNKNOWN, false};
    icon_weather(56, 82, 76, icon, C_BG);
    const int temp = wx.has_now && wx.temp10 != KD_NONE
                         ? (wx.temp10 + (wx.temp10 < 0 ? -5 : 5)) / 10
                     : h ? h->temp
                         : KD_NONE;
    degrees(text, sizeof(text), temp);
    gfx_text(108, 46, 6, C_INK, -1, text);
    gfx_text(110, 98, 2, C_INK, -1, wx_sky_name(icon.sky));
    // Today's highest and lowest, on the right.
    if (wx.n_days) {
        degrees(text, sizeof(text), wx.days[0].tmax);
        ui_text_right(GFX_W - 14, 52, 2, C_INK, text);
        gfx_text(GFX_W - 82, 55, 1, C_INK2, -1, "HIGH");
        degrees(text, sizeof(text), wx.days[0].tmin);
        ui_text_right(GFX_W - 14, 74, 2, C_INK, text);
        gfx_text(GFX_W - 82, 77, 1, C_INK2, -1, "LOW");
    }
    if (h && h->feels != KD_NONE) {
        char feels[12];
        degrees(feels, sizeof(feels), h->feels);
        snprintf(text, sizeof(text), "Feels %s", feels);
        ui_text_right(GFX_W - 14, 98, 2, C_INK2, text);
    }

    // A warning in force, or a quiet line that there is none.
    if (wx.n_warns) {
        const wx_warn_t *w = &wx.warns[0];
        const uint16_t c = level_color(worst_warning());
        gfx_rrect(10, 122, GFX_W - 20, 22, 11, c);
        if (wx.n_warns == 1) {
            snprintf(text, sizeof(text), "Warning: %s", w->kind);
        } else {
            snprintf(text, sizeof(text), "%d warnings: %s and more", wx.n_warns, w->kind);
        }
        gfx_text_center(GFX_W / 2, 125, 2, C_BG, -1, text);
    } else if (wx.warns_unknown) {
        gfx_circle(18, 133, 3, C_AMBER);
        gfx_text(28, 129, 1, C_INK2, -1, "Warnings not known right now");
    } else {
        gfx_circle(18, 133, 3, C_GREEN);
        gfx_text(28, 129, 1, C_INK2, -1, "No warnings in force");
    }

    const bool st = wx.has_now;
    const int wind = st  ? wx.wind
                     : h ? h->wind
                         : KD_NONE,
              gust = st  ? wx.gust
                     : h ? h->gust
                         : KD_NONE;
    const char *dir = st ? wx.dir : h ? h->dir : "-";
    if (wind == KD_NONE) {
        snprintf(text, sizeof(text), "-");
    } else {
        snprintf(text, sizeof(text), "%d %s", wind, dir[0] == '-' ? "" : dir);
    }
    stat(14, 150, "WIND KM/H", text);
    number(text, sizeof(text), gust, "");
    stat(110, 150, "GUSTS KM/H", text);
    number(text, sizeof(text), st ? wx.humidity : h ? h->humidity : KD_NONE, " %");
    stat(206, 150, "HUMIDITY", text);
    const int rain = st ? wx.rain10 : h ? h->rain10 : KD_NONE;
    if (rain == KD_NONE) {
        snprintf(text, sizeof(text), "-");
    } else {
        snprintf(text, sizeof(text), "%d.%d mm", rain / 10, rain % 10);
    }
    stat(14, 181, "RAIN", text);
    number(text, sizeof(text), st ? wx.pressure : KD_NONE, " hPa");
    stat(110, 181, "PRESSURE", text);
    snprintf(text, sizeof(text), "%s %s", wx.sunrise[0] ? wx.sunrise : "-", wx.sunset);
    stat(206, 181, "SUN", text);

    // Where the numbers come from. AEMET asks to be named.
    if (st) {
        snprintf(text, sizeof(text), "%.30s %s", wx.station, wx.now_time);
    } else {
        snprintf(text, sizeof(text), "%.30s", wx.place);
    }
    ui_text_fit(14, 214, 1, C_INK2, text, 220);
    ui_text_right(GFX_W - 14, 214, 1, wx.stale || info.failed ? C_AMBER : C_INK2,
                  wx.stale || info.failed ? "old data  AEMET" : "AEMET");
}

static int hour_pages(void)
{
    return wx.n_hours ? (wx.n_hours + HOUR_COLS - 1) / HOUR_COLS : 1;
}

static void draw_hours(void)
{
    char text[24];
    static const struct {
        int y;
        const char *label;
    } rows[] = {{106, GFX_DEG "C"}, {126, "feels"}, {144, "rain %"},
                {160, "mm"},        {176, "km/h"},  {192, "gusts"}};
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        gfx_text(6, rows[i].y, 1, C_INK2, -1, rows[i].label);
    }
    const int first = hour_page * HOUR_COLS;
    for (int i = 0; i < HOUR_COLS && first + i < wx.n_hours; i++) {
        const wx_hour_t *h = &wx.hours[first + i];
        const int cx = HOUR_X + i * HOUR_W + HOUR_W / 2;
        snprintf(text, sizeof(text), "%02d", h->hour);
        gfx_text_center(cx, 44, 2, h->hour == 0 ? C_BLUE : C_INK2, -1, text); // midnight: a new day
        icon_weather(cx, 80, 36, h->icon, C_BG);
        degrees(text, sizeof(text), h->temp);
        gfx_text_center(cx, 103, 2, C_INK, -1, text);
        degrees(text, sizeof(text), h->feels);
        gfx_text_center(cx, 126, 1, C_INK2, -1, text);
        number(text, sizeof(text), h->prob, "");
        gfx_text_center(cx, 144, 1, h->prob >= 30 ? C_BLUE : C_INK2, -1, text);
        if (h->rain10 == KD_NONE || h->rain10 == 0) {
            snprintf(text, sizeof(text), "%s", h->rain10 == 0 ? "0" : "-");
        } else {
            snprintf(text, sizeof(text), "%d.%d", h->rain10 / 10, h->rain10 % 10);
        }
        gfx_text_center(cx, 160, 1, h->rain10 > 0 ? C_BLUE : C_INK2, -1, text);
        if (h->wind == KD_NONE) {
            snprintf(text, sizeof(text), "-");
        } else {
            snprintf(text, sizeof(text), "%d %s", h->wind, h->dir[0] == '-' ? "" : h->dir);
        }
        gfx_text_center(cx, 176, 1, C_INK, -1, text);
        number(text, sizeof(text), h->gust, "");
        gfx_text_center(cx, 192, 1, h->gust >= 70 ? C_AMBER : C_INK2, -1, text);
    }
    // The day of the first column, and where this page is among the pages.
    if (first < wx.n_hours) {
        ui_day_name(wx.hours[first].date, NULL, text, sizeof(text));
        gfx_text(14, 212, 1, C_INK, -1, text);
    }
    const int pages = hour_pages(), x0 = GFX_W - 14 - (pages - 1) * 9;
    for (int i = 0; i < pages; i++) {
        gfx_circle(x0 + i * 9, 216, 2, i == hour_page ? C_BLUE : C_BAND);
    }
}

static void draw_days(void)
{
    char text[24];
    int low = 99, high = -99; // the week's range, for the bars
    for (int i = 0; i < wx.n_days; i++) {
        const wx_day_t *d = &wx.days[i];
        if (d->tmin != KD_NONE && d->tmin < low) {
            low = d->tmin;
        }
        if (d->tmax != KD_NONE && d->tmax > high) {
            high = d->tmax;
        }
    }
    const int span = high > low ? high - low : 1;
    ui_text_right(262, 41, 1, C_INK2, "RAIN");
    ui_text_right(GFX_W - 10, 41, 1, C_INK2, "GUSTS");
    for (int i = 0; i < wx.n_days; i++) {
        const wx_day_t *d = &wx.days[i];
        const int y = 54 + i * 24;
        ui_day_name(d->date, wx.n_days ? wx.days[0].date : NULL, text, sizeof(text));
        gfx_text(12, y + 4, 2, i ? C_INK2 : C_INK, -1, text);
        icon_weather(92, y + 12, 24, d->icon, C_BG);
        degrees(text, sizeof(text), d->tmin);
        ui_text_right(136, y + 4, 2, C_INK2, text);
        // The day's range inside the week's: cold days blue, warm ones amber.
        const int bx = 142, bw = 50;
        gfx_rrect(bx, y + 9, bw, 6, 3, C_BAND);
        if (d->tmin != KD_NONE && d->tmax != KD_NONE) {
            const int a = bx + (d->tmin - low) * bw / span, b = bx + (d->tmax - low) * bw / span;
            const uint16_t c = d->tmax >= 32   ? C_RED
                               : d->tmax >= 22 ? C_AMBER
                               : d->tmax >= 12 ? C_GREEN
                                               : C_BLUE;
            gfx_rrect(a, y + 9, b - a < 6 ? 6 : b - a, 6, 3, c);
        }
        degrees(text, sizeof(text), d->tmax);
        gfx_text(196, y + 4, 2, C_INK, -1, text);
        number(text, sizeof(text), d->prob, "%");
        ui_text_right(262, y + 8, 1, d->prob >= 30 ? C_BLUE : C_INK2, text);
        number(text, sizeof(text), d->gust != KD_NONE ? d->gust : d->wind, "");
        ui_text_right(GFX_W - 10, y + 8, 1, d->gust >= 70 ? C_AMBER : C_INK2, text);
    }
}

// The next line of `text` that fits in max_w pixels at scale 1, cut at a
// space. Returns where the rest starts.
static const char *wrap(const char *text, int max_w, char *line, size_t size)
{
    size_t n = 0, last_space = 0;
    while (text[n] && n + 1 < size) {
        line[n] = text[n];
        line[n + 1] = 0;
        if (gfx_text_width(1, line) > max_w) {
            break;
        }
        if (text[n] == ' ') {
            last_space = n;
        }
        n++;
    }
    if (text[n] && last_space) { // cut at the last space that fitted
        n = last_space;
    }
    line[n] = 0;
    while (text[n] == ' ') {
        n++;
    }
    return text + n;
}

// "Tue 29 06:00" from "2026-12-29T06:00".
static void when(const char *stamp, char *out, size_t size)
{
    char date[11], day[12];
    snprintf(date, sizeof(date), "%.10s", stamp);
    ui_day_name(date, NULL, day, sizeof(day));
    snprintf(out, size, "%s %.5s", day, strlen(stamp) >= 16 ? stamp + 11 : "");
}

static void draw_alerts(void)
{
    static const char *const levels[] = {"", "Yellow", "Orange", "Red"};
    if (!wx.n_warns && wx.warns_unknown) {
        gfx_circle(GFX_W / 2, 104, 22, C_AMBER);
        gfx_text_center(GFX_W / 2, 88, 4, C_BG, -1, "?");
        gfx_text_center(GFX_W / 2, 142, 2, C_INK, -1, "Warnings not known");
        gfx_text_center(GFX_W / 2, 166, 1, C_INK2, -1, "AEMET did not answer");
        return;
    }
    if (!wx.n_warns) {
        gfx_circle(GFX_W / 2, 104, 22, C_GREEN);
        gfx_line(GFX_W / 2 - 10, 104, GFX_W / 2 - 3, 112, 4, C_BG);
        gfx_line(GFX_W / 2 - 3, 112, GFX_W / 2 + 11, 96, 4, C_BG);
        gfx_text_center(GFX_W / 2, 142, 2, C_INK, -1, "No weather warnings");
        gfx_text_center(GFX_W / 2, 166, 1, C_INK2, -1, "AEMET");
        return;
    }
    char text[96], from[20], to[20];
    const int first = warn_page * WARN_ROWS;
    for (int i = 0; i < WARN_ROWS && first + i < wx.n_warns; i++) {
        const wx_warn_t *w = &wx.warns[first + i];
        const int y = 42 + i * 61;
        gfx_rrect(8, y, GFX_W - 16, 57, 10, C_BAND);
        gfx_rrect(8, y, 6, 57, 3, level_color(w->level));
        snprintf(text, sizeof(text), "%s: %s", levels[w->level & 3], w->kind);
        gfx_text(24, y + 5, 2, level_color(w->level), -1, text);
        when(w->onset, from, sizeof(from));
        when(w->expires, to, sizeof(to));
        // The same day at both ends: its name once.
        const char *end =
            !strncmp(w->onset, w->expires, 10) && strlen(to) > 5 ? to + strlen(to) - 5 : to;
        snprintf(text, sizeof(text), "%s - %s", from, end);
        ui_text_right(GFX_W - 18, y + 9, 1, C_INK2, text);
        const char *rest = wrap(w->text, GFX_W - 48, text, sizeof(text));
        gfx_text(24, y + 27, 1, C_INK, -1, text);
        if (*rest) {
            ui_text_fit(24, y + 41, 1, C_INK, rest, GFX_W - 48);
        }
    }
    if (wx.n_warns > WARN_ROWS) {
        snprintf(text, sizeof(text), "%d / %d", warn_page + 1,
                 (wx.n_warns + WARN_ROWS - 1) / WARN_ROWS);
        ui_text_right(GFX_W - 10, UI_CARD_BOTTOM - 1, 1, C_INK2, text);
    }
}

static void draw(void)
{
    if (hour_page >= hour_pages()) {
        hour_page = 0;
    }
    if (warn_page * WARN_ROWS >= wx.n_warns) {
        warn_page = 0;
    }
    gfx_fill(C_BG);
    draw_tabs();
    if (!seen) {
        if (!info.set_up) {
            ui_message("No weather in this build", "It needs the kitchen Worker");
        } else if (info.failed) {
            ui_message("No weather yet", info.error);
        } else {
            ui_message("Asking AEMET...", "");
        }
    } else if (tab == TAB_NOW) {
        draw_now();
    } else if (tab == TAB_HOURS) {
        draw_hours();
    } else if (tab == TAB_DAYS) {
        draw_days();
    } else {
        draw_alerts();
    }
    ui_dots(CARD_WEATHER);
    gfx_flush_all();
}

static void load(void)
{
    net_info(NET_WEATHER, &info);
    if (info.version != seen) {
        net_weather(&wx);
        seen = info.version;
    }
    drawn_loading = info.loading;
    drawn_failed = info.failed;
}

static void enter(void)
{
    net_watch(NET_WEATHER, true);
    load();
    draw();
}

static void leave(void)
{
    net_watch(NET_WEATHER, false);
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (now - tick_at < 500000) {
        return;
    }
    tick_at = now;
    net_info_t i;
    net_info(NET_WEATHER, &i);
    if (i.version != seen || i.failed != drawn_failed || (!seen && i.loading != drawn_loading)) {
        load();
        draw();
    }
}

// One step down the long page, or up. False at its ends.
static bool scroll(bool on)
{
    const int hours = hour_pages(), warns = (wx.n_warns + WARN_ROWS - 1) / WARN_ROWS;
    if (on) {
        if (tab == TAB_HOURS && hour_page + 1 < hours) {
            hour_page++;
        } else if (tab == TAB_ALERTS && warn_page + 1 < warns) {
            warn_page++;
        } else if (tab + 1 < TABS) {
            tab++;
            hour_page = warn_page = 0;
        } else {
            return false;
        }
    } else if (tab == TAB_HOURS && hour_page > 0) {
        hour_page--;
    } else if (tab == TAB_ALERTS && warn_page > 0) {
        warn_page--;
    } else if (tab > 0) {
        tab--;
        hour_page = tab == TAB_HOURS ? hours - 1 : 0; // its last six hours
    } else {
        return false;
    }
    return true;
}

static void touch(ui_event_t e, int x, int y)
{
    if (e == UI_SWIPE_UP || e == UI_SWIPE_DOWN) {
        if (scroll(e == UI_SWIPE_UP)) {
            sound_click();
            draw();
        }
        return;
    }
    if (e != UI_TAP) {
        return;
    }
    if (y < UI_CARD_TOP + 6) {
        tab = x / TAB_W;
    } else if (tab == TAB_NOW && y >= 116 && y < 150 && wx.n_warns) {
        tab = TAB_ALERTS; // the warning line: read it in full
    } else if (tab == TAB_HOURS) {
        const int pages = hour_pages();
        hour_page = (hour_page + (x < GFX_W / 2 ? pages - 1 : 1)) % pages;
    } else if (tab == TAB_ALERTS && wx.n_warns > WARN_ROWS) {
        warn_page++;
    } else {
        return;
    }
    sound_click();
    draw();
}

const app_t app_weather = {.name = "weather",
                           .full = true,
                           .card = true,
                           .enter = enter,
                           .tick = tick,
                           .touch = touch,
                           .leave = leave};
