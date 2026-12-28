// The Photos card: the pictures of the kitchen bucket, one at a time, the
// whole screen. A finger moves them: the photo follows it to the side, with
// the next one or the one before coming in behind, and when the finger goes
// up it goes on to that photo or, after a short move, back to its place. A
// tap on the right or the left half does the same in one go; left alone, the
// card moves on every 20 seconds. A swipe up or down leaves for the cards on
// each side.
//
// A photo that comes by itself shows through the old one (fx.c). net.c keeps
// the photos around this one in memory, so there is no wait.
//
// A slide goes straight to the screen, band by band: gfx keeps the photo
// that was there until the new one is all in. It is the fastest the screen
// takes, about 30 pictures a second.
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
#include "tr_board.h"
#include "ui.h"

static const char *TAG = "photos";

#define NEXT_AFTER_US 20000000
#define EFFECT_US     400000
#define DRAG_START    12 // pixels to the side before the photo follows the finger
#define DRAG_ENOUGH   60 // let go after this many: on to the other photo
#define BAND_ROWS     16 // a slide goes to the screen in bands of this many rows

static int index_now, shown = -1; // the photo wanted, and the one on the screen
static int64_t tick_at, shown_at;
// How long the old photo stays while the new one is not here yet: a finger
// wants an answer soon, the slideshow can wait for a slow network.
#define WAIT_FINGER_US 700000
#define WAIT_ALONE_US  10000000
static int64_t asked_at, patience_us;
static bool drawn_wait, drawn_failed;
// The effect. fx_to is the photo that comes. fx_from is spare: the screen as
// it was, for a fade, and where the next photo lands before it is fx_to.
static uint16_t *fx_from, *fx_to; // in PSRAM; NULL: no memory, no effect
static bool fx_asked, fx_on;
static fx_kind_t fx_kind, fx_kind_next = FX_FADE;
static int64_t fx_at, fx_us;
static int fx_frames;
// A slide: how many columns of fx_to are on the screen, and between which
// two numbers it runs. With a finger down, the finger says how many.
static int slide_in, slide_from, slide_to;
static bool dragging;
static int drag_in, drag_to, drag_frames; // columns asked for, and which photo comes
static int64_t drag_at;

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

// One picture of a slide, straight to the screen: `in` columns of fx_to
// next to what is left of gfx.
static void slide_frame(fx_kind_t kind, int in)
{
    static uint16_t band[GFX_W * BAND_ROWS];
    for (int y = 0; y < GFX_H; y += BAND_ROWS) {
        fx_slide(kind, in, gfx + y * GFX_W, fx_to + y * GFX_W, band, GFX_W, BAND_ROWS);
        tr_lcd_blit(0, y, GFX_W, BAND_ROWS, (const uint8_t *)band);
    }
    slide_in = in;
}

// An effect half way ends at once: gfx is the photo that was coming, or
// still the old one if the slide was on its way back.
static void settle(void)
{
    if (fx_on && slide_to) {
        memcpy(gfx, fx_to, PHOTO_BYTES);
    }
    fx_on = false;
}

static void slide_start(fx_kind_t kind, int from, int to, int64_t us)
{
    fx_kind = kind;
    slide_from = from;
    slide_to = to;
    fx_at = esp_timer_get_time();
    fx_us = us;
    fx_frames = 0;
    fx_on = true;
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
    if (net_photo_count() == 0 || !net_photo_get(index_now, fx_to ? fx_from : gfx)) {
        return false;
    }
    const int64_t now = esp_timer_get_time();
    if (fx_to) {
        settle();
        uint16_t *const spare = fx_to;
        fx_to = fx_from;
        fx_from = spare;
        if (fx_kind_next == FX_FADE) {
            memcpy(fx_from, gfx, PHOTO_BYTES); // also the card before
        }
        slide_start(fx_kind_next, 0, GFX_W, EFFECT_US);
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
    const int step = t >= fx_us ? FX_END : (int)(t * FX_END / fx_us);
    if (fx_kind == FX_FADE) {
        fx_frame(FX_FADE, step, fx_from, fx_to, gfx, GFX_W, GFX_H);
        gfx_flush_all();
    } else {
        slide_frame(fx_kind, fx_slide_in(step, slide_from, slide_to));
    }
    fx_frames++;
    if (step >= FX_END) {
        fx_on = false;
        if (fx_kind != FX_FADE && slide_to) {
            memcpy(gfx, fx_to, PHOTO_BYTES); // the new photo is the screen now
        }
        ESP_LOGI(TAG, "photo %d: %s, %d frames in %d ms", shown + 1,
                 fx_kind == FX_FADE   ? "fade"
                 : !slide_to          ? "back to its place"
                 : fx_kind == FX_NEXT ? "from the right"
                                      : "from the left",
                 fx_frames, (int)(t / 1000));
    }
}

// The finger moved: the photo goes with it. dx under 0 brings the next one.
static void drag(int dx, int dy)
{
    const int n = net_photo_count();
    if (!dragging) {
        const int side = dx < 0 ? -dx : dx, up = dy < 0 ? -dy : dy;
        if (side < DRAG_START || side <= up || n < 2 || !fx_to || shown < 0 || shown != index_now ||
            drawn_wait) {
            return;
        }
        settle();
        drag_to = -1; // no photo behind the finger yet
        drag_frames = 0;
        drag_at = esp_timer_get_time();
        dragging = true;
    }
    // The photo on the side the finger opens. It changes if the finger crosses back.
    const int to = ((shown + (dx < 0 ? 1 : -1)) % n + n) % n;
    if (to != drag_to || (dx < 0) != (fx_kind == FX_NEXT)) {
        drag_to = net_photo_get(to, fx_to) ? to : -1;
        fx_kind = dx < 0 ? FX_NEXT : FX_BACK;
        slide_in = -1; // draw it again
    }
    const int in = dx < 0 ? -dx : dx;
    drag_in = drag_to < 0 ? 0 : in > GFX_W ? GFX_W : in; // not here yet: the photo stays
}

// The finger went up: on to the other photo, or back.
static void let_go(void)
{
    const bool on = drag_in > DRAG_ENOUGH;
    const int left = on ? GFX_W - drag_in : drag_in;
    ESP_LOGI(TAG, "photo %d: followed the finger for %d frames in %d ms, let go at %d px",
             shown + 1, drag_frames, (int)((esp_timer_get_time() - drag_at) / 1000), drag_in);
    // The rest of the way takes its share of a whole slide, but not under 100 ms.
    const int64_t us = EFFECT_US * left / GFX_W;
    slide_start(fx_kind, drag_in, on ? GFX_W : 0, us < 100000 ? 100000 : us);
    shown_at = esp_timer_get_time(); // 20 seconds more for this photo, or the new one
    if (on) {
        sound_click();
        want(drag_to);
        shown = index_now;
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
    settle(); // the next card draws on the same screen
    dragging = false;
    fx_kind_next = FX_FADE;
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (dragging) {
        if (drag_in != slide_in) {
            slide_frame(fx_kind, drag_in);
            drag_frames++;
        }
        return;
    }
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
    if (dragging) {
        dragging = false;
        if (drag_to >= 0) {
            let_go();
            return;
        }
        if (e == UI_TAP) {
            return; // a short move, and no photo came behind the finger
        }
    }
    if (net_photo_count() < 2) {
        return;
    }
    // With no photo behind the finger: a swipe to the left asks for the next one.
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
                          .drag = drag,
                          .leave = leave};
