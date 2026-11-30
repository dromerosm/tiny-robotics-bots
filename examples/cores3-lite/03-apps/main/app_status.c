// Status and settings, in two pages; swipe to change.
//
// Status: the board's state at the top, refreshed every 2 s, and three
// settings at the bottom (kept in NVS): brightness (Auto, or 10 to 100 %),
// volume and low power.
//
// Sensors: a bubble level from the accelerometer, the light in lux, the
// distance (ToF4M on port A, if plugged in at boot), the compass (only if its
// self-test passes), the temperatures (BMI270 / chip) and the battery. The
// bubble moves on every pass of the ui task (about 45 times a second), the
// values twice a second.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "gfx.h"
#include "sensors.h"
#include "settings.h"
#include "sound.h"
#include "status.h"
#include "tr_board.h"
#include "ui.h"

#define INFO_Y  62
#define ROW_Y   152 // first settings row
#define ROW_H   29
#define BTN_W   44
#define MINUS_X 176
#define PLUS_X  270

// The Sensors page: the level on the left, the values on the right.
#define LEVEL_X 70
#define LEVEL_Y 148
#define LEVEL_R 58
#define VAL_X   140

static int64_t drawn_at, slow_at;
static int page; // 0 Status, 1 Sensors
static float chip_c = NAN;

static void dots(void)
{
    // Which page: two dots at the top right of the header.
    for (int i = 0; i < 2; i++) {
        gfx_circle(286 + i * 16, 28, 5, i == page ? C_BLUE : C_BG);
    }
}

// ---- the Status page ----

static void info(void)
{
    status_t s;
    status_get(&s, true);
    char line[40];
    gfx_rect(0, INFO_Y - 4, GFX_W, ROW_Y - INFO_Y, C_BG);
    if (s.battery) {
        snprintf(line, sizeof(line), "Battery %d%%  %d.%02d V", s.percent, s.mv / 1000,
                 s.mv % 1000 / 10);
    } else {
        snprintf(line, sizeof(line), "Battery: none");
    }
    gfx_text(8, INFO_Y, 2, s.battery && s.percent < 15 && !s.usb ? C_RED : C_INK, -1, line);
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
    if (settings.brightness) {
        snprintf(v, sizeof(v), "%d%%", settings.brightness);
    } else {
        snprintf(v, sizeof(v), "Auto");
    }
    row(0, "Brightness", v, false);
    snprintf(v, sizeof(v), "%d%%", settings.volume);
    row(1, "Volume", v, false);
    row(2, "Low power", settings.low_power ? "On" : "Off", true);
}

// ---- the Sensors page ----

// The accel, filtered a little so the bubble moves smoothly.
static float gf[3] = {0, 0, 1};
static bool g_ok;

static float tilt_deg(void)
{
    return atan2f(sqrtf(gf[0] * gf[0] + gf[1] * gf[1]), fabsf(gf[2])) * 57.29578f;
}

// The level. Its rings and lines never change, so they are drawn once
// (draw_level_static) and kept in lvl_bg. Each frame then only touches the
// place where the bubble was and where it is now: the background back from
// lvl_bg, the bubble on top, and that small rectangle to the screen (about
// 1 KB, not the 29 KB of the whole square). Measured: the whole square took
// 11.5 ms a frame (19 frames a second).
#define LVL_X0   (LEVEL_X - LEVEL_R - 2)
#define LVL_Y0   (LEVEL_Y - LEVEL_R - 2)
#define LVL_SIDE (2 * LEVEL_R + 5)
#define BUBBLE_R 10
static uint16_t *lvl_bg;
static int bub_x = -1, bub_y = -1; // where the bubble is drawn now (-1: nowhere)
static bool bub_green;

