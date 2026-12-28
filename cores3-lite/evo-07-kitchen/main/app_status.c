// Status and settings, in two pages; swipe up or down to change.
//
// Status: the board's state at the top, refreshed every 2 s, and three
// settings at the bottom (kept in NVS): brightness (Auto, or 10 to 100 %),
// volume and low power.
//
// Sensors: a bubble level from the accelerometer (lying flat or standing),
// pitch, roll, and pan from the gyroscope (tap the level to zero it), the
// light in lux, the proximity sensor (how near something is to the camera
// side, 0 to 2047), the temperatures (BMI270 / chip) and the battery. The
// bubble moves on every pass of the ui task (about 45 times a second), the
// values twice a second.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "gfx.h"
#include "sensors.h"
#include "power.h"
#include "settings.h"
#include "sound.h"
#include "status.h"
#include "tr_board.h"
#include "ui.h"

#define INFO_Y  64
#define ROW_Y   152 // first settings row
#define ROW_H   29
#define BTN_W   44
#define MINUS_X 172
#define PLUS_X  264

// The Sensors page: the level on the left, the values on the right.
#define LEVEL_X 70
#define LEVEL_Y 148
#define LEVEL_R 58
#define VAL_X   140

// The power icon on the Status page's header, and its confirm screen.
#define OFF_X 250
#define OFF_Y 28

static int64_t drawn_at, slow_at, confirm_at; // confirm_at: 0 when not asking
static int page;                              // 0 Status, 1 Sensors
static float chip_c = NAN;

static void dots(void)
{
    // Which page: two dots at the top right of the header.
    for (int i = 0; i < 2; i++) {
        gfx_circle(286 + i * 16, 28, 4, i == page ? C_BLUE : C_INK2);
    }
}

// ---- the Status page ----

static void power_icon(void)
{
    gfx_arc(OFF_X, OFF_Y, 11, 3, 125, 360, C_INK2); // a ring open at the top
    gfx_arc(OFF_X, OFF_Y, 11, 3, 0, 55, C_INK2);
    gfx_rect(OFF_X - 1, OFF_Y - 14, 3, 13, C_INK2);
}

// "Turn off?" with Cancel and Off. No answer in 5 s: Cancel.
static void confirm(void)
{
    gfx_rect(0, UI_HEADER_H, GFX_W, GFX_H - UI_HEADER_H, C_BG);
    gfx_text_center(GFX_W / 2, 84, 4, C_INK, -1, "Turn off?");
    gfx_text_center(GFX_W / 2, 124, 2, C_INK2, -1, "The power button turns it on");
    ui_button(20, 168, 130, 48, "Cancel", false);
    gfx_rrect(170, 168, 130, 48, 8, C_RED);
    gfx_text_center(235, 168 + 16, 2, C_WHITE, -1, "Off");
    gfx_flush(UI_HEADER_H, GFX_H - UI_HEADER_H);
}

// One line of the Status page: what it is on the left, in grey, and its value
// on the right.
static void info_line(int i, const char *name, uint16_t color, const char *value)
{
    const int y = INFO_Y + i * 21;
    gfx_text(12, y, 2, C_INK2, -1, name);
    gfx_text(GFX_W - 12 - gfx_text_width(2, value), y, 2, color, -1, value);
}

