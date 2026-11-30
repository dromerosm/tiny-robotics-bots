// Photocall: a slideshow of the five photos, and a photo booth that puts the
// camera's picture in a frame on one of them.
//
// Slideshow: a new photo every 5 s; tap for the next, swipe for the next or
// the one before. Booth: the camera in a window over the photo, mirrored like
// a mirror; swipe to change the photo, tap to take a picture (3, 2, 1). The
// picture stays on the screen for 2.5 s, and GET /photo.jpg serves it.
#include <stdio.h>
#include <string.h>
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "gfx.h"
#include "photos.h"
#include "sound.h"
#include "tr_board.h"
#include "ui.h"

static const char *TAG = "photocall";

typedef enum { MENU, SLIDE, BOOTH, COUNTDOWN, REVIEW } pc_mode_t;
static pc_mode_t mode;
static int current;        // the photo on show (slideshow) or behind (booth)
static int64_t changed_at; // when the photo, the count or the review started
static int count_left;
static esp_pm_lock_handle_t awake; // no light sleep while the camera runs

// The camera window: half the camera's 320 x 240, in the middle.
#define WIN_W 160
#define WIN_H 120
#define WIN_X 80
#define WIN_Y 52
static uint16_t *win; // WIN_W x WIN_H, PSRAM

#define BTN_X   30
#define BTN_W   260
#define BTN_H   56
#define SLIDE_Y 80
#define BOOTH_Y 150

// ---- drawing ----

static void back_badge(void)
{
    // The back arrow on top of a photo, so it is clear where to tap.
    gfx_circle(26, 26, 20, C_WHITE);
    gfx_line(30, 16, 21, 26, 5, C_BLUE);
    gfx_line(21, 26, 30, 36, 5, C_BLUE);
}

static void backdrop(void)
{
    const uint16_t *p = current >= 0 ? photos_get(current) : NULL;
    if (p) {
        memcpy(gfx, p, PHOTO_BYTES);
    } else {
        gfx_fill(C_BAND);
        gfx_text_center(GFX_W / 2, 196, 2, C_INK2, -1, "No photos yet");
    }
}

static void draw_menu(void)
{
    gfx_fill(C_BG);
    ui_header("Photocall");
    ui_button(BTN_X, SLIDE_Y, BTN_W, BTN_H, "Slideshow", false);
    ui_button(BTN_X, BOOTH_Y, BTN_W, BTN_H, "Photo booth", false);
    char t[40];
    const int n = photos_count();
    if (n) {
        snprintf(t, sizeof(t), "%d photo%s", n, n == 1 ? "" : "s");
    } else {
        snprintf(t, sizeof(t), "No photos: run photos.sh");
    }
    gfx_text_center(GFX_W / 2, 218, n ? 2 : 1, C_INK2, -1, t);
    gfx_flush_all();
}

static void draw_slide(void)
{
    backdrop();
    back_badge();
    gfx_flush_all();
    changed_at = esp_timer_get_time();
}

static void draw_booth(void)
{
    backdrop();
    gfx_frame(WIN_X - 6, WIN_Y - 6, WIN_W + 12, WIN_H + 12, 6, C_WHITE);
    back_badge();
    gfx_rect(0, 206, GFX_W, 34, C_INK);
    gfx_text_center(GFX_W / 2, 214, 2, C_WHITE, -1, "Tap: photo  Swipe: frame");
    gfx_flush_all();
}

// The camera frame, halved and mirrored, into the window buffer.
static void shrink(const camera_fb_t *fb, uint16_t *out)
{
    const uint16_t *src = (const uint16_t *)fb->buf;
    const int sw = fb->width;
    for (int y = 0; y < WIN_H; y++) {
        const uint16_t *row = src + (y * 2) * sw;
        uint16_t *o = out + y * WIN_W;
        for (int x = 0; x < WIN_W; x++) {
            o[x] = row[sw - 1 - x * 2];
        }
    }
}

// One camera frame into the window. Returns false if there was none.
static bool preview(void)
{
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
        return false;
    }
    if (fb->width >= WIN_W * 2 && fb->height >= WIN_H * 2) {
        shrink(fb, win);
    }
    esp_camera_fb_return(fb);
    tr_lcd_blit(WIN_X, WIN_Y, WIN_W, WIN_H, (const uint8_t *)win);
    return true;
}

