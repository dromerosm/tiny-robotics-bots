// ui: the menu and the touch loop. One task reads the touch chip every 20 ms,
// turns presses into taps and swipes, and calls the open app.
#include "ui.h"
#include <stdio.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gfx.h"
#include "settings.h"
#include "sound.h"
#include "status.h"
#include "tr_board.h"

static const char *TAG = "ui";
static const app_t *apps[] = {&app_status, &app_wifi, &app_photo};
#define APPS (sizeof(apps) / sizeof(apps[0]))
static const app_t *open_app; // NULL: the menu
static bool go_home;
static volatile bool keep_awake;
static volatile int64_t touched_at; // last touch, or when keep_awake ended

// ---- icons, 64 x 64, drawn around their center ----

static void icon_status(int cx, int cy)
{
    // A gauge: an open ring, a needle and its hub.
    gfx_arc(cx, cy + 4, 27, 6, 0, 180, C_INK);
    gfx_arc(cx, cy + 4, 27, 6, 120, 180, C_BLUE);
    gfx_line(cx, cy + 4, cx + 15, cy - 12, 5, C_INK);
    gfx_circle(cx, cy + 4, 6, C_BLUE);
    gfx_rect(cx - 28, cy + 14, 56, 5, C_INK);
}

static void icon_wifi(int cx, int cy)
{
    // Three arcs and a dot, the outer two blue.
    gfx_arc(cx, cy + 20, 34, 6, 45, 135, C_BLUE);
    gfx_arc(cx, cy + 20, 23, 6, 45, 135, C_BLUE);
    gfx_arc(cx, cy + 20, 12, 6, 45, 135, C_INK);
    gfx_circle(cx, cy + 20, 4, C_INK);
}

static void icon_photo(int cx, int cy)
{
    // A camera: body, top bump, lens and a red light.
    gfx_rect(cx - 28, cy - 14, 56, 36, C_INK);
    gfx_rect(cx - 12, cy - 22, 24, 10, C_INK);
    gfx_circle(cx, cy + 4, 14, C_WHITE);
    gfx_circle(cx, cy + 4, 10, C_BLUE);
    gfx_circle(cx + 20, cy - 7, 3, C_RED);
}

static void (*const icons[APPS])(int, int) = {icon_status, icon_wifi, icon_photo};
static const char *const labels[APPS] = {"Status", "Wi-Fi", "Photocall"};
#define TILE_W 96
#define TILE_H 112
#define TILE_Y 84
static int tile_x(int i)
{
    return 10 + i * (TILE_W + 8);
}

// The bottom line of the menu: time, Wi-Fi and battery.
static void menu_bar(void)
{
    char text[48];
    status_line(text, sizeof(text));
    gfx_rect(0, 208, GFX_W, 32, C_BG);
    gfx_text_center(GFX_W / 2, 216, 2, C_INK2, -1, text);
}

static void draw_tile(int i, bool pressed)
{
    const int x = tile_x(i);
    gfx_rect(x, TILE_Y, TILE_W, TILE_H, pressed ? C_BAND : C_BG);
    icons[i](x + TILE_W / 2, TILE_Y + 42);
    gfx_text_center(x + TILE_W / 2, TILE_Y + 88, 2, C_INK, -1, labels[i]);
}

static void menu_draw(void)
{
    gfx_fill(C_BG);
    // The logo: CORE in dark grey, S3 in blue, as on the factory screen.
    int x = gfx_text(14, 18, 6, C_INK, -1, "CORE");
    x = gfx_text(x, 18, 6, C_BLUE, -1, "S3");
    gfx_text(x + 4, 50, 2, C_INK2, -1, "Lite");
    for (size_t i = 0; i < APPS; i++) {
        draw_tile(i, false);
    }
    menu_bar();
    gfx_flush_all();
}

static int menu_tile_at(int x, int y)
{
    for (size_t i = 0; i < APPS; i++) {
        if (ui_hit(x, y, tile_x(i), TILE_Y, TILE_W, TILE_H)) {
            return (int)i;
        }
    }
    return -1;
}

// ---- shared pieces ----

bool ui_hit(int x, int y, int bx, int by, int bw, int bh)
{
    return x >= bx && x < bx + bw && y >= by && y < by + bh;
}

