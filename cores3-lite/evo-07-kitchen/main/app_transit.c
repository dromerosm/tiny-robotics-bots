// The Bus and tram card: when the next ones leave from the stops near home,
// from the kitchen Worker, asked again every 30 seconds while the card is
// open. The buses have their pages and the trams theirs, buses first. Three
// stops fit on a page: a swipe up shows the next page and a swipe down the
// one before. A tap goes on too, and around.
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "gfx.h"
#include "net.h"
#include "sound.h"
#include "ui.h"

#define STOPS_PAGE 3
#define STOP_H     62
#define ROWS       2 // arrivals shown for each stop

static transit_t tr;
static net_info_t info;
static unsigned seen;
static bool drawn_failed, drawn_loading;
static int page;
static int64_t tick_at;

// How many pages the buses (tram false) or the trams take.
static int pages_of(bool tram)
{
    int n = 0;
    for (int i = 0; i < tr.n; i++) {
        n += tr.stops[i].tram == tram;
    }
    return (n + STOPS_PAGE - 1) / STOPS_PAGE;
}

static int pages(void)
{
    const int n = pages_of(false) + pages_of(true);
    return n ? n : 1;
}

static void draw_stop(const stop_t *s, int y)
{
    const uint16_t color = s->tram ? C_BLUE : C_GREEN;
    char text[40];
    gfx_circle(18, y + 7, 3, color);
    ui_text_fit(28, y + 3, 1, C_INK2, s->title, GFX_W - 42);
    if (s->error[0] || !s->n) {
        snprintf(text, sizeof(text), "%s",
                 s->error[0] ? "No answer from this stop" : "Nothing on its way");
        gfx_text(14, y + 22, 2, C_INK2, -1, text);
        return;
    }
    for (int i = 0; i < ROWS && i < s->n; i++) {
        const arrival_t *a = &s->arrivals[i];
        const int ry = y + 17 + i * 22;
        gfx_rrect(14, ry, 42, 20, 6, i ? C_BAND : color);
        gfx_text_center(35, ry + 2, 2, i ? C_INK : s->tram ? C_WHITE : C_BG, -1, a->line);
        ui_text_fit(64, ry + 2, 2, i ? C_INK2 : C_INK, a->dest, 168);
        if (a->minutes == KD_NONE) {
            ui_text_right(GFX_W - 14, ry + 2, 2, C_INK2, "--");
        } else if (a->minutes <= 0) {
            ui_text_right(GFX_W - 14, ry + 2, 2, C_AMBER, "now");
        } else {
            snprintf(text, sizeof(text), "%d min", a->minutes);
            ui_text_right(GFX_W - 14, ry + 2, 2,
                          a->minutes <= 2 ? C_AMBER
                          : i             ? C_INK2
                                          : C_INK,
                          text);
        }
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
    // This page: the buses first, then the trams.
    const bool tram = page >= pages_of(false);
    const int skip = (tram ? page - pages_of(false) : page) * STOPS_PAGE;
    gfx_fill(C_BG);
    ui_card_title(!seen || !tr.n ? "Bus and tram" : tram ? "Tram" : "Bus", note, color);
    if (!seen) {
        if (!info.set_up) {
            ui_message("No times in this build", "It needs the kitchen Worker");
        } else if (info.failed) {
            ui_message("No times yet", info.error);
        } else {
            ui_message("Asking for the times...", "");
        }
    } else if (!tr.n) {
        ui_message("No stops set up", "They are in the Worker's CONFIG");
    } else {
        for (int i = 0, k = 0; i < tr.n && k < skip + STOPS_PAGE; i++) {
            if (tr.stops[i].tram != tram) {
                continue;
            }
            if (k >= skip) {
                draw_stop(&tr.stops[i], UI_CARD_TOP + (k - skip) * STOP_H);
            }
            k++;
        }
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
