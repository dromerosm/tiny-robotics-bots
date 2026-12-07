// ui: the lab network on the screen. See ui.h.
//
// Top: the security profile, colored by how strong it is. Left: name,
// password and address. Right: a QR code to join from a phone. Middle: the
// clients, then the last events. Bottom: < and > pick another profile, and
// Apply switches to it (clients on the old network drop off).
#include "ui.h"

#include <stdio.h>
#include <string.h>
#include "ap.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "qrcode.h"
#include "tr_board.h"

static const char *TAG = "ui";

#define BG      TR_LCD_RGB(18, 20, 24)
#define FG      TR_LCD_RGB(235, 235, 235)
#define DIM     TR_LCD_RGB(140, 145, 150)
#define BUTTON  TR_LCD_RGB(55, 60, 68)
#define PENDING TR_LCD_RGB(250, 200, 60)

#define QR_X    196
#define QR_Y    32
#define QR_SIZE 120
#define LIST_Y  156
#define LIST_N  5
#define BAR_Y   206

static uint16_t profile_color(const char *key)
{
    if (strcmp(key, "open") == 0) {
        return TR_LCD_RGB(190, 40, 40);
    }
    if (strcmp(key, "wpa") == 0 || strcmp(key, "wpa-wpa2") == 0) {
        return TR_LCD_RGB(200, 110, 20);
    }
    if (strncmp(key, "wpa3", 4) == 0 || strcmp(key, "owe") == 0) {
        return TR_LCD_RGB(30, 130, 70);
    }
    return TR_LCD_RGB(30, 90, 170); // WPA2 and the mixed modes
}

// Text that fits: scale 2 if it fits in w pixels, else scale 1 (cut).
static void fit_text(int x, int y, int w, uint16_t fg, const char *text)
{
    const int scale = (int)strlen(text) * 12 <= w ? 2 : 1;
    tr_lcd_fill_rect(x, y, w, 16, BG);
    tr_lcd_text(x, scale == 2 ? y : y + 4, scale, fg, BG, text);
}

// The QR library draws through a callback with no context of its own.
static void draw_qr(esp_qrcode_handle_t qr)
{
    const int size = esp_qrcode_get_size(qr);
    const int px = QR_SIZE / (size + 2); // a quiet zone of one module each side
    const int x0 = QR_X + (QR_SIZE - px * size) / 2;
    const int y0 = QR_Y + (QR_SIZE - px * size) / 2;
    tr_lcd_fill_rect(QR_X, QR_Y, QR_SIZE, QR_SIZE, TR_LCD_WHITE);
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            if (esp_qrcode_get_module(qr, x, y)) {
                tr_lcd_fill_rect(x0 + x * px, y0 + y * px, px, px, TR_LCD_BLACK);
            }
        }
    }
}

// Characters that a Wi-Fi QR code must escape: \ ; , : "
static void qr_escape(char *out, size_t size, const char *in)
{
    size_t n = 0;
    for (; *in && n + 2 < size; in++) {
        if (strchr("\\;,:\"", *in)) {
            out[n++] = '\\';
        }
        out[n++] = *in;
    }
    out[n] = 0;
}

// The smallest QR version that holds len bytes at the low error level, so
// the modules are as big as they can be (the library always uses the
// largest version it is allowed).
static int qr_version(size_t len)
{
    static const int bytes[] = {0, 17, 32, 53, 78, 106, 134, 154, 192, 230, 271};
    for (int v = 2; v <= 10; v++) {
        if ((int)len <= bytes[v]) {
            return v;
        }
    }
    return 10;
}

static void draw_settings(const ap_settings_t *s, int pending)
{
    const ap_profile_t *p = ap_profile(pending);
    const bool changed = pending != s->profile;
    char line[48];

    tr_lcd_fill_rect(0, 0, TR_LCD_W, 28, profile_color(p->key));
    tr_lcd_text(8, 6, 2, changed ? PENDING : TR_LCD_WHITE, profile_color(p->key), p->label);
    snprintf(line, sizeof(line), "ch %d", ap_channel());
    tr_lcd_text(TR_LCD_W - 8 - (int)strlen(line) * 6, 10, 1, TR_LCD_WHITE, profile_color(p->key),
                line);

    tr_lcd_fill_rect(0, 28, QR_X, LIST_Y - 28, BG);
    tr_lcd_text(8, 34, 1, DIM, BG, s->hidden ? "NETWORK (HIDDEN)" : "NETWORK");
    fit_text(8, 44, QR_X - 12, FG, s->ssid);
    tr_lcd_text(8, 68, 1, DIM, BG, "PASSWORD");
    const ap_profile_t *cur = ap_profile(s->profile);
    fit_text(8, 78, QR_X - 12, FG, cur->password ? s->password : "none");
    tr_lcd_text(8, 102, 1, DIM, BG, "ADDRESS");
    const uint32_t ip = ap_ip();
    snprintf(line, sizeof(line), IPSTR, IP2STR((esp_ip4_addr_t *)&ip));
    fit_text(8, 112, QR_X - 12, FG, line);
    if (changed) {
        tr_lcd_text(8, 136, 1, PENDING, BG, "Tap Apply to switch");
    }

    // WIFI:T:<WPA|SAE|nopass>;S:<ssid>;P:<password>;H:true;;
    char ssid[70], pass[130], text[240];
    qr_escape(ssid, sizeof(ssid), s->ssid);
    qr_escape(pass, sizeof(pass), s->password);
    const char *type = !cur->password                      ? "nopass"
                       : strncmp(cur->key, "wpa3", 4) == 0 ? "SAE"
                                                           : "WPA";
    snprintf(text, sizeof(text), "WIFI:T:%s;S:%s;%s%s%s%s;", type, ssid, cur->password ? "P:" : "",
             cur->password ? pass : "", cur->password ? ";" : "", s->hidden ? "H:true;" : "");
    esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
    cfg.display_func = draw_qr;
    cfg.max_qrcode_version = qr_version(strlen(text));
    cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
    if (esp_qrcode_generate(&cfg, text) != ESP_OK) {
        tr_lcd_fill_rect(QR_X, QR_Y, QR_SIZE, QR_SIZE, BG);
    }
}