void ui_button(int x, int y, int w, int h, const char *label, bool pressed)
{
    gfx_rect(x, y, w, h, pressed ? C_PALE : C_BLUE);
    gfx_text_center(x + w / 2, y + (h - 16) / 2, 2, C_WHITE, -1, label);
}

void ui_header(const char *title)
{
    gfx_rect(0, 0, GFX_W, UI_HEADER_H, C_BAND);
    // The back arrow: a blue chevron.
    gfx_line(34, 14, 20, 28, 6, C_BLUE);
    gfx_line(20, 28, 34, 42, 6, C_BLUE);
    gfx_text_center(GFX_W / 2, 14, 4, C_INK, -1, title);
}

void ui_home(void)
{
    go_home = true;
}

void ui_keep_awake(bool on)
{
    keep_awake = on;
    touched_at = esp_timer_get_time(); // the 60 s start again when it ends
}

static void open(const app_t *app)
{
    if (open_app && open_app->leave) {
        open_app->leave();
    }
    open_app = app;
    if (app) {
        ESP_LOGI(TAG, "open %s", app->name);
        app->enter();
    } else {
        menu_draw();
    }
}

// ---- the touch loop ----

static void ui_task(void *arg)
{
    bool down = false, screen_on = true, waking = false;
    int x0 = 0, y0 = 0, x = 0, y = 0, pressed_tile = -1;
    int64_t bar_at = 0;
    touched_at = esp_timer_get_time();
    menu_draw();
    for (;;) {
        int tx, ty;
        const bool now = tr_touch_read(&tx, &ty);
        if (now) {
            touched_at = esp_timer_get_time();
        }
        if (!screen_on) {
            if (now) { // wake up; this touch does nothing else
                tr_lcd_power(true);
                gfx_flush_all(); // what was drawn while off was not sent
                screen_on = true;
                waking = true;
                down = true;
            } else {
                vTaskDelay(pdMS_TO_TICKS(100)); // nothing to show: look less often
            }
            continue;
        }
        if (waking) { // the waking touch: wait for the finger to go up
            waking = now;
            down = now;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (now) {
            if (!down) { // finger down
                x0 = tx;
                y0 = ty;
                if (!open_app && (pressed_tile = menu_tile_at(tx, ty)) >= 0) {
                    draw_tile(pressed_tile, true);
                    gfx_flush(TILE_Y, TILE_H);
                }
            }
            x = tx;
            y = ty;
        } else if (down) { // finger up: a tap or a swipe
            const int dx = x - x0, dy = y - y0;
            const bool swipe = abs(dx) > 60 && abs(dx) > 2 * abs(dy);
            if (!open_app) {
                if (pressed_tile >= 0) {
                    draw_tile(pressed_tile, false);
                    gfx_flush(TILE_Y, TILE_H);
                    if (!swipe && menu_tile_at(x, y) == pressed_tile) {
                        sound_click();
                        open(apps[pressed_tile]);
                    }
                }
            } else if (!swipe && x0 < 64 && y0 < UI_HEADER_H) {
                sound_click();
                open(NULL);
            } else if (open_app->touch) {
                open_app->touch(swipe ? (dx < 0 ? UI_SWIPE_LEFT : UI_SWIPE_RIGHT) : UI_TAP, x0, y0);
            }
            pressed_tile = -1;
        }
        down = now;
        if (!down && !keep_awake &&
            esp_timer_get_time() - touched_at > UI_SCREEN_OFF_S * 1000000LL) {
            ESP_LOGI(TAG, "screen off");
            tr_lcd_power(false);
            screen_on = false;
            continue;
        }
        if (go_home) {
            go_home = false;
            open(NULL);
        }
        if (open_app) {
            if (open_app->tick) {
                open_app->tick();
            }
        } else if (esp_timer_get_time() - bar_at > 5000000) { // the menu's bar every 5 s
            bar_at = esp_timer_get_time();
            menu_bar();
            gfx_flush(208, 32);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

esp_err_t ui_start(void)
{
    esp_err_t err = gfx_init();
    if (err == ESP_OK) {
        err = tr_lcd_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no screen: %s", esp_err_to_name(err));
        return err;
    }
    tr_lcd_brightness(settings.brightness);
    return xTaskCreate(ui_task, "ui", 6144, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