static void info(void)
{
    status_t s;
    status_get(&s, true);
    char line[40];
    gfx_rect(0, INFO_Y - 4, GFX_W, ROW_Y - INFO_Y, C_BG);
    if (s.battery) {
        snprintf(line, sizeof(line), "%d%%  %s%s", s.percent, s.usb ? "USB, " : "",
                 s.charge ? s.charge : "");
    } else {
        snprintf(line, sizeof(line), "none");
    }
    info_line(0, "Battery", s.battery && s.percent < 15 && !s.usb ? C_RED : C_INK, line);
    if (s.online) {
        snprintf(line, sizeof(line), "%.13s  %d dBm", s.ssid, s.rssi);
    } else {
        snprintf(line, sizeof(line), "not connected");
    }
    info_line(1, "Wi-Fi", s.online ? C_INK : C_RED, line);
    info_line(2, "Address", C_INK, s.online ? s.ip : "-");
    snprintf(line, sizeof(line), "%ldh%02ldm  %.0f C", s.uptime_s / 3600, s.uptime_s / 60 % 60,
             isnan(s.chip_c) ? 0.0f : s.chip_c);
    info_line(3, "On for", C_INK, line);
    gfx_rect(12, ROW_Y - 5, GFX_W - 24, 1, C_BAND);
}

