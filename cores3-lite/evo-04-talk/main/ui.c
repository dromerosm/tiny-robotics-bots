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
#include "sensors.h"
#include "esp_pm.h"
#include <math.h>
#include "tr_board.h"
#include "tr_ota.h"
#include "img_converters.h"
#include "freertos/queue.h"
#include "skin.h"

static const char *TAG = "ui";
// The menu's tiles; Settings opens from the gear at the top right.
static const app_t *apps[] = {&app_talk, &app_photo};
#define APPS (sizeof(apps) / sizeof(apps[0]))
static const app_t *open_app; // NULL: the menu
static bool go_home;
static volatile bool keep_awake;
static volatile int64_t touched_at; // last touch, or when keep_awake ended

// Touches sent over the network (POST /ui), for tests: a press at (x, y)
// held for a few frames, then a release at (x2, y2).
typedef struct {
    int x, y, x2, y2;
} fake_t;
static QueueHandle_t fakes;
static fake_t fake;
static int fake_frames; // > 0 while a fake touch is down

// ---- icons ----

#define TILE_Y 66
#define TILE_H 138

// Each tile shows a picture and its name below, as one block in the middle
// of the tile. Both names sit on the same line: the one Talk's icon sets.
#define LABEL_H 16 // gfx_text at scale 2
#define GAP     8
static int block_top(int ty)
{
    return ty + (TILE_H - (skin_icon_h() + GAP + LABEL_H)) / 2;
}
static int label_y(int ty)
{
    return block_top(ty) + skin_icon_h() + GAP;
}

static void icon_talk(int cx, int ty)
{
    // The avatar itself (the skin's icon), with its name below.
    skin_draw_icon(cx, block_top(ty) + skin_icon_h() / 2);
    gfx_text_center(cx, label_y(ty), 2, C_INK, -1, "Talk");
}

static void icon_photo(int cx, int ty)
{
    // A picture (a frame, a sun and two hills), in the middle of the space
    // above the name.
    const int cy = (ty + label_y(ty)) / 2 + 12;
    gfx_frame(cx - 30, cy - 38, 60, 46, 4, C_INK);
    gfx_circle(cx + 13, cy - 25, 6, C_BLUE);
    gfx_line(cx - 22, cy + 2, cx - 6, cy - 16, 5, C_INK);
    gfx_line(cx - 6, cy - 16, cx + 6, cy - 4, 5, C_INK);
    gfx_line(cx + 2, cy - 8, cx + 12, cy - 14, 5, C_INK);
    gfx_line(cx + 12, cy - 14, cx + 22, cy + 2, 5, C_INK);
    gfx_text_center(cx, label_y(ty), 2, C_INK, -1, "Photos");
}

// The gear for Settings, at the top right: eight teeth, a ring and a hole.
#define GEAR_X 290
#define GEAR_Y 30
static void icon_gear(uint16_t c)
{
    for (int i = 0; i < 8; i++) {
        const float a = i * 3.14159265f / 4;
        gfx_line(GEAR_X + (int)lroundf(10 * cosf(a)), GEAR_Y + (int)lroundf(10 * sinf(a)),
                 GEAR_X + (int)lroundf(16 * cosf(a)), GEAR_Y + (int)lroundf(16 * sinf(a)), 6, c);
    }
    gfx_circle(GEAR_X, GEAR_Y, 13, c);
    gfx_circle(GEAR_X, GEAR_Y, 5, C_BG);
}

static void (*const icons[APPS])(int, int) = {icon_talk, icon_photo};
// Two tiles: Talk, big, on the left; Photos on the right.
static const int tile_xs[APPS] = {8, 206}, tile_ws[APPS] = {190, 106};
static int tile_x(int i)
{
    return tile_xs[i];
}
static int tile_y(int i)
{
    (void)i;
    return TILE_Y;
}
#define TILE_W(i) tile_ws[i]

// The bottom line of the menu: time, Wi-Fi and battery.
static void menu_bar(void)
{
    char text[48];
    status_line(text, sizeof(text));
    status_t s;
    status_get(&s, false);
    gfx_rect(0, 208, GFX_W, 32, C_BG);
    // Red when the battery is low and there is no USB.
    gfx_text_center(GFX_W / 2, 216, 2, s.battery && s.percent < 15 && !s.usb ? C_RED : C_INK2, -1,
                    text);
}

// ---- the body: light, motion and battery ----

static int bright_now = 50; // what auto-brightness has set
static bool low_battery;    // under 10 % with no USB: saving power
static float last_g[3];     // the last accel reading
static bool have_g;
static int face_down_reads; // reads in a row with the screen facing down

// Auto-brightness: 10 % in the dark to 100 % in daylight, on a log scale
// (1 lux 17 %, 10 lux 36 %, 100 lux 60 %, 1000 lux 85 %).
static int brightness_for(float lux)
{
    const int b = (int)lroundf(10.0f + 25.0f * log10f(lux + 1.0f));
    return b < 10 ? 10 : b > 100 ? 100 : b;
}

