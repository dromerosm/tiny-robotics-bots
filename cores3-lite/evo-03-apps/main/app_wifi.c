// Wi-Fi scan: the networks around, strongest first. The scan runs in its own
// task (it takes about 2.5 s), so the screen does not stop. Tap Scan again.
#include <stdio.h>
#include <string.h>
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gfx.h"
#include "sound.h"
#include "ui.h"

#define ROWS   8
#define LIST_Y 62
#define ROW_H  22
#define SCAN_X 238
#define SCAN_W 76

static wifi_ap_record_t aps[ROWS];
static volatile int found = -1; // -1: scanning, -2: failed
static volatile bool busy, fresh;
static esp_err_t scan_err;

static void scan_task(void *arg)
{
    uint16_t n = ROWS;
    scan_err = esp_wifi_scan_start(NULL, true); // all channels, blocks until done
    if (scan_err == ESP_OK) {
        esp_wifi_scan_get_ap_records(&n, aps); // sorted by signal
        found = n;
    } else {
        found = -2;
    }
    fresh = true;
    busy = false;
    vTaskDelete(NULL);
}

static void start_scan(void)
{
    if (busy) {
        return;
    }
    busy = true;
    found = -1;
    fresh = true;
    if (xTaskCreate(scan_task, "scan", 4096, NULL, 2, NULL) != pdPASS) {
        busy = false;
        found = -2;
    }
}

static void bars(int x, int y, int rssi)
{
    const int level = rssi > -55 ? 4 : rssi > -67 ? 3 : rssi > -75 ? 2 : rssi > -85 ? 1 : 0;
    for (int b = 0; b < 4; b++) {
        const int h = 4 + b * 4;
        gfx_rect(x + b * 7, y + 16 - h, 5, h, b < level ? C_BLUE : C_BAND);
    }
}

static void lock(int x, int y)
{
    gfx_arc(x + 5, y + 7, 5, 2, 0, 180, C_INK2);
    gfx_rect(x, y + 7, 11, 9, C_INK2);
}

static void list(void)
{
    gfx_rect(0, UI_HEADER_H, GFX_W, GFX_H - UI_HEADER_H, C_BG);
    if (found == -1) {
        gfx_text_center(GFX_W / 2, 130, 2, C_INK2, -1, "Scanning...");
        return;
    }
    if (found == -2) {
        char t[40];
        snprintf(t, sizeof(t), "Scan failed: %s", esp_err_to_name(scan_err));
        gfx_text_center(GFX_W / 2, 130, 1, C_RED, -1, t);
        return;
    }
    if (found == 0) {
        gfx_text_center(GFX_W / 2, 130, 2, C_INK2, -1, "No networks");
        return;
    }
    for (int i = 0; i < found; i++) {
        const int y = LIST_Y + i * ROW_H;
        char ssid[16], ch[8];
        snprintf(ssid, sizeof(ssid), "%.15s",
                 aps[i].ssid[0] ? (const char *)aps[i].ssid : "(hidden)");
        snprintf(ch, sizeof(ch), "ch%d", aps[i].primary);
        gfx_text(6, y + 2, 2, C_INK, -1, ssid);
        gfx_text(196, y + 6, 1, C_INK2, -1, ch);
        bars(228, y, aps[i].rssi);
        if (aps[i].authmode != WIFI_AUTH_OPEN) {
            lock(262, y + 1);
        }
        char db[8];
        snprintf(db, sizeof(db), "%d", aps[i].rssi);
        gfx_text(280, y + 6, 1, C_INK2, -1, db);
    }
}

static void header(void)
{
    ui_header("Wi-Fi");
    ui_button(SCAN_X, 10, SCAN_W, 36, busy ? "..." : "Scan", busy);
}

static void enter(void)
{
    gfx_fill(C_BG);
    start_scan();
    header();
    list();
    gfx_flush_all();
}

static void tick(void)
{
    if (fresh) {
        fresh = false;
        header();
        list();
        gfx_flush_all();
    }
}

static void touch(ui_event_t e, int x, int y)
{
    if (e == UI_TAP && ui_hit(x, y, SCAN_X, 0, SCAN_W + 6, UI_HEADER_H) && !busy) {
        sound_click();
        start_scan();
    }
}

const app_t app_wifi = {.name = "wifi", .enter = enter, .tick = tick, .touch = touch};