static void row(int i, const char *name, const char *value, bool toggle)
{
    const int y = ROW_Y + i * ROW_H;
    gfx_rect(0, y, GFX_W, ROW_H, C_BG);
    gfx_text(12, y + 6, 2, C_INK2, -1, name);
    if (toggle) {
        // Blue when it is on.
        const int w = PLUS_X + BTN_W - MINUS_X;
        gfx_rrect(MINUS_X, y + 2, w, ROW_H - 4, 8, value[1] == 'n' ? C_BLUE : C_BAND);
        gfx_text_center(MINUS_X + w / 2, y + 6, 2, C_WHITE, -1, value);
    } else {
        // Minus and plus as bars: in Inter they are too thin for a button.
        const int cy = y + ROW_H / 2;
        gfx_rrect(MINUS_X, y + 2, BTN_W, ROW_H - 4, 8, C_BAND);
        gfx_line(MINUS_X + BTN_W / 2 - 6, cy, MINUS_X + BTN_W / 2 + 6, cy, 3, C_INK);
        gfx_text_center((MINUS_X + BTN_W + PLUS_X) / 2, y + 6, 2, C_INK, -1, value);
        gfx_rrect(PLUS_X, y + 2, BTN_W, ROW_H - 4, 8, C_BAND);
        gfx_line(PLUS_X + BTN_W / 2 - 6, cy, PLUS_X + BTN_W / 2 + 6, cy, 3, C_INK);
        gfx_line(PLUS_X + BTN_W / 2, cy - 6, PLUS_X + BTN_W / 2, cy + 6, 3, C_INK);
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

// The axis gravity is on (0 x, 1 y, 2 z): z when the board lies flat, y
// when it stands on its stand. The bubble moves with the other two, so the
// level works in both positions.
static int down_axis(void)
{
    const float ax = fabsf(gf[0]), ay = fabsf(gf[1]), az = fabsf(gf[2]);
    return az >= ax && az >= ay ? 2 : ay >= ax ? 1 : 0;
}

// How far from level, in degrees, in the position it is in.
static float tilt_deg(void)
{
    const int d = down_axis(), u = d == 0 ? 1 : 0, v = d == 2 ? 1 : 2;
    return atan2f(sqrtf(gf[u] * gf[u] + gf[v] * gf[v]), fabsf(gf[d])) * 57.29578f;
}

// Pan: the turn around the vertical, from the gyroscope (the accelerometer
// cannot see it: gravity does not change). Relative to when the page opened
// or the level was tapped. The gyro's bias is learnt while the board is still,
// so the angle drifts little.
static float pan_deg, bias[3];
static bool bias_ok;
static int64_t gyro_at;

static void pan_update(void)
{
    float w[3];
    const int64_t now = esp_timer_get_time();
    if (!sensors_gyro(w)) {
        return;
    }
    const float dt = gyro_at ? (now - gyro_at) / 1e6f : 0;
    gyro_at = now;
    if (!bias_ok) {
        for (int i = 0; i < 3; i++) {
            bias[i] = w[i];
        }
        bias_ok = true;
        return;
    }
    const float still = fabsf(w[0] - bias[0]) + fabsf(w[1] - bias[1]) + fabsf(w[2] - bias[2]);
    if (still < 3.0f) { // still: learn the bias slowly
        for (int i = 0; i < 3; i++) {
            bias[i] += 0.02f * (w[i] - bias[i]);
        }
    }
    // The rate around gravity: the gyro along the unit vector of the accel.
    const float n = sqrtf(gf[0] * gf[0] + gf[1] * gf[1] + gf[2] * gf[2]);
    if (n < 0.5f || dt > 0.2f) {
        return;
    }
    const float rate =
        ((w[0] - bias[0]) * gf[0] + (w[1] - bias[1]) * gf[1] + (w[2] - bias[2]) * gf[2]) / n;
    if (fabsf(rate) > 0.5f) { // below that, it is noise
        pan_deg += rate * dt;
    }
    pan_deg = fmodf(pan_deg + 540.0f, 360.0f) - 180.0f; // -180 to 180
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
    pan_update();
    // 10 degrees of tilt moves the bubble to the edge; it goes to the high
    // side, and turns green within 1 degree of level. It moves with the two
    // axes gravity is not on.
    const int dn = down_axis(), u = dn == 0 ? 1 : 0, v = dn == 2 ? 1 : 2;
    const float sg = gf[dn] < 0 ? -1.0f : 1.0f;
    float dx = -sg * gf[u] / 0.17f * (LEVEL_R - 12), dy = sg * gf[v] / 0.17f * (LEVEL_R - 12);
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
    int y = UI_HEADER_H + 6;
#define LINE(...)                                                                                  \
    do {                                                                                           \
        snprintf(line, sizeof(line), __VA_ARGS__);                                                 \
        gfx_text(VAL_X, y, 2, C_INK, -1, line);                                                    \
        y += 22;                                                                                   \
    } while (0)
    if (g_ok) {
        // Pitch: nose up or down; roll: side to side (0 and 0 lying flat).
        const float pitch = atan2f(-gf[0], sqrtf(gf[1] * gf[1] + gf[2] * gf[2])) * 57.29578f;
        const float roll = atan2f(gf[1], gf[2]) * 57.29578f;
        LINE("Pitch %+.1f deg", pitch);
        LINE("Roll %+.1f deg", roll);
    } else {
        LINE("Pitch: -");
        LINE("Roll: -");
    }
    LINE("Pan %+.0f deg", pan_deg);
    const float lux = sensors_lux();
    if (lux >= 0) {
        LINE("Light %.0f lux", lux);
    } else {
        LINE("Light: -");
    }
    const int prox = sensors_proximity();
    if (prox >= 0) {
        LINE("Proximity %d", prox);
    } else {
        LINE("Proximity: %s", prox == -2 ? "bright" : "-");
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
    if (!page) {
        power_icon();
    }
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
    if (confirm_at) {
        if (now - confirm_at > 5000000) {
            confirm_at = 0;
            draw();
        }
        return;
    }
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
    if (confirm_at) {
        confirm_at = 0;
        if (e == UI_TAP && ui_hit(x, y, 170, 168, 130, 48)) {
            power_off();
        }
        sound_click();
        draw(); // Cancel, or a tap anywhere else
        return;
    }
    if (page == 0 && e == UI_TAP && ui_hit(x, y, OFF_X - 22, 6, 44, 44)) {
        confirm_at = esp_timer_get_time();
        sound_click();
        confirm();
        return;
    }
    if (e == UI_SWIPE_UP || e == UI_SWIPE_DOWN) {
        if (page == (e == UI_SWIPE_UP)) {
            return; // the last page, or the first
        }
        page = !page;
        pan_deg = 0;
        gyro_at = 0;
        sound_click();
        draw();
        return;
    }
    if (e != UI_TAP) {
        return; // a swipe to the side must not change a setting
    }
    if (page == 1) {
        if (x < VAL_X) { // tap the level: pan back to 0
            pan_deg = 0;
            sound_click();
        }
        return;
    }
    if (y < ROW_Y) {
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