static void apply_brightness(void)
{
    int b = settings.brightness ? settings.brightness : bright_now;
    if (low_battery && b > 30) {
        b = 30;
    }
    tr_lcd_brightness(b);
}

// One accel reading: true if the board moved since the last one.
static bool moved(float g[3])
{
    if (!sensors_accel(g)) {
        return false;
    }
    const float d = fabsf(g[0] - last_g[0]) + fabsf(g[1] - last_g[1]) + fabsf(g[2] - last_g[2]);
    const bool m = have_g && d > 0.15f;
    for (int i = 0; i < 3; i++) {
        last_g[i] = g[i];
    }
    have_g = true;
    return m;
}

// Every second with the screen on: the light; every 5 s: the battery.
static void body_slow(int64_t now)
{
    static int64_t light_at, battery_at;
    if (settings.brightness == 0 && now - light_at > 1000000) {
        light_at = now;
        const float lux = sensors_lux();
        if (lux >= 0) {
            const int target = brightness_for(lux);
            const int step = target - bright_now;
            bright_now += step > 10 ? 10 : step < -10 ? -10 : step; // no jumps
            apply_brightness();
        }
    }
    if (now - battery_at > 5000000) {
        battery_at = now;
        status_t s;
        status_get(&s, false);
        const bool low = s.battery && !s.usb && s.percent < 10;
        if (low != low_battery) {
            low_battery = low;
            ESP_LOGI(TAG, "battery %d%%: %s", s.percent, low ? "saving power" : "normal");
            if (low && !keep_awake) {
                const esp_pm_config_t lp = {
                    .max_freq_mhz = 80, .min_freq_mhz = 40, .light_sleep_enable = true};
                esp_pm_configure(&lp);
            } else if (!low) {
                settings_apply_power();
            }
            apply_brightness();
        }
    }
}

static void draw_tile(int i, bool pressed)
{
    const int x = tile_x(i), y = tile_y(i);
    gfx_rect(x, y, TILE_W(i), TILE_H, C_BG);
    icons[i](x + TILE_W(i) / 2, y);
    // Pressed: a blue frame (the skin's icon has its own background).
    gfx_frame(x, y, TILE_W(i), TILE_H, 3, pressed ? C_BLUE : C_BAND);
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
    icon_gear(C_INK2);
    menu_bar();
    gfx_flush_all();
}

