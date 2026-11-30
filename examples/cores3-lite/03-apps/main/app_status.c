// Status and settings: the board's state at the top, refreshed every 2 s,
// and three settings at the bottom (kept in NVS).
#include <math.h>
#include <stdio.h>
#include "esp_timer.h"
#include "gfx.h"
#include "settings.h"
#include "sound.h"
#include "status.h"
#include "tr_board.h"
#include "ui.h"

#define INFO_Y  62
#define ROW_Y   152 // first settings row
#define ROW_H   29
#define BTN_W   44
#define MINUS_X 186
#define PLUS_X  270

static int64_t drawn_at;

static void info(void)
{
    status_t s;
    status_get(&s);
    char line[40];
    gfx_rect(0, INFO_Y - 4, GFX_W, ROW_Y - INFO_Y, C_BG);
    if (s.battery) {
        snprintf(line, sizeof(line), "Battery %d%%  %d.%02d V", s.percent, s.mv / 1000,
                 s.mv % 1000 / 10);
    } else {
        snprintf(line, sizeof(line), "Battery: none");
    }
    gfx_text(8, INFO_Y, 2, C_INK, -1, line);
    snprintf(line, sizeof(line), "%s %s", s.usb ? "USB in," : "On battery,",
             s.charge ? s.charge : "");
    gfx_text(8, INFO_Y + 18, 2, C_INK2, -1, line);
    if (s.online) {
        snprintf(line, sizeof(line), "%.13s %d dBm", s.ssid, s.rssi);
    } else {
        snprintf(line, sizeof(line), "No Wi-Fi");
    }
    gfx_text(8, INFO_Y + 36, 2, C_INK, -1, line);
    gfx_text(8, INFO_Y + 54, 2, C_INK2, -1, s.online ? s.ip : "-");
    snprintf(line, sizeof(line), "Up %ldh%02ldm  %.0f C  %s", s.uptime_s / 3600,
             s.uptime_s / 60 % 60, isnan(s.chip_c) ? 0.0f : s.chip_c,
             s.clock_set ? s.time : "--:--");
    gfx_text(8, INFO_Y + 72, 2, C_INK2, -1, line);
    gfx_rect(0, ROW_Y - 4, GFX_W, 2, C_BAND);
}

static void row(int i, const char *name, const char *value, bool toggle)
{
    const int y = ROW_Y + i * ROW_H;
    gfx_rect(0, y, GFX_W, ROW_H, C_BG);
    gfx_text(8, y + 6, 2, C_INK, -1, name);
    if (toggle) {
        ui_button(MINUS_X, y + 2, PLUS_X + BTN_W - MINUS_X, ROW_H - 4, value, false);
    } else {
        ui_button(MINUS_X, y + 2, BTN_W, ROW_H - 4, "-", false);
        gfx_text_center((MINUS_X + BTN_W + PLUS_X) / 2, y + 6, 2, C_INK, -1, value);
        ui_button(PLUS_X, y + 2, BTN_W, ROW_H - 4, "+", false);
    }
}

static void rows(void)
{
    char v[8];
    snprintf(v, sizeof(v), "%d%%", settings.brightness);
    row(0, "Brightness", v, false);
    snprintf(v, sizeof(v), "%d%%", settings.volume);
    row(1, "Volume", v, false);
    row(2, "Low power", settings.low_power ? "On" : "Off", true);
}

static void enter(void)
{
    gfx_fill(C_BG);
    ui_header("Status");
    info();
    rows();
    gfx_flush_all();
    drawn_at = esp_timer_get_time();
}

static void tick(void)
{
    if (esp_timer_get_time() - drawn_at > 2000000) {
        drawn_at = esp_timer_get_time();
        info();
        gfx_flush(INFO_Y - 4, ROW_Y - INFO_Y);
    }
}

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static void touch(ui_event_t e, int x, int y)
{
    if (e != UI_TAP || y < ROW_Y) {
        return;
    }
    const int i = (y - ROW_Y) / ROW_H;
    const int step = x >= PLUS_X ? 10 : x >= MINUS_X && x < MINUS_X + BTN_W ? -10 : 0;
    if (i == 0 && step) {
        settings.brightness = clamp(settings.brightness + step, 10, 100);
        tr_lcd_brightness(settings.brightness);
    } else if (i == 1 && step) {
        settings.volume = clamp(settings.volume + step, 0, 100);
    } else if (i == 2 && x >= MINUS_X) {
        settings.low_power = !settings.low_power;
        settings_apply_power();
    } else {
        return;
    }
    sound_click(); // at the new volume
    settings_save();
    rows();
    gfx_flush(ROW_Y, 3 * ROW_H);
}

const app_t app_status = {.name = "status", .enter = enter, .tick = tick, .touch = touch};
