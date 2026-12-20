// ui: the screen and the touch. Two screens, with four buttons along the
// bottom:
//
//   START/STOP   a talk with video
//   CAM          send the camera or not, during a talk
//   FPS          frames per second to send: 1, 2, 4, 6, 8, 10
//   INFO/TALK    the talk screen (the state and the last words of each side)
//                or the info screen
//
// The info screen has pages (network, power, camera, audio, system): swipe
// left or right to change page, drag up or down to scroll one that is
// longer than the screen. Dots under the title tell the page.
//
// Everything is drawn on gfx's canvas in PSRAM, in Inter with antialiasing,
// and sent to the screen in one go. Lines wrap at their width in pixels.
#include "ui.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gfx.h"
#include "live.h"
#include "tr_board.h"
#include "video.h"

#define BG      GFX_RGB(16, 18, 28)
#define BAR     GFX_RGB(30, 60, 120)
#define WHITE   GFX_RGB(255, 255, 255)
#define DIM     GFX_RGB(150, 155, 170)
#define RED     GFX_RGB(240, 80, 70)
#define GREEN   GFX_RGB(70, 200, 110)
#define AMBER   GFX_RGB(240, 180, 60)
#define BTN     GFX_RGB(45, 50, 70)
#define BAR_H   24
#define BTN_Y   180
#define BTN_H   60
#define BTN_W   80
#define LEFT    6
#define TEXT_W  (GFX_W - 2 * LEFT)
#define AREA_Y  (BAR_H + 4) // the text area, between the title and the buttons
#define AREA_H  (BTN_Y - 4 - AREA_Y)
#define FPS_N   6
#define PAGES   5
#define SWIPE   40 // pixels sideways to change page
#define MAX_ROW 32 // wrapped lines on a page

static const int fps_steps[FPS_N] = {1, 2, 4, 6, 8, 10};
static const char *const page_names[PAGES] = {"Network", "Power", "Camera", "Audio", "System"};
static bool info;  // the info screen, not the talk screen
static int page;   // the info page
static int scroll; // pixels the page is scrolled down

// A page's text, wrapped: each row a piece of a line, with its color.
typedef struct {
    char text[96];
    uint16_t color;
    gfx_font_t font;
} row_t;

static row_t rows[MAX_ROW];
static int n_rows;

