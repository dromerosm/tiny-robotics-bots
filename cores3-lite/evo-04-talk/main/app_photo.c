// Photos: a slideshow of the five photos, a new one every 5 s. Tap or swipe
// left for the next, swipe right for the one before. The photos come from
// photos.sh (photos.c); the screen stays on while they show.
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "gfx.h"
#include "photos.h"
#include "ui.h"

static int current;        // the photo on show, or -1
static int64_t changed_at; // when it went up

static void back_badge(void)
{
    // The back arrow on top of a photo, so it is clear where to tap.
    gfx_circle(26, 26, 20, C_WHITE);
    gfx_line(30, 16, 21, 26, 5, C_BLUE);
    gfx_line(21, 26, 30, 36, 5, C_BLUE);
}

static void draw(void)
{
    const uint16_t *p = current >= 0 ? photos_get(current) : NULL;
    if (p) {
        memcpy(gfx, p, PHOTO_BYTES);
    } else {
        gfx_fill(C_BAND);
        gfx_text_center(GFX_W / 2, 104, 2, C_INK, -1, "No photos yet");
        gfx_text_center(GFX_W / 2, 132, 1, C_INK2, -1, "Send them with photos.sh");
    }
    back_badge();
    gfx_flush_all();
    changed_at = esp_timer_get_time();
}

static void enter(void)
{
    current = photos_next(-1, 1);
    ui_keep_awake(true); // watched, not touched
    draw();
}

static void leave(void)
{
    ui_keep_awake(false);
}

static void tick(void)
{
    if (esp_timer_get_time() - changed_at > 5000000 && photos_count() > 1) {
        current = photos_next(current, 1);
        draw();
    }
}

static void touch(ui_event_t e, int x, int y)
{
    if (photos_count() > 1) {
        current = photos_next(current, e == UI_SWIPE_RIGHT ? -1 : 1);
        draw();
    }
}

const app_t app_photo = {
    .name = "photos", .enter = enter, .tick = tick, .touch = touch, .leave = leave};
