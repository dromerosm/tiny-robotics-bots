// The Home card: the fridge door on top, the plugs under it.
//
// The door: closed or open and for how long, how many times it was opened
// today, and the longest time. door.c works it out from the motion sensor.
//
// The plugs: one button for each outlet the home bridge knows. Blue is on. A
// tap switches it; the dot turns amber until the bridge says it is done. An
// outlet the bridge will not switch (the one that feeds the access point) is
// shown but does nothing.
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "fridge.h"
#include "gfx.h"
#include "net.h"
#include "sound.h"
#include "ui.h"

#define DOOR_Y  40
#define DOOR_H  62
#define PLUGS_Y 110
#define PLUG_W  148

static plugs_t plugs;
static net_info_t info;
static fridge_t fr;
static unsigned seen;
static int64_t tick_at, asked_at[PLUGS_MAX]; // when a switch was asked, 0 if not waiting
static int asked_on[PLUGS_MAX];
static char door_key[48];

static int rows(void)
{
    return plugs.n > 6 ? 4 : 3;
}

static void plug_box(int i, int *x, int *y, int *h)
{
    const int pitch = (UI_CARD_BOTTOM - PLUGS_Y + 4) / rows();
    *x = 8 + (i % 2) * (PLUG_W + 8);
    *y = PLUGS_Y + (i / 2) * pitch;
    *h = pitch - 4;
}

// "0:42", or "12 min" from ten minutes up.
static void span(char *text, size_t size, int s)
{
    if (s >= 600) {
        snprintf(text, size, "%d min", s / 60);
    } else {
        snprintf(text, size, "%d:%02d", s / 60, s % 60);
    }
}

static void draw_door(void)
{
    char text[80], a[24], b[24];
    gfx_rect(0, DOOR_Y, GFX_W, DOOR_H + 4, C_BG);
    gfx_rrect(8, DOOR_Y, GFX_W - 16, DOOR_H, 12, C_BAND);
    // A small fridge: two doors and their handles.
    const uint16_t ink = fr.open ? C_AMBER : C_INK2;
    gfx_rrect(22, DOOR_Y + 10, 24, 42, 5, ink);
    gfx_rect(22, DOOR_Y + 25, 24, 2, C_BAND);
    gfx_rect(27, DOOR_Y + 16, 2, 6, C_BAND);
    gfx_rect(27, DOOR_Y + 31, 2, 12, C_BAND);

    gfx_text(60, DOOR_Y + 5, 1, C_INK2, -1, "FRIDGE DOOR");
    if (!fr.sensor) {
        gfx_text(60, DOOR_Y + 24, 2, C_INK2, -1, "No motion sensor");
        return;
    }
    if (!fr.upright) {
        gfx_text(60, DOOR_Y + 20, 2, C_INK2, -1, "Not on a door");
        gfx_text(60, DOOR_Y + 42, 1, C_INK2, -1, "It counts when it stands upright");
        return;
    }
    if (fr.open) {
        span(a, sizeof(a), fr.open_s);
        snprintf(text, sizeof(text), "Open %s", a);
        gfx_text(60, DOOR_Y + 20, 4, fr.open_s >= DOOR_LEFT_OPEN_S ? C_RED : C_AMBER, -1, text);
    } else {
        gfx_text(60, DOOR_Y + 20, 4, C_GREEN, -1, "Closed");
    }
    if (fr.count) {
        span(a, sizeof(a), fr.last_s);
        span(b, sizeof(b), fr.longest_s);
        snprintf(text, sizeof(text), "last %s   longest %s", a, b);
        gfx_text(60, DOOR_Y + 50, 1, C_INK2, -1, text);
    }
    snprintf(text, sizeof(text), "%d", fr.count);
    ui_text_right(GFX_W - 22, DOOR_Y + 9, 4, C_INK, text);
    ui_text_right(GFX_W - 22, DOOR_Y + 50, 1, C_INK2, "times today");
}

static void draw_plug(int i)
{
    const plug_t *p = &plugs.plugs[i];
    int x, y, h;
    plug_box(i, &x, &y, &h);
    const bool on = p->on == 1, waiting = asked_at[i] != 0;
    gfx_rrect(x, y, PLUG_W, h, 10, on ? C_BLUE : C_BAND);
    // A long name ("Kitchen strip usb") goes in the small font.
    const int scale = gfx_text_width(2, p->name) <= PLUG_W - 44 ? 2 : 1;
    ui_text_fit(x + 12, y + (h - (scale == 2 ? 16 : 11)) / 2, scale,
                on                       ? C_WHITE
                : p->locked || p->on < 0 ? C_INK2
                                         : C_INK,
                p->name, PLUG_W - 44);
    const int cx = x + PLUG_W - 18, cy = y + h / 2;
    if (waiting) {
        gfx_circle(cx, cy, 6, C_AMBER);
    } else if (p->locked) { // a small lock: it can not be switched from here
        gfx_ring(cx, cy - 3, 4, 2, on ? C_WHITE : C_INK2);
        gfx_rrect(cx - 6, cy - 2, 12, 9, 2, on ? C_WHITE : C_INK2);
    } else if (p->on < 0) {
        gfx_text_center(cx, cy - 8, 2, C_INK2, -1, "?");
    } else if (on) {
        gfx_circle(cx, cy, 6, C_WHITE);
    } else {
        gfx_ring(cx, cy, 6, 2, C_INK2);
    }
}