static void draw_count(int n)
{
    char d[2] = {(char)('0' + n), 0};
    gfx_circle(GFX_W / 2, 26, 22, C_RED);
    gfx_text_center(GFX_W / 2, 12, 4, C_WHITE, -1, d);
    gfx_flush(0, 50);
}

// The picture: the backdrop, the frame and the camera window, as on the screen.
static void take(void)
{
    uint16_t *shot = photos_shot_buffer();
    if (!shot) {
        return;
    }
    backdrop();
    gfx_frame(WIN_X - 6, WIN_Y - 6, WIN_W + 12, WIN_H + 12, 6, C_WHITE);
    for (int y = 0; y < WIN_H; y++) {
        memcpy(gfx + (WIN_Y + y) * GFX_W + WIN_X, win + y * WIN_W, WIN_W * sizeof(uint16_t));
    }
    memcpy(shot, gfx, PHOTO_BYTES);
    photos_shot_done();
    // On the screen: the picture, with a white flash first.
    gfx_fill(C_WHITE);
    gfx_flush_all();
    memcpy(gfx, shot, PHOTO_BYTES);
    gfx_rect(0, 206, GFX_W, 34, C_INK);
    gfx_text_center(GFX_W / 2, 214, 2, C_WHITE, -1, "Saved: /photo.jpg");
    gfx_flush_all();
    ESP_LOGI(TAG, "picture taken");
}

// ---- modes ----

static void camera_on(void)
{
    if (!win) {
        win = heap_caps_calloc(WIN_W * WIN_H, sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    }
    if (!awake) {
        esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "camera", &awake);
    }
    if (awake) {
        esp_pm_lock_acquire(awake);
    }
    if (tr_cam_start() != ESP_OK) {
        ESP_LOGW(TAG, "no camera");
    }
}

static void camera_off(void)
{
    if (tr_cam_started()) {
        tr_cam_stop();
    }
    if (awake) {
        esp_pm_lock_release(awake);
    }
}

static void enter(void)
{
    mode = MENU;
    current = photos_next(-1, 1);
    draw_menu();
}

static void leave(void)
{
    ui_keep_awake(false);
    if (mode == BOOTH || mode == COUNTDOWN || mode == REVIEW) {
        camera_off();
    }
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    switch (mode) {
        case SLIDE:
            if (now - changed_at > 5000000 && photos_count() > 1) {
                current = photos_next(current, 1);
                draw_slide();
            }
            break;
        case BOOTH:
            preview();
            break;
        case COUNTDOWN:
            preview();
            if (now - changed_at > 1000000) {
                changed_at = now;
                if (--count_left > 0) {
                    sound_beep(1200, 120);
                    draw_count(count_left);
                } else {
                    sound_shutter();
                    take();
                    mode = REVIEW;
                }
            }
            break;
        case REVIEW:
            if (now - changed_at > 2500000) {
                mode = BOOTH;
                draw_booth();
            }
            break;
        default:
            break;
    }
}

static void touch(ui_event_t e, int x, int y)
{
    switch (mode) {
        case MENU:
            if (e != UI_TAP) {
                return;
            }
            if (ui_hit(x, y, BTN_X, SLIDE_Y, BTN_W, BTN_H)) {
                sound_click();
                mode = SLIDE;
                ui_keep_awake(true); // watched, not touched
                draw_slide();
            } else if (ui_hit(x, y, BTN_X, BOOTH_Y, BTN_W, BTN_H)) {
                sound_click();
                mode = BOOTH;
                ui_keep_awake(true);
                camera_on();
                draw_booth();
            }
            break;
        case SLIDE:
            if (photos_count() > 1) {
                current = photos_next(current, e == UI_SWIPE_RIGHT ? -1 : 1);
                draw_slide();
            }
            break;
        case BOOTH:
            if (e == UI_TAP) {
                mode = COUNTDOWN;
                count_left = 3;
                changed_at = esp_timer_get_time();
                sound_beep(1200, 120);
                draw_count(3);
            } else if (photos_count() > 1) {
                current = photos_next(current, e == UI_SWIPE_RIGHT ? -1 : 1);
                draw_booth();
            }
            break;
        default:
            break;
    }
}

const app_t app_photo = {
    .name = "photocall", .enter = enter, .tick = tick, .touch = touch, .leave = leave};
