// The Photos card: the pictures of the kitchen bucket, one at a time, the
// whole screen. A tap on the right half shows the next one, on the left half
// the one before; left alone, it moves on every 20 seconds.
//
// The pictures are made for this screen on a computer (tools/kitchen-photos):
// 320 x 240 pixels, already in the screen's 16-bit colors, so the board only
// copies them.
#include <stdio.h>
#include "esp_timer.h"
#include "gfx.h"
#include "net.h"
#include "sound.h"
#include "ui.h"

#define NEXT_AFTER_US 20000000

static int index_now, shown = -1; // the photo wanted, and the one on the screen
static int64_t tick_at, shown_at;
static bool drawn_wait, drawn_failed;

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

// The photo, if it is here.
static bool show(void)
{
    if (net_photo_count() == 0 || !net_photo_get(index_now, gfx)) {
        return false;
    }
    gfx_flush_all();
    shown = index_now;
    shown_at = esp_timer_get_time();
    drawn_wait = false;
    return true;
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
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (now - tick_at < 200000) {
        return;
    }
    tick_at = now;
    if (shown != index_now || net_photo_count() == 0) {
        want(index_now); // the list may have come since
        if (!show()) {
            net_info_t info;
            net_info(NET_PHOTOS, &info);
            if (!drawn_wait || info.failed != drawn_failed) {
                wait_screen();
            }
        }
    } else if (now - shown_at > NEXT_AFTER_US && net_photo_count() > 1) {
        want(index_now + 1);
    }
}

static void touch(ui_event_t e, int x, int y)
{
    (void)y;
    if (e != UI_TAP || net_photo_count() < 2) {
        return;
    }
    sound_click();
    want(index_now + (x < GFX_W / 2 ? -1 : 1));
    shown_at = esp_timer_get_time(); // the old one stays until the new one is here
}

const app_t app_photos = {.name = "photos",
                          .full = true,
                          .card = true,
                          .enter = enter,
                          .tick = tick,
                          .touch = touch,
                          .leave = leave};