static void draw_plugs(void)
{
    gfx_rect(0, PLUGS_Y - 4, GFX_W, UI_CARD_BOTTOM - PLUGS_Y + 6, C_BG);
    if (!info.set_up) {
        gfx_text_center(GFX_W / 2, 150, 2, C_INK2, -1, "No plugs in this build");
        gfx_text_center(GFX_W / 2, 174, 1, C_INK2, -1, "It needs the home bridge's address");
    } else if (!seen) {
        gfx_text_center(GFX_W / 2, 156, 2, C_INK2, -1,
                        info.failed ? "The bridge does not answer" : "Asking the bridge...");
    } else if (!plugs.n) {
        gfx_text_center(GFX_W / 2, 156, 2, C_INK2, -1, "The bridge has no plugs");
    } else {
        for (int i = 0; i < plugs.n; i++) {
            draw_plug(i);
        }
    }
}

static void draw_title(void)
{
    ui_card_title("Home",
                  seen && info.failed ? "bridge: no answer"
                  : net_demo()        ? "demo"
                                      : "",
                  seen && info.failed ? C_AMBER : C_INK2);
}

static void door_changed(char *key, size_t size)
{
    fridge_get(&fr);
    snprintf(key, size, "%d %d %d %d %d %d %d", fr.sensor, fr.upright, fr.open, fr.open_s, fr.count,
             fr.last_s, fr.longest_s);
}

static void load(void)
{
    net_info(NET_PLUGS, &info);
    if (info.version != seen) {
        net_plugs(&plugs);
        seen = info.version;
        // An answer that shows what was asked ends the wait.
        for (int i = 0; i < PLUGS_MAX; i++) {
            if (asked_at[i] && (i >= plugs.n || plugs.plugs[i].on == asked_on[i])) {
                asked_at[i] = 0;
            }
        }
    }
}

static void enter(void)
{
    net_watch(NET_PLUGS, true);
    memset(asked_at, 0, sizeof(asked_at));
    load();
    door_changed(door_key, sizeof(door_key));
    gfx_fill(C_BG);
    draw_title();
    draw_door();
    draw_plugs();
    ui_dots(CARD_HOME);
    gfx_flush_all();
}

static void leave(void)
{
    net_watch(NET_PLUGS, false);
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (now - tick_at < 250000) {
        return;
    }
    tick_at = now;
    char key[48];
    door_changed(key, sizeof(key));
    if (strcmp(key, door_key)) {
        strcpy(door_key, key);
        draw_door();
        gfx_flush(DOOR_Y, DOOR_H + 4);
    }
    net_info_t i;
    net_info(NET_PLUGS, &i);
    bool redraw = i.version != seen || i.failed != info.failed || i.set_up != info.set_up;
    for (int k = 0; k < PLUGS_MAX; k++) { // a switch that never showed: stop waiting
        if (asked_at[k] && now - asked_at[k] > 12000000) {
            asked_at[k] = 0;
            redraw = true;
        }
    }
    if (redraw) {
        load();
        draw_title();
        draw_plugs();
        gfx_flush(0, UI_CARD_TOP);
        gfx_flush(PLUGS_Y - 4, UI_CARD_BOTTOM - PLUGS_Y + 6);
    }
}

static void touch(ui_event_t e, int x, int y)
{
    // The fridge panel opens the door model's recording.
    if (e == UI_TAP && fr.sensor && ui_hit(x, y, 8, DOOR_Y, GFX_W - 16, DOOR_H)) {
        sound_click();
        ui_open(&app_record);
        return;
    }
    if (e != UI_TAP || y < PLUGS_Y - 2) {
        return;
    }
    for (int i = 0; i < plugs.n; i++) {
        int bx, by, bh;
        plug_box(i, &bx, &by, &bh);
        if (!ui_hit(x, y, bx, by - 2, PLUG_W, bh + 4)) {
            continue;
        }
        const plug_t *p = &plugs.plugs[i];
        if (p->locked || p->on < 0 || asked_at[i]) {
            sound_beep(400, 120); // not one to switch, or still busy
            return;
        }
        sound_click();
        asked_on[i] = !p->on;
        asked_at[i] = esp_timer_get_time();
        net_plug_set(p->dev, p->sw, !p->on);
        draw_plug(i);
        gfx_flush(by, bh);
        return;
    }
}

const app_t app_home = {.name = "home",
                        .full = true,
                        .card = true,
                        .enter = enter,
                        .tick = tick,
                        .touch = touch,
                        .leave = leave};