static int menu_tile_at(int x, int y)
{
    for (size_t i = 0; i < APPS; i++) {
        if (ui_hit(x, y, tile_x(i), tile_y(i), TILE_W(i), TILE_H)) {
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

static void show(const app_t *app)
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
    bool down = false, screen_on = true, waking = false, pressed_gear = false;
    int x0 = 0, y0 = 0, x = 0, y = 0, pressed_tile = -1;
    int64_t bar_at = 0;
    touched_at = esp_timer_get_time();
    menu_draw();
    for (;;) {
        int tx, ty;
        bool now = tr_touch_read(&tx, &ty);
        if (!now && fake_frames == 0 && fakes && xQueueReceive(fakes, &fake, 0) == pdTRUE) {
            fake_frames = 6; // 120 ms down
        }
        if (!now && fake_frames > 0) {
            // Down at (x, y), then moving to (x2, y2) on the last frames.
            fake_frames--;
            now = fake_frames > 0;
            tx = fake_frames > 2 ? fake.x : fake.x2;
            ty = fake_frames > 2 ? fake.y : fake.y2;
        }
        if (now) {
            touched_at = esp_timer_get_time();
        }
        if (!screen_on) {
            float g[3];
            const bool picked_up = !now && moved(g) && g[2] > -0.6f; // moved, and not face down
            if (now || picked_up) { // wake up; a waking touch does nothing else
                tr_lcd_power(true);
                apply_brightness();
                gfx_flush_all(); // what was drawn while off was not sent
                screen_on = true;
                waking = now;
                down = now;
                touched_at = esp_timer_get_time();
                face_down_reads = 0;
                if (picked_up) {
                    ESP_LOGI(TAG, "picked up: screen on");
                }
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
                pressed_gear = !open_app && ui_hit(tx, ty, GEAR_X - 30, 0, 60, 60);
                if (pressed_gear) {
                    icon_gear(C_BLUE);
                    gfx_flush_rect(GEAR_X - 20, GEAR_Y - 20, 40, 40);
                } else if (!open_app && (pressed_tile = menu_tile_at(tx, ty)) >= 0) {
                    draw_tile(pressed_tile, true);
                    gfx_flush(tile_y(pressed_tile), TILE_H);
                }
            }
            x = tx;
            y = ty;
        } else if (down) { // finger up: a tap or a swipe
            const int dx = x - x0, dy = y - y0;
            const bool swipe = abs(dx) > 60 && abs(dx) > 2 * abs(dy);
            if (!open_app && pressed_gear) {
                pressed_gear = false;
                icon_gear(C_INK2);
                gfx_flush_rect(GEAR_X - 20, GEAR_Y - 20, 40, 40);
                if (!swipe && ui_hit(x, y, GEAR_X - 30, 0, 60, 60)) {
                    sound_click();
                    show(&app_settings);
                }
            } else if (!open_app) {
                if (pressed_tile >= 0) {
                    draw_tile(pressed_tile, false);
                    gfx_flush(tile_y(pressed_tile), TILE_H);
                    if (!swipe && menu_tile_at(x, y) == pressed_tile) {
                        sound_click();
                        show(apps[pressed_tile]);
                    }
                }
            } else if (!swipe && x0 < 64 && y0 < UI_HEADER_H) {
                sound_click();
                show(NULL);
            } else if (open_app->touch) {
                open_app->touch(swipe ? (dx < 0 ? UI_SWIPE_LEFT : UI_SWIPE_RIGHT) : UI_TAP, x0, y0);
            }
            pressed_tile = -1;
        }
        down = now;
        // The body, every 100 ms: moving it in the hand keeps the screen on;
        // face down for a second turns it off.
        static int64_t motion_at;
        const int64_t t_now = esp_timer_get_time();
        if (t_now - motion_at > 100000) {
            motion_at = t_now;
            float g[3];
            if (moved(g)) {
                touched_at = t_now;
            }
            face_down_reads = have_g && last_g[2] < -0.75f ? face_down_reads + 1 : 0;
            if (face_down_reads >= 10 && !keep_awake && !down) {
                ESP_LOGI(TAG, "face down: screen off");
                tr_lcd_power(false);
                screen_on = false;
                face_down_reads = 0;
                continue;
            }
            body_slow(t_now);
        }
        if (!down && !keep_awake &&
            esp_timer_get_time() - touched_at > UI_SCREEN_OFF_S * 1000000LL) {
            ESP_LOGI(TAG, "screen off");
            tr_lcd_power(false);
            screen_on = false;
            continue;
        }
        if (go_home) {
            go_home = false;
            show(NULL);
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

// POST /ui?tap=160,120 or ?swipe=left|right (token): a touch, as a finger.
static esp_err_t ui_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char q[40], v[16];
    fake_t f = {0};
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) {
        q[0] = 0;
    }
    if (httpd_query_key_value(q, "tap", v, sizeof(v)) == ESP_OK &&
        sscanf(v, "%d,%d", &f.x, &f.y) == 2) {
        f.x2 = f.x;
        f.y2 = f.y;
    } else if (httpd_query_key_value(q, "swipe", v, sizeof(v)) == ESP_OK) {
        const bool left = v[0] == 'l';
        f = (fake_t){left ? 250 : 70, 140, left ? 70 : 250, 140};
    } else {
        tr_ota_send_error(req, "400 Bad Request", "tap=x,y or swipe=left|right\n");
        return ESP_OK;
    }
    xQueueSend(fakes, &f, 0);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "ok\n");
}

// GET /screen.jpg (token): what the apps last drew (the canvas; the camera window
// and the photos go straight to the screen, so they may differ).
static esp_err_t screen_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK; // it has sent the 403 answer
    }
    uint8_t *jpg = NULL;
    size_t len = 0;
    if (!fmt2jpg((uint8_t *)gfx, GFX_W * GFX_H * 2, GFX_W, GFX_H, PIXFORMAT_RGB565, 85, &jpg,
                 &len)) {
        tr_ota_send_error(req, "500 Internal Server Error", "JPEG failed\n");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t err = httpd_resp_send(req, (const char *)jpg, len);
    free(jpg);
    return err;
}

esp_err_t ui_start(void)
{
    fakes = xQueueCreate(4, sizeof(fake_t));
    static const httpd_uri_t uris[] = {
        {.uri = "/ui", .method = HTTP_POST, .handler = ui_post},
        {.uri = "/screen.jpg", .method = HTTP_GET, .handler = screen_get},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        tr_ota_add_uri(&uris[i]);
    }
    esp_err_t err = gfx_init();
    if (err == ESP_OK) {
        err = tr_lcd_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no screen: %s", esp_err_to_name(err));
        return err;
    }
    const float lux = sensors_lux();
    bright_now = lux >= 0 ? brightness_for(lux) : 50;
    apply_brightness();
    // Its stack in internal RAM: the apps save settings to NVS from this
    // task, and a flash write turns the cache (and with it PSRAM) off. With
    // the stack in PSRAM, Status crashed on the first + or - (assert in
    // spi_flash_disable_interrupts_caches_and_other_cpu).
    return xTaskCreate(ui_task, "ui", 6144, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
