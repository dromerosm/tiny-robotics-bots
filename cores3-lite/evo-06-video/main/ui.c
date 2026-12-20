// ui: the screen and the touch. Two screens, with four buttons along the
// bottom:
//
//   START/STOP   a talk with video
//   CAM          send the camera or not, during a talk
//   FPS          frames per second to send: 1, 2, 4, 6, 8, 10
//   INFO/TALK    the talk screen (the state and the whole talk, to scroll)
//                or the info screen
//
// The info screen has pages (network, power, camera, audio, system): swipe
// left or right to change page, drag up or down to scroll one that is
// longer than the screen. Dots under the title tell the page. The System
// page has an Off button: it asks first, and Off turns the backlight off and
// then the AXP2101 cuts the power (as 03-apps and 04-talk do). Cancel, a
// tap anywhere else or 5 s with no answer keeps it on. The power button
// turns the board on again.
//
// With CAM on during a talk, the talk screen shows the last frame sent in a
// window at the top right (picture in picture), and the words wrap to its
// left.
//
// Low power (tr_sleep, set up in main.c): after 1 minute with no touch and
// no talk, the screen goes off with the rest. This task then waits, and a
// touch on the screen wakes the robot: that touch only wakes it, and the
// screen comes back as it was.
//
// Everything is drawn on gfx's canvas in PSRAM, in Inter with antialiasing,
// and sent to the screen in one go. Lines wrap at their width in pixels.
#include "ui.h"
#include "tr_ota.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#include "esp_app_desc.h"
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

#define BG       GFX_RGB(16, 18, 28)
#define BAR      GFX_RGB(30, 60, 120)
#define WHITE    GFX_RGB(255, 255, 255)
#define DIM      GFX_RGB(150, 155, 170)
#define RED      GFX_RGB(240, 80, 70)
#define GREEN    GFX_RGB(70, 200, 110)
#define AMBER    GFX_RGB(240, 180, 60)
#define BTN      GFX_RGB(45, 50, 70)
#define BAR_H    24
#define BTN_Y    180
#define BTN_H    60
#define BTN_W    80
#define LEFT     6
#define TEXT_W   (GFX_W - 2 * LEFT)
#define AREA_Y   (BAR_H + 4) // the text area, between the title and the buttons
#define AREA_H   (BTN_Y - 4 - AREA_Y)
#define FPS_N    6
#define PAGES    5
#define SWIPE    40    // pixels sideways to change page
#define MAX_ROW  1000  // wrapped lines: the whole talk (in PSRAM)
#define TALK_MAX 32768 // bytes of the talk, as live.c keeps
#define PIP_W    112   // the camera window: 160 x 120 at 0.7
#define PIP_H    84
#define PIP_X    (GFX_W - PIP_W - 4)

static const int fps_steps[FPS_N] = {1, 2, 4, 6, 8, 10};
static const char *const page_names[PAGES] = {"Network", "Power", "Camera", "Audio", "System"};
// The Off button on the System page, and the question it asks.
#define OFF_X 200
#define OFF_Y (BTN_Y - 4 - 40)
#define OFF_W 112
#define OFF_H 36
#define ASK_Y 110 // the Cancel and Off buttons of the question
#define ASK_H 50

static int64_t asking; // when the question opened; 0 when it is not open
static bool info;      // the info screen, not the talk screen
static int page;       // the info page
static int scroll;     // pixels the page is scrolled down

// A page's text, wrapped: each row a piece of a line, with its color.
typedef struct {
    char text[96];
    uint16_t color;
    gfx_font_t font;
} row_t;

static row_t *rows;         // MAX_ROW of them, in PSRAM
static uint16_t *pip;       // the camera window's pixels, in PSRAM
static int text_w = TEXT_W; // the width lines wrap at: less beside the camera
static char *talk, *turn;   // the talk, and one turn with its label, in PSRAM
static int n_rows;