// Adds a line, wrapped at the text width.
static void add(uint16_t color, gfx_font_t font, const char *fmt, ...)
{
    char text[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    const char *p = text;
    do {
        if (n_rows == MAX_ROW) {
            return;
        }
        int n = gfx_fit(font, p, TEXT_W);
        if (n >= (int)sizeof(rows[0].text)) {
            n = sizeof(rows[0].text) - 1;
        }
        row_t *r = &rows[n_rows++];
        memcpy(r->text, p, n);
        r->text[n] = 0;
        r->color = color;
        r->font = font;
        p += n;
        while (*p == ' ') {
            p++;
        }
    } while (*p);
}

// Rows first..n_rows - 1 as a list from y (scrolled up by *off pixels) to
// the bottom of the text area, with a scroll bar when they do not fit.
// pinned: keep the end in view. Rows partly outside are drawn too: draw()
// then puts the title and the buttons over them, the caller what is above y.
static int list_max; // the largest scroll of the last list drawn

static void draw_list(int first, int y, int *off, bool pinned)
{
    const int lh = gfx_line_h(), h = AREA_Y + AREA_H - y;
    int max = (n_rows - first) * lh - h;
    max = max > 0 ? (max + lh - 1) / lh * lh : 0; // whole lines: the top line is never cut
    list_max = max;
    if (pinned || *off > max) {
        *off = max > 0 ? max : 0;
    }
    for (int i = first, ry = y - *off; i < n_rows; i++, ry += lh) {
        if (ry > BAR_H - lh && ry < BTN_Y) {
            gfx_text(LEFT, ry, GFX_W - LEFT, rows[i].font, rows[i].color, rows[i].text);
        }
    }
    if (max > 0) { // a scroll bar on the right
        const int bar_h = h * h / (h + max);
        gfx_rect(GFX_W - 3, y + (h - bar_h) * *off / max, 2, bar_h, DIM);
    }
}

static void button(int i, const char *label, uint16_t fg)
{
    const int x = i * BTN_W;
    gfx_rect(x + 2, BTN_Y, BTN_W - 4, BTN_H - 4, BTN);
    const int lh = gfx_line_h();
    gfx_text(x + (BTN_W - gfx_text_width(GFX_BOLD, label)) / 2, BTN_Y + (BTN_H - 4 - lh) / 2,
             x + BTN_W - 2, GFX_BOLD, fg, label);
}

static void draw_buttons(void)
{
    gfx_rect(0, BTN_Y - 4, GFX_W, GFX_H - BTN_Y + 4, BG);
    const live_state_t s = live_state();
    button(0, s == LIVE_OFF ? "START" : "STOP", s == LIVE_OFF ? GREEN : RED);
    button(1, live_camera_on() ? "CAM" : "NO CAM", live_camera_on() ? WHITE : DIM);
    char fps[12];
    snprintf(fps, sizeof(fps), "%d FPS", video_get_fps());
    button(2, fps, WHITE);
    button(3, info ? "TALK" : "INFO", AMBER);
}

static void draw_title(void)
{
    gfx_rect(0, 0, GFX_W, BAR_H, BAR);
    char t[48];
    if (info) {
        snprintf(t, sizeof(t), "Info: %s", page_names[page]);
    } else {
        snprintf(t, sizeof(t), "06-video · gpt-live-1.2");
    }
    gfx_text(LEFT, 1, GFX_W, GFX_BOLD, WHITE, t);
    if (info) { // a dot for each page, the current one white
        for (int i = 0; i < PAGES; i++) {
            const int x = GFX_W - 12 - (PAGES - 1 - i) * 12;
            gfx_rect(x, 9, 6, 6, i == page ? WHITE : DIM);
        }
    }
}

static bool talk_pinned = true; // the talk follows its newest words

static const char *trim(const char *t)
{
    while (*t == ' ') {
        t++;
    }
    return t;
}

// The state on the first line; under it the words of both sides, a list
// that follows the newest words, or stays where a drag up left it.
static void draw_talk(void)
{
    static const char *names[] = {"Off", "Connecting…", "Live", "Closing…"};
    static const uint16_t colors[] = {DIM, AMBER, GREEN, AMBER};
    const live_state_t s = live_state();
    const char *err = live_error();
    n_rows = 0;
    add(AMBER, GFX_TEXT, "You: %s", trim(live_heard()));
    add(GREEN, GFX_TEXT, "Bot: %s", trim(live_said()));
    const int lh = gfx_line_h();
    draw_list(0, AREA_Y + lh + 2, &scroll, talk_pinned);
    gfx_rect(0, BAR_H, GFX_W, lh + 6, BG); // the state over any row scrolled up
    n_rows = 0;
    if (err[0]) {
        add(RED, GFX_BOLD, "%s", err);
    } else {
        add(colors[s], GFX_BOLD, "%s%s", names[s],
            s == LIVE_TALKING && live_camera_on() ? ", camera on" : "");
    }
    gfx_text(LEFT, AREA_Y, GFX_W - LEFT, rows[0].font, rows[0].color, rows[0].text);
}

static const char *signal_word(int rssi)
{
    return rssi >= -55 ? "very good" : rssi >= -67 ? "good" : rssi >= -75 ? "fair" : "weak";
}

static void info_page(void)
{
    static tr_power_t power;
    static bool have_power, have_light;
    static int light, near;
    static int64_t read_at;
    const int64_t now = esp_timer_get_time();
    if (now - read_at > 2000000) { // the power chip and the light sensor every 2 s
        read_at = now;
        have_power = tr_power_read(&power) == ESP_OK;
        have_light = tr_light_read(&light, &near) == ESP_OK;
    }
    n_rows = 0;
    switch (page) {
        case 0: {
            wifi_ap_record_t ap;
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                add(WHITE, GFX_TEXT, "Wi-Fi: %d dBm (%s)", ap.rssi, signal_word(ap.rssi));
                add(DIM, GFX_TEXT, "Channel %d, %s", ap.primary,
                    ap.phy_11n   ? "802.11n"
                    : ap.phy_11g ? "802.11g"
                                 : "802.11b");
            } else {
                add(RED, GFX_TEXT, "Wi-Fi: not connected");
            }
            esp_netif_ip_info_t ip = {0};
            esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            if (sta && esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr) {
                add(WHITE, GFX_TEXT, "IP " IPSTR, IP2STR(&ip.ip));
                add(DIM, GFX_TEXT, "Gateway " IPSTR, IP2STR(&ip.gw));
            } else {
                add(DIM, GFX_TEXT, "No IP address");
            }
            add(DIM, GFX_TEXT, "Name: cores3-lite.local");
            break;
        }
        case 1:
            if (have_power && power.battery) {
                add(power.percent < 20 ? RED : WHITE, GFX_TEXT, "Battery %d %%, %d.%02d V",
                    power.percent, power.millivolts / 1000, power.millivolts % 1000 / 10);
                add(DIM, GFX_TEXT, "State: %s", power.state);
            } else if (have_power) {
                add(DIM, GFX_TEXT, "No battery");
            } else {
                add(RED, GFX_TEXT, "Power chip: no answer");
            }
            if (have_power) {
                add(power.usb ? GREEN : DIM, GFX_TEXT, "USB: %s",
                    power.usb ? "plugged in" : "not plugged in");
                if (power.usb_mv) {
                    add(DIM, GFX_TEXT, "USB %d.%02d V", power.usb_mv / 1000,
                        power.usb_mv % 1000 / 10);
                }
                add(DIM, GFX_TEXT, "System %d.%02d V", power.system_mv / 1000,
                    power.system_mv % 1000 / 10);
            }
            break;
        case 2:
            add(WHITE, GFX_TEXT, "Camera: %.1f frames/s", video_cam_fps());
            add(WHITE, GFX_TEXT, "Sent: %.1f of %d frames/s", video_sent_fps(), video_get_fps());
            add(DIM, GFX_TEXT, "Encoding: %d ms a frame", video_encode_ms());
            add(DIM, GFX_TEXT, "Sent as %d × %d H.264", VIDEO_W, VIDEO_H);
            if (have_light) {
                add(WHITE, GFX_TEXT, "Light: %d (raw), %s", light,
                    light < 10    ? "dark"
                    : light < 200 ? "dim"
                                  : "bright");
                add(DIM, GFX_TEXT, "Proximity: %d of 2047", near);
            } else {
                add(DIM, GFX_TEXT, "Light sensor: no answer");
            }
            break;
        case 3:
            add(WHITE, GFX_TEXT, "Microphone: %.0f %%", audio_mic_level() * 100);
            add(WHITE, GFX_TEXT, "Audio up: %d packets/s", live_audio_tx());
            add(WHITE, GFX_TEXT, "Audio down: %d packets/s", live_audio_rx());
            add(DIM, GFX_TEXT, "Opus, 20 ms frames, echo canceller on");
            break;
        default:
            add(WHITE, GFX_TEXT, "Internal RAM: %u KB free",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
            add(DIM, GFX_TEXT, "Lowest so far: %u KB",
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024);
            add(WHITE, GFX_TEXT, "PSRAM: %u KB free",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
            add(DIM, GFX_TEXT, "Up %lld min", (long long)(now / 60000000));
            break;
    }
    draw_list(0, AREA_Y, &scroll, false);
}

static void draw(void)
{
    gfx_rect(0, 0, GFX_W, BTN_Y, BG);
    info ? info_page() : draw_talk();
    draw_title(); // over any row scrolled out at the top
    draw_buttons();
    gfx_flush(0, GFX_H);
}

static void press(int x)
{
    switch (x / BTN_W) {
        case 0:
            live_state() == LIVE_OFF ? live_start() : live_stop();
            break;
        case 1:
            live_camera(!live_camera_on());
            break;
        case 2: {
            int i = 0;
            while (i < FPS_N && fps_steps[i] != video_get_fps()) {
                i++;
            }
            video_set_fps(fps_steps[(i + 1) % FPS_N]);
            break;
        }
        default:
            info = !info;
            scroll = 0;
            talk_pinned = true;
            break;
    }
}

static volatile int show = -2; // from ui_show(), for ui_task; -2 none

void ui_show(int p)
{
    show = p < 0 ? -1 : p % PAGES;
}

static void ui_task(void *arg)
{
    bool was_down = false, dragged = false;
    int x0 = 0, y0 = 0, scroll0 = 0, last_x = 0;
    int64_t drawn = 0;
    for (;;) {
        int x, y;
        const bool down = tr_touch_read(&x, &y);
        bool redraw = false;
        if (down && !was_down) {
            x0 = x;
            y0 = y;
            scroll0 = scroll;
            dragged = false;
        }
        if (down) {
            last_x = x;
            // A drag in the text area of the info screen scrolls the page.
            if (y0 < BTN_Y && y0 > BAR_H && abs(y - y0) > 8 && abs(y - y0) > abs(x - x0)) {
                dragged = true;
                scroll = scroll0 - (y - y0);
                if (scroll < 0) {
                    scroll = 0;
                }
                talk_pinned = false;
                redraw = true;
            }
        }
        if (!down && was_down) {
            const int dx = last_x - x0;
            if (dragged) { // to whole lines; back at the end, the talk follows again
                scroll = (scroll + gfx_line_h() / 2) / gfx_line_h() * gfx_line_h();
                talk_pinned = !info && scroll >= list_max;
                redraw = true;
            }
            if (y0 >= BTN_Y && abs(dx) < SWIPE) {
                press(x0);
                redraw = true;
            } else if (info && !dragged && y0 < BTN_Y && abs(dx) >= SWIPE) { // swipe: next page
                page = (page + (dx < 0 ? 1 : PAGES - 1)) % PAGES;
                scroll = 0;
                redraw = true;
            } else if (info && !dragged && y0 < BAR_H) { // a tap on the title: next page
                page = (page + 1) % PAGES;
                scroll = 0;
                redraw = true;
            }
        }
        if (show != -2) {
            info = show >= 0;
            page = info ? show : page;
            scroll = 0;
            talk_pinned = true;
            show = -2;
            redraw = true;
        }
        was_down = down;
        const int64_t now = esp_timer_get_time();
        if (redraw || now - drawn > 500000) { // the values every 0.5 s
            drawn = now;
            draw();
        }
        vTaskDelay(pdMS_TO_TICKS(down ? 20 : 50));
    }
}

esp_err_t ui_start(void)
{
    esp_err_t err = tr_lcd_init();
    if (err != ESP_OK) {
        return err; // no screen (the emulator): the board still works over Wi-Fi
    }
    err = gfx_init();
    if (err != ESP_OK) {
        return err;
    }
    tr_lcd_brightness(60);
    // Low priority, on core 0: drawing must not slow the AEC or the encoder
    // (core 1). Its stack in internal RAM, as 04-talk's (the screen's SPI).
    return xTaskCreatePinnedToCore(ui_task, "ui", 4096, NULL, 2, NULL, 0) == pdPASS
               ? ESP_OK
               : ESP_ERR_NO_MEM;
}

esp_err_t ui_screen_get(httpd_req_t *req)
{
    const uint16_t *c = gfx_canvas();
    if (!c) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no screen");
    }
    httpd_resp_set_type(req, "application/octet-stream");
    return httpd_resp_send(req, (const char *)c, GFX_W * GFX_H * 2);
}
