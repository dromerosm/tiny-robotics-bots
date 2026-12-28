// The Photos card: the pictures of the kitchen bucket, one at a time, the
// whole screen. A swipe to the left shows the next one, to the right the one
// before, as do taps on the right and left halves; left alone, it moves on
// every 20 seconds. A swipe up or down leaves for the cards on each side.
//
// A photo comes in with an effect (fx.c): it slides in from the side the
// finger asked for, or shows through the old one when it comes by itself.
// net.c keeps the photos around this one in memory, so there is no wait.
//
// The pictures are made for this screen on a computer (tools/kitchen-photos):
// 320 x 240 pixels, already in the screen's 16-bit colors, so the board only
// copies them.
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fx.h"
#include "gfx.h"
#include "kdata.h"
#include "net.h"
#include "sound.h"
#include "ui.h"

static const char *TAG = "photos";

#define NEXT_AFTER_US 20000000
#define EFFECT_US     400000

static int index_now, shown = -1; // the photo wanted, and the one on the screen
static int64_t tick_at, shown_at;
// How long the old photo stays while the new one is not here yet: a finger
// wants an answer soon, the slideshow can wait for a slow network.
#define WAIT_FINGER_US 700000
#define WAIT_ALONE_US  10000000
static int64_t asked_at, patience_us;
static bool drawn_wait, drawn_failed;
// The effect: the screen as it was, the photo that comes, and how far it is.
static uint16_t *fx_from, *fx_to; // in PSRAM; NULL: no memory, no effect
static bool fx_asked, fx_on;
static fx_kind_t fx_kind, fx_kind_next = FX_FADE;
static int64_t fx_at;
static int fx_frames;

static void wait_screen(void)
{
    net_info_t info;
    net_info(NET_PHOTOS, &info);
    gfx_fill(C_BG);
    if (!info.set_up) {
        ui_message("No photos in this build", "It needs the kitchen Worker");
    } else if (info.version && net_photo_count() == 0) {
        ui_message("No photos yet", "Send some with tools/kitchen-photos");
    } else if (info.failed) {
        ui_message("The photos do not come", info.error);
    } else {
        ui_message("Getting the photo...", "");
    }
    ui_dots(CARD_PHOTOS);
    gfx_flush_all();
    drawn_wait = true;
    drawn_failed = info.failed;
}

static void want(int index)
{
    const int n = net_photo_count();
    index_now = n ? ((index % n) + n) % n : 0;
    net_photo_want(index_now);
}

// The photo, if it is here: at once, or as the start of its effect.
static bool show(void)
{
    if (!fx_asked) {
        fx_asked = true;
        fx_from = heap_caps_malloc(PHOTO_BYTES, MALLOC_CAP_SPIRAM);
        fx_to = heap_caps_malloc(PHOTO_BYTES, MALLOC_CAP_SPIRAM);
        if (!fx_from || !fx_to) {
            heap_caps_free(fx_from);
            heap_caps_free(fx_to);
            fx_from = fx_to = NULL;
        }
    }
    if (net_photo_count() == 0 || !net_photo_get(index_now, fx_to ? fx_to : gfx)) {
        return false;
    }
    const int64_t now = esp_timer_get_time();
    if (fx_to) {
        memcpy(fx_from, gfx, PHOTO_BYTES); // also a photo half way in, or the card before
        fx_kind = fx_kind_next;
        fx_at = now;
        fx_frames = 0;
        fx_on = true;
    } else {
        gfx_flush_all();
    }
    fx_kind_next = FX_FADE;
    shown = index_now;
    shown_at = now;
    drawn_wait = false;
    return true;
}

// The next frame of the effect. It goes by the clock, so a slow screen shows
// fewer frames and not a longer effect.
static void effect(void)
{
    const int64_t t = esp_timer_get_time() - fx_at;
    const int step = t >= EFFECT_US ? FX_END : (int)(t * FX_END / EFFECT_US);
    fx_frame(fx_kind, step, fx_from, fx_to, gfx, GFX_W, GFX_H);
    gfx_flush_all();
    fx_frames++;
    if (step >= FX_END) {
        fx_on = false;
        ESP_LOGI(TAG, "photo %d: %s, %d frames in %d ms", shown + 1,
                 fx_kind == FX_FADE   ? "fade"
                 : fx_kind == FX_NEXT ? "from the right"
                                      : "from the left",
                 fx_frames, (int)(t / 1000));
    }
}

static void enter(void)
{
    net_watch(NET_PHOTOS, true);
    shown = -1;
    want(index_now);
    if (!show()) {
        wait_screen();
    }
}

static void leave(void)
{
    net_watch(NET_PHOTOS, false);
    fx_on = false; // the next card draws on the same screen
    fx_kind_next = FX_FADE;
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    const bool other = shown != index_now || net_photo_count() == 0;
    // Another photo is wanted: looked for at every tick, since it is in
    // memory most of the time. It may start over an effect half way.
    if (other && show()) {
        return;
    }
    if (fx_on) {
        effect();
        return;
    }
    if (now - tick_at < 200000) {
        return;
    }
    tick_at = now;
    if (other) {
        want(index_now); // the list may have come since
        net_info_t info;
        net_info(NET_PHOTOS, &info);
        // The old photo stays for a moment: the new one is on its way.
        const bool patient = shown >= 0 && !info.failed && now - asked_at < patience_us;
        if (drawn_wait ? info.failed != drawn_failed : !patient) {
            wait_screen();
        }
    } else if (now - shown_at > NEXT_AFTER_US && net_photo_count() > 1) {
        asked_at = now;
        patience_us = WAIT_ALONE_US;
        want(index_now + 1);
    }
}

static void touch(ui_event_t e, int x, int y)
{
    (void)y;
    if (net_photo_count() < 2) {
        return;
    }
    // The photo follows the finger: a swipe to the left brings the next one.
    const bool next = e == UI_TAP ? x >= GFX_W / 2 : e == UI_SWIPE_LEFT;
    sound_click();
    fx_kind_next = next ? FX_NEXT : FX_BACK;
    asked_at = esp_timer_get_time();
    patience_us = WAIT_FINGER_US;
    want(index_now + (next ? 1 : -1));
    shown_at = esp_timer_get_time(); // the old one stays until the new one is here
}

const app_t app_photos = {.name = "photos",
                          .full = true,
                          .card = true,
                          .pages = true,
                          .enter = enter,
                          .tick = tick,
                          .touch = touch,
                          .leave = leave};