// Adds a line, wrapped at the text width.
// Adds text wrapped at the text width. When the rows are full the oldest
// quarter goes, so the newest words always show.
static void wrap(uint16_t color, gfx_font_t font, const char *p)
{
    do {
        if (n_rows == MAX_ROW) {
            memmove(rows, rows + MAX_ROW / 4, (MAX_ROW - MAX_ROW / 4) * sizeof(row_t));
            n_rows -= MAX_ROW / 4;
        }
        int n = gfx_fit(font, p, text_w);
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

// Adds a line, wrapped.
static void add(uint16_t color, gfx_font_t font, const char *fmt, ...)
{
    char text[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    wrap(color, font, text);
}

// Rows first..n_rows - 1 as a list from y (scrolled up by *off pixels) to
// the bottom of the text area, with a scroll bar when they do not fit.
// pinned: keep the end in view. Rows partly outside are drawn too: draw()
// then puts the title and the buttons over them, the caller what is above y.
static int list_max; // the largest scroll of the last list drawn

// bottom: where the list ends (AREA_Y + AREA_H, or less to leave room for a
// button under it).
static void draw_list_to(int first, int y, int bottom, int *off, bool pinned)
{
    const int lh = gfx_line_h(), h = bottom - y;
    int max = (n_rows - first) * lh - h;
    max = max > 0 ? (max + lh - 1) / lh * lh : 0; // whole lines: the top line is never cut
    list_max = max;
    if (pinned || *off > max) {
        *off = max > 0 ? max : 0;
    }
    for (int i = first, ry = y - *off; i < n_rows; i++, ry += lh) {
        if (ry > BAR_H - lh && ry < bottom) {
            gfx_text(LEFT, ry, LEFT + text_w, rows[i].font, rows[i].color, rows[i].text);
        }
    }
    if (max > 0) { // a scroll bar on the right
        const int bar_h = h * h / (h + max);
        gfx_rect(LEFT + text_w + 3, y + (h - bar_h) * *off / max, 2, bar_h, DIM);
    }
}

static void draw_list(int first, int y, int *off, bool pinned)
{
    draw_list_to(first, y, AREA_Y + AREA_H, off, pinned);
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

// The state on the first line; under it the whole talk, turn by turn, a
// list that follows the newest words, or stays where a drag up left it.
static void draw_talk(void)
{
    static const char *names[] = {"Off", "Connecting…", "Live", "Closing…"};
    static const uint16_t colors[] = {DIM, AMBER, GREEN, AMBER};
    const live_state_t s = live_state();
    const char *err = live_error();
    // The camera window, when the camera goes out in a live talk.
    const bool show_pip = s == LIVE_TALKING && live_camera_on() && video_running() && pip &&
                          video_preview(pip, PIP_W, PIP_H);
    text_w = show_pip ? PIP_X - LEFT - 8 : TEXT_W;
    // The whole talk, turn by turn: each starts with '\x01' (you) or '\x02'.
    n_rows = 0;
    unsigned version;
    live_talk_copy(talk, TALK_MAX, &version);
    for (char *p = talk; *p;) {
        const bool you = *p == '\x01';
        char *end = ++p;
        while (*end && *end != '\x01' && *end != '\x02') {
            end++;
        }
        const char next = *end;
        *end = 0;
        snprintf(turn, TALK_MAX + 8, "%s %s", you ? "You:" : "Bot:", trim(p));
        wrap(you ? AMBER : GREEN, GFX_TEXT, turn);
        *end = next;
        p = end;
    }
    const int lh = gfx_line_h();
    draw_list(0, AREA_Y + lh + 2, &scroll, talk_pinned);
    gfx_rect(0, BAR_H, GFX_W, lh + 6, BG); // the state over any row scrolled up
    n_rows = 0;
    if (err[0]) {
        add(RED, GFX_BOLD, "%s", err);
    } else {
        add(colors[s], GFX_BOLD, "%s%s%s", names[s],
            s == LIVE_TALKING && live_camera_on() ? ", camera on" : "",
            live_standby() ? ", standby" : "");
    }
    gfx_text(LEFT, AREA_Y, LEFT + text_w, rows[0].font, rows[0].color, rows[0].text);
    if (show_pip) { // over the words, with a thin frame
        gfx_rect(PIP_X - 1, AREA_Y - 1, PIP_W + 2, PIP_H + 2, DIM);
        gfx_image(PIP_X, AREA_Y, PIP_W, PIP_H, pip);
    }
    text_w = TEXT_W;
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
        default: {
            // What a glance needs first: the firmware, the sleep and the time up.
            add(WHITE, GFX_TEXT, "Firmware %s", esp_app_get_description()->version);
            char sl[64];
            tr_sleep_status(sl, sizeof(sl));
            sl[strcspn(sl, "\n")] = 0;
            sl[0] = 'S'; // "sleep: awake, sleeps in 42 s" -> "Sleep: ..."
            add(DIM, GFX_TEXT, "%s", sl);
            add(DIM, GFX_TEXT, "Up %lld min", (long long)(now / 60000000));
            add(WHITE, GFX_TEXT, "Internal RAM: %u KB free",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
            add(DIM, GFX_TEXT, "Lowest so far: %u KB",
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024);
            add(WHITE, GFX_TEXT, "PSRAM: %u KB free",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
            break;
        }
    }
    if (page == PAGES - 1) { // the System page: its lines end above the Off button
        draw_list_to(0, AREA_Y, OFF_Y - 2, &scroll, false);
        gfx_rect(OFF_X, OFF_Y, OFF_W, OFF_H, RED);
        gfx_text(OFF_X + (OFF_W - gfx_text_width(GFX_BOLD, "Turn off")) / 2,
                 OFF_Y + (OFF_H - gfx_line_h()) / 2, OFF_X + OFF_W, GFX_BOLD, WHITE, "Turn off");
        return;
    }
    draw_list(0, AREA_Y, &scroll, false);
}

// "Turn off?" over the whole screen, with Cancel and Off.
static void draw_ask(void)
{
    gfx_rect(0, 0, GFX_W, GFX_H, BG);
    const int lh = gfx_line_h();
    gfx_text((GFX_W - gfx_text_width(GFX_BOLD, "Turn off?")) / 2, 40, GFX_W, GFX_BOLD, WHITE,
             "Turn off?");
    const char *note = "The power button turns it on again.";
    gfx_text((GFX_W - gfx_text_width(GFX_TEXT, note)) / 2, 40 + lh + 8, GFX_W, GFX_TEXT, DIM, note);
    gfx_rect(10, ASK_Y, 140, ASK_H, BTN);
    gfx_text(10 + (140 - gfx_text_width(GFX_BOLD, "Cancel")) / 2, ASK_Y + (ASK_H - lh) / 2, 150,
             GFX_BOLD, WHITE, "Cancel");
    gfx_rect(170, ASK_Y, 140, ASK_H, RED);
    gfx_text(170 + (140 - gfx_text_width(GFX_BOLD, "Off")) / 2, ASK_Y + (ASK_H - lh) / 2, 310,
             GFX_BOLD, WHITE, "Off");
    gfx_flush(0, GFX_H);
}

// Ends the talk (2 s at most), then the backlight, then the power: the
// AXP2101's REG 10 bit 0, as 04-talk's power_off().
static void power_off(void)
{
    if (live_state() != LIVE_OFF) {
        live_stop();
        for (int i = 0; i < 40 && live_state() != LIVE_OFF; i++) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    tr_lcd_brightness(0); // no flash while the rails go down
    uint8_t v = 0;
    if (tr_board_reg_read(0x34, 0x10, &v) == ESP_OK) {
        tr_board_reg_write(0x34, 0x10, v | 0x01);
    }
    for (;;) {
        vTaskDelay(portMAX_DELAY); // the power is gone in a moment
    }
}

static void draw(void)
{
    if (asking) {
        draw_ask();
        return;
    }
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

// What the talk screen shows, as one number: the screen is drawn again
// only when it changes (the info pages, with their live values, every 0.5 s).
static uint32_t talk_key(void)
{
    uint32_t h = 2166136261u; // FNV-1a
    const uint32_t v[] = {live_talk_version(), live_state(), live_standby(), live_camera_on(),
                          video_running()};
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        h = (h ^ v[i]) * 16777619u;
    }
    for (const char *e = live_error(); *e; e++) {
        h = (h ^ (uint8_t)*e) * 16777619u;
    }
    return h;
}

static void ui_task(void *arg)
{
    bool was_down = false, dragged = false;
    int x0 = 0, y0 = 0, scroll0 = 0, last_x = 0;
    int64_t drawn = 0;
    for (;;) {
        // Asleep: nothing to draw (the panel is off). Wait for the touch
        // that wakes it, then draw everything again.
        if (tr_sleep_asleep()) {
            tr_sleep_wait_awake();
            was_down = false;
            asking = 0;
            drawn = 0;
            continue;
        }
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
            if (!asking && y0 < BTN_Y && y0 > BAR_H && abs(y - y0) > 8 &&
                abs(y - y0) > abs(x - x0)) {
                dragged = true;
                scroll = scroll0 - (y - y0);
                if (scroll < 0) {
                    scroll = 0;
                }
                talk_pinned = false;
                redraw = true;
            }
        }
        if (!down && was_down && asking) { // the question: Off, or anything else cancels
            asking = 0;
            if (x0 >= 170 && y0 >= ASK_Y && y0 < ASK_Y + ASK_H) {
                power_off();
            }
            redraw = true;
        } else if (!down && was_down) {
            const int dx = last_x - x0;
            if (dragged) { // to whole lines; back at the end, the talk follows again
                scroll = (scroll + gfx_line_h() / 2) / gfx_line_h() * gfx_line_h();
                talk_pinned = !info && scroll >= list_max;
                redraw = true;
            }
            if (info && page == PAGES - 1 && !dragged && abs(dx) < SWIPE && x0 >= OFF_X &&
                x0 < OFF_X + OFF_W && y0 >= OFF_Y && y0 < OFF_Y + OFF_H) {
                asking = esp_timer_get_time();
                redraw = true;
            } else if (y0 >= BTN_Y && abs(dx) < SWIPE) {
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
        static unsigned shown; // the camera frame on the screen
        if (!info && !asking && live_camera_on() && video_preview_count() != shown) {
            shown = video_preview_count();
            redraw = true;
        }
        if (asking && now - asking > 5000000) { // no answer: keep it on
            asking = 0;
            redraw = true;
        }
        static uint32_t key;
        const uint32_t k = info || asking ? 0 : talk_key();
        if (redraw || k != key || now - drawn > (info ? 500000 : 5000000)) {
            key = k;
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
    rows = heap_caps_calloc(MAX_ROW, sizeof(row_t), MALLOC_CAP_SPIRAM);
    talk = heap_caps_malloc(TALK_MAX, MALLOC_CAP_SPIRAM);
    turn = heap_caps_malloc(TALK_MAX + 8, MALLOC_CAP_SPIRAM);
    pip = heap_caps_malloc(PIP_W * PIP_H * 2, MALLOC_CAP_SPIRAM);
    if (!rows || !talk || !turn || !pip) {
        return ESP_ERR_NO_MEM;
    }
    tr_lcd_brightness(60);
    // Low priority, on core 0: drawing must not slow the AEC or the encoder
    // (core 1). Its stack in internal RAM, as 04-talk's (the screen's SPI).
    return xTaskCreatePinnedToCore(ui_task, "ui", 4096, NULL, 2, NULL, 0) == pdPASS
               ? ESP_OK
               : ESP_ERR_NO_MEM;
}

#if CONFIG_EVO06_DEBUG
esp_err_t ui_screen_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    const uint16_t *c = gfx_canvas();
    if (!c) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no screen");
    }
    httpd_resp_set_type(req, "application/octet-stream");
    return httpd_resp_send(req, (const char *)c, GFX_W * GFX_H * 2);
}
#endif