static void draw_level_static(void)
{
    gfx_rect(LVL_X0, LVL_Y0, LVL_SIDE, LVL_SIDE, C_BG);
    gfx_ring(LEVEL_X, LEVEL_Y, LEVEL_R, 3, C_INK2);
    gfx_ring(LEVEL_X, LEVEL_Y, 14, 2, C_BAND);
    gfx_rect(LEVEL_X - LEVEL_R + 4, LEVEL_Y, 2 * LEVEL_R - 8, 1, C_BAND);
    gfx_rect(LEVEL_X, LEVEL_Y - LEVEL_R + 4, 1, 2 * LEVEL_R - 8, C_BAND);
    if (!lvl_bg) {
        lvl_bg = heap_caps_malloc(LVL_SIDE * LVL_SIDE * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    }
    if (lvl_bg) {
        for (int j = 0; j < LVL_SIDE; j++) {
            memcpy(lvl_bg + j * LVL_SIDE, gfx + (LVL_Y0 + j) * GFX_W + LVL_X0,
                   LVL_SIDE * sizeof(uint16_t));
        }
    }
    bub_x = bub_y = -1;
    gfx_flush_rect(LVL_X0, LVL_Y0, LVL_SIDE, LVL_SIDE);
}

// The background back where the bubble was (a box of BUBBLE_R around x, y).
static void restore(int x, int y)
{
    if (!lvl_bg || x < 0) {
        return;
    }
    for (int j = y - BUBBLE_R; j <= y + BUBBLE_R; j++) {
        memcpy(gfx + j * GFX_W + x - BUBBLE_R,
               lvl_bg + (j - LVL_Y0) * LVL_SIDE + (x - BUBBLE_R - LVL_X0),
               (2 * BUBBLE_R + 1) * sizeof(uint16_t));
    }
}

static void draw_level(void)
{
    float g[3];
    g_ok = sensors_accel(g);
    if (!g_ok) {
        return;
    }
    for (int i = 0; i < 3; i++) {
        gf[i] += 0.4f * (g[i] - gf[i]);
    }
    // 10 degrees of tilt moves the bubble to the edge; it goes to the high
    // side, and turns green within 1 degree of flat.
    float dx = -gf[0] / 0.17f * (LEVEL_R - 12), dy = gf[1] / 0.17f * (LEVEL_R - 12);
    const float d = sqrtf(dx * dx + dy * dy);
    if (d > LEVEL_R - 12) {
        dx *= (LEVEL_R - 12) / d;
        dy *= (LEVEL_R - 12) / d;
    }
    const int x = LEVEL_X + (int)lroundf(dx), y = LEVEL_Y + (int)lroundf(dy);
    const bool green = tilt_deg() < 1.0f;
    if (x == bub_x && y == bub_y && green == bub_green) {
        return; // nothing moved
    }
    restore(bub_x, bub_y);
    gfx_circle(x, y, BUBBLE_R, green ? C_GREEN : C_BLUE);
    // Only the box that holds the old and the new bubble goes to the screen.
    const int ox = bub_x < 0 ? x : bub_x, oy = bub_y < 0 ? y : bub_y;
    const int x0 = (ox < x ? ox : x) - BUBBLE_R, y0 = (oy < y ? oy : y) - BUBBLE_R;
    const int x1 = (ox > x ? ox : x) + BUBBLE_R, y1 = (oy > y ? oy : y) + BUBBLE_R;
    gfx_flush_rect(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
    bub_x = x;
    bub_y = y;
    bub_green = green;
}

// The values, twice a second, in their own column.
static void draw_values(void)
{
    gfx_rect(VAL_X, UI_HEADER_H, GFX_W - VAL_X, GFX_H - UI_HEADER_H, C_BG);
    char line[32];
    int y = UI_HEADER_H + 10;
#define LINE(...)                                                                                  \
    do {                                                                                           \
        snprintf(line, sizeof(line), __VA_ARGS__);                                                 \
        gfx_text(VAL_X, y, 2, C_INK, -1, line);                                                    \
        y += 25;                                                                                   \
    } while (0)
    if (g_ok) {
        LINE("Tilt %.1f deg", tilt_deg());
    } else {
        LINE("Tilt: -");
    }
    const float lux = sensors_lux();
    if (lux >= 0) {
        LINE("Light %.0f lux", lux);
    } else {
        LINE("Light: -");
    }
    const int mm = sensors_distance();
    if (mm == SENSORS_NONE) {
        LINE("Distance: none");
    } else if (mm >= 0) {
        LINE("Distance %d mm", mm);
    } else {
        LINE("Distance: %s", mm == -2 ? "close" : "far");
    }
    float heading;
    if (sensors_heading(&heading)) {
        LINE("Compass %.0f deg", heading);
    } else {
        LINE("Compass: off");
    }
    const float t = sensors_imu_temp();
    LINE("Temp %.0f / %.0f C", isnan(t) ? 0.0f : t, isnan(chip_c) ? 0.0f : chip_c);
    tr_power_t p;
    if (tr_power_read(&p) == ESP_OK && p.battery) {
        LINE("Battery %d.%02d V", p.millivolts / 1000, p.millivolts % 1000 / 10);
    }
#undef LINE
    gfx_flush_rect(VAL_X, UI_HEADER_H, GFX_W - VAL_X, GFX_H - UI_HEADER_H);
}

static void sensors_page(void)
{
    gfx_rect(0, UI_HEADER_H, GFX_W, GFX_H - UI_HEADER_H, C_BG);
    draw_level_static();
    draw_level();
    draw_values();
}

// ---- the app ----

static void draw(void)
{
    gfx_fill(C_BG);
    ui_header(page ? "Sensors" : "Status");
    dots();
    if (page) {
        sensors_page();
    } else {
        info();
        rows();
    }
    gfx_flush_all();
    drawn_at = esp_timer_get_time();
}

static void enter(void)
{
    page = 0;
    draw();
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (page == 0 && now - drawn_at > 2000000) {
        drawn_at = now;
        info();
        gfx_flush(INFO_Y - 4, ROW_Y - INFO_Y);
    } else if (page == 1) {
        static int64_t level_at, values_at;
        if (now - level_at >= 15000) { // the bubble: on every pass of the ui task
            level_at = now;
            draw_level();
        }
        if (now - values_at >= 500000) { // the values: twice a second
            values_at = now;
            if (now - slow_at > 2000000) { // the chip temperature reads every sensor
                slow_at = now;
                status_t s;
                status_get(&s, true);
                chip_c = s.chip_c;
            }
            draw_values();
        }
    }
}

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static void touch(ui_event_t e, int x, int y)
{
    if (e == UI_SWIPE_LEFT || e == UI_SWIPE_RIGHT) {
        page = !page;
        sound_click();
        draw();
        return;
    }
    if (page != 0 || y < ROW_Y) {
        return;
    }
    const int i = (y - ROW_Y) / ROW_H;
    const int step = x >= PLUS_X ? 10 : x >= MINUS_X && x < MINUS_X + BTN_W ? -10 : 0;
    if (i == 0 && step) {
        // Auto (0) is below 10 %: - from 10 goes to Auto, + from Auto to 10.
        settings.brightness = settings.brightness == 0 ? (step > 0 ? 10 : 0)
                              : settings.brightness + step < 10
                                  ? 0
                                  : clamp(settings.brightness + step, 10, 100);
        if (settings.brightness) {
            tr_lcd_brightness(settings.brightness);
        }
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
