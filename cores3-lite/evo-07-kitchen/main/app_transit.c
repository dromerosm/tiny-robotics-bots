// The Bus and tram card: when the next ones leave from the stops near home,
// from the kitchen Worker, asked again every 30 seconds while the card is
// open. One stop on each page, with its next four arrivals; the bus stops
// first, then the tram stops. A swipe up shows the next stop and a swipe down
// the one before. A tap goes on too, and around.
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "gfx.h"
#include "net.h"
#include "sound.h"
#include "ui.h"

#define NAME_Y (UI_CARD_TOP + 4)  // the stop's name
#define ROW_Y  (UI_CARD_TOP + 32) // the first arrival
#define ROW_H  38
#define ROWS   TRANSIT_ARRIVALS // arrivals shown for a stop

static transit_t tr;
static net_info_t info;
static unsigned seen;
static bool drawn_failed, drawn_loading;
static int page;
static int64_t tick_at;

static int pages(void)
{
    return tr.n ? tr.n : 1;
}

// The stop of a page: the buses first, then the trams, each in the order of
// the Worker's CONFIG.
static const stop_t *stop_at(int p)
{
    for (int tram = 0; tram < 2; tram++) {
        for (int i = 0; i < tr.n; i++) {
            if (tr.stops[i].tram == (tram == 1) && p-- == 0) {
                return &tr.stops[i];
            }
        }
    }
    return NULL;
}

static void draw_stop(const stop_t *s)
{
    const uint16_t color = s->tram ? C_BLUE : C_GREEN;
    gfx_circle(20, NAME_Y + 9, 4, color);
    ui_text_fit(32, NAME_Y, 2, C_INK2, s->title, GFX_W - 46);
    if (s->error[0] || !s->n) {
        gfx_text_center(GFX_W / 2, ROW_Y + 56, 2, C_INK2, -1,
                        s->error[0] ? "No answer from this stop" : "Nothing on its way");
        return;
    }
    for (int i = 0; i < ROWS && i < s->n; i++) {
        const arrival_t *a = &s->arrivals[i];
        const int y = ROW_Y + i * ROW_H;
        gfx_rrect(14, y, 54, 30, 8, i ? C_BAND : color);
        gfx_text_center(41, y + 7, 2, i ? C_INK : s->tram ? C_WHITE : C_BG, -1, a->line);
        // On the right, how long: the number large, "min" small after it.
        int right = GFX_W - 14;
        if (a->minutes == KD_NONE) {
            right -= gfx_text_width(2, "--");
            gfx_text(right, y + 7, 2, C_INK2, -1, "--");
        } else if (a->minutes <= 0) {
            right -= gfx_text_width(4, "now");
            gfx_text(right, y - 1, 4, C_AMBER, -1, "now");
        } else {
            char text[12];
            snprintf(text, sizeof(text), "%d", a->minutes);
            right -= gfx_text_width(1, "min");
            gfx_text(right, y + 17, 1, C_INK2, -1, "min");
            right -= 4 + gfx_text_width(4, text);
            gfx_text(right, y - 1, 4, a->minutes <= 2 ? C_AMBER : i ? C_INK2 : C_INK, -1, text);
        }
        ui_text_fit(80, y + 7, 2, i ? C_INK2 : C_INK, a->dest, right - 80 - 10);
    }
}

static void draw(void)
{
    if (page >= pages()) {
        page = 0;
    }
    char note[48] = "";
    uint16_t color = C_INK2;
    if (seen && info.failed) {
        snprintf(note, sizeof(note), "old: %s", tr.at);
        color = C_AMBER;
    } else if (seen && pages() > 1) {
        snprintf(note, sizeof(note), "%s   %d / %d", tr.at, page + 1, pages());
    } else if (seen) {
        snprintf(note, sizeof(note), "%s", tr.at);
    }
    const stop_t *s = seen ? stop_at(page) : NULL;
    gfx_fill(C_BG);
    ui_card_title(!s ? "Bus and tram" : s->tram ? "Tram" : "Bus", note, color);
    if (!seen) {
        if (!info.set_up) {
            ui_message("No times in this build", "It needs the kitchen Worker");
        } else if (info.failed) {
            ui_message("No times yet", info.error);
        } else {
            ui_message("Asking for the times...", "");
        }
    } else if (!s) {
        ui_message("No stops set up", "They are in the Worker's CONFIG");
    } else {
        draw_stop(s);
    }
    ui_dots(CARD_TRANSIT);
    gfx_flush_all();
}

static void load(void)
{
    net_info(NET_TRANSIT, &info);
    if (info.version != seen) {
        net_transit(&tr);
        seen = info.version;
    }
    drawn_failed = info.failed;
    drawn_loading = info.loading;
}

static void enter(void)
{
    net_watch(NET_TRANSIT, true);
    load();
    draw();
}

static void leave(void)
{
    net_watch(NET_TRANSIT, false);
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (now - tick_at < 500000) {
        return;
    }
    tick_at = now;
    net_info_t i;
    net_info(NET_TRANSIT, &i);
    if (i.version != seen || i.failed != drawn_failed || (!seen && i.loading != drawn_loading)) {
        load();
        draw();
    }
}

static void touch(ui_event_t e, int x, int y)
{
    (void)x;
    (void)y;
    const int n = pages();
    const int to = e == UI_TAP        ? (page + 1) % n
                   : e == UI_SWIPE_UP ? page + 1
                                      : page - 1; // the swipes stop at the ends
    if (to >= 0 && to < n && to != page) {
        sound_click();
        page = to;
        draw();
    }
}

const app_t app_transit = {.name = "transit",
                           .full = true,
                           .card = true,
                           .enter = enter,
                           .tick = tick,
                           .touch = touch,
                           .leave = leave};