// Clients first, then the newest events, one line each.
static void draw_list(const ap_settings_t *s)
{
    ap_client_t c[AP_MAX_CLIENTS];
    const int count = ap_clients(c, AP_MAX_CLIENTS);
    char line[64];
    tr_lcd_fill_rect(0, LIST_Y, TR_LCD_W, BAR_Y - LIST_Y, BG);
    snprintf(line, sizeof(line), "CLIENTS %d/%d", count, s->max_clients);
    tr_lcd_text(8, LIST_Y, 1, DIM, BG, line);
    int row = 0;
    for (int i = 0; i < count && row < LIST_N - 1; i++, row++) {
        snprintf(line, sizeof(line), MACSTR " %4d .%lu %s", MAC2STR(c[i].mac), c[i].rssi,
                 (unsigned long)(c[i].ip >> 24), c[i].name);
        tr_lcd_text(8, LIST_Y + 10 + row * 9, 1, FG, BG, line);
    }
    char events[LIST_N][AP_EVENT_LEN];
    const int want = LIST_N - 1 - row;
    const int n = ap_events(events, want > 0 ? want : 0);
    for (int i = n - 1; i >= 0; i--, row++) {
        tr_lcd_text(8, LIST_Y + 10 + row * 9, 1, DIM, BG, events[i]);
    }
}

static void draw_bar(bool changed)
{
    tr_lcd_fill_rect(0, BAR_Y, TR_LCD_W, TR_LCD_H - BAR_Y, BG);
    tr_lcd_fill_rect(4, BAR_Y + 2, 98, 30, BUTTON);
    tr_lcd_text(4 + 43, BAR_Y + 9, 2, FG, BUTTON, "<");
    const uint16_t apply = changed ? PENDING : BUTTON;
    tr_lcd_fill_rect(111, BAR_Y + 2, 98, 30, apply);
    tr_lcd_text(111 + 19, BAR_Y + 9, 2, changed ? TR_LCD_BLACK : DIM, apply, "Apply");
    tr_lcd_fill_rect(218, BAR_Y + 2, 98, 30, BUTTON);
    tr_lcd_text(218 + 43, BAR_Y + 9, 2, FG, BUTTON, ">");
}

// The screen turns off after a minute without a touch, to save it and the
// battery. A touch on the dark screen only wakes it: it does not press a
// button that the user cannot see.
#define ON_MS 60000

static void ui_task(void *arg)
{
    ap_settings_t s;
    ap_get(&s);
    int pending = s.profile;
    uint32_t seen = ap_version() - 1;
    int drawn_pending = -1;
    TickType_t last_list = 0;
    bool was_down = false;
    bool lit = true;
    TickType_t last_touch = xTaskGetTickCount();
    tr_lcd_fill(BG);
    for (;;) {
        int x, y;
        const bool down = tr_touch_read(&x, &y);
        const bool press = down && !was_down;
        if (down) {
            last_touch = xTaskGetTickCount();
        }
        if (press && !lit) {
            tr_lcd_power(true);
            lit = true;
            seen = ap_version() - 1; // draw it all again: it may have changed
            was_down = down;
            continue; // this touch only woke the screen
        }
        if (lit && xTaskGetTickCount() - last_touch > pdMS_TO_TICKS(ON_MS)) {
            tr_lcd_power(false);
            lit = false;
        }
        if (!lit) {
            was_down = down;
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (press && y >= BAR_Y - 10) {
            const int n = ap_profile_count();
            if (x < 107) {
                pending = (pending + n - 1) % n;
            } else if (x >= 213) {
                pending = (pending + 1) % n;
            } else if (pending != s.profile) {
                ap_settings_t next = s;
                next.profile = pending;
                const char *problem = ap_apply(&next);
                if (problem) {
                    ESP_LOGW(TAG, "apply: %s", problem);
                    pending = s.profile;
                }
            }
        }
        was_down = down;

        const uint32_t v = ap_version();
        if (v != seen || pending != drawn_pending) {
            seen = v;
            ap_get(&s);
            draw_settings(&s, pending);
            draw_bar(pending != s.profile);
            draw_list(&s);
            drawn_pending = pending;
            last_list = xTaskGetTickCount();
        } else if (xTaskGetTickCount() - last_list > pdMS_TO_TICKS(3000)) {
            draw_list(&s); // the signal of each client changes
            last_list = xTaskGetTickCount();
        }
        vTaskDelay(pdMS_TO_TICKS(40));
    }
}

esp_err_t ui_start(void)
{
    if (tr_lcd_init() != ESP_OK) {
        ESP_LOGW(TAG, "no screen");
        return ESP_OK;
    }
    tr_lcd_brightness(60);
    // The QR library logs the text it encodes, password included, and GET
    // /log is open on the home network.
    esp_log_level_set("QRCODE", ESP_LOG_WARN);
    // Settings and the QR code use about 1 KB of stack each.
    return xTaskCreate(ui_task, "ui", 6144, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_FAIL;
}
