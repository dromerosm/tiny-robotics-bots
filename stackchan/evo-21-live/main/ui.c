// ui: the screen and the touch, after the mockups in cores3-lite/h264/mockups (made with Codex's
// imagegen).
//
// Screens (320 x 240), each with the status bar on top (Wi-Fi, clock, battery):
//
//   Home         "Hi, I'm ready", a big button to talk; Camera, Volume, Settings, Info below
//   Connecting   a ring and four steps (Server, Network, Secure link, Assistant); Cancel
//   Talk         LIVE and the time, the voice as bars, the newest words; End, Camera, Mute, Info.
//                With the camera on, the frame sent goes in a window at the top right
//   Standby      the session sleeps until someone speaks, and ends by itself in 2 minutes; the same
//   buttons Info         five pages (Network, Power, Camera, Audio, System); arrows or a swipe
//   change page.
//                Bottom left goes back (Home, or Back to talk); bottom right Talk starts one, or on
//                System Turn off, which asks first
//   Settings     the screen's brightness and the volume, kept in NVS; Check opens
//   Check        a live preview: the camera large and the microphone's level; Tone plays a chime
//   Error        why the last talk failed; Home, and Retry
//
// The flows and the rules (the way out is always bottom left, a button keeps its place) are in
// UX.md.
//
// Few refreshes, as little as changes: everything is drawn on gfx's canvas in PSRAM, and only the
// block that changed goes to the screen. A screen is drawn whole only when it changes (or its
// layout does, as the camera window coming or going). Then: the clock once a minute, the battery
// and Wi-Fi when their numbers change, the talk's time once a second, the voice bars 8 times a
// second and only when they move (silence draws nothing), the newest words at most 4 times a
// second, the camera window 5 times a second, the info values once a second and only the rows that
// changed.
//
// Low power (tr_sleep, set up in main.c): after 1 minute with no touch and no talk, the screen goes
// off with the rest. This task then waits, and a touch on the screen or the power key wakes the
// robot: that touch only wakes it, and the screen comes back on Home.
#include "ui.h"
#include "tr_ota.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "audio.h"
#include "esp_attr.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gfx.h"
#include "live.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "tr_board.h"
#include "video.h"
#include "voice.h"

// The mockups' palette.
#define BG      GFX_RGB(9, 14, 24)
#define CARD    GFX_RGB(26, 37, 54)
#define LINE    GFX_RGB(38, 48, 64)
#define TRACK   GFX_RGB(58, 69, 88)
#define WHITE   GFX_RGB(255, 255, 255)
#define GRAY    GFX_RGB(140, 150, 168)
#define DARK    GFX_RGB(6, 14, 22)
#define TEAL    GFX_RGB(30, 232, 214)
#define RED     GFX_RGB(232, 32, 46)
#define DARKRED GFX_RGB(176, 16, 32)
#define GREEN   GFX_RGB(110, 240, 60)
#define AMBER   GFX_RGB(255, 180, 26)
#define SLATE   GFX_RGB(80, 92, 112)

#define BAR_H 22  // the status bar
#define BTN_Y 184 // the buttons along the bottom
#define BTN_H 53
#define PAGES 5
#define SWIPE 40 // pixels sideways to change page

// The talk screen's camera window and voice bars.
#define PIP_W 104
#define PIP_H 78
#define PIP_X (GFX_W - PIP_W - 6)
#define PIP_Y 27
#define BARS  31

typedef enum {
    S_NONE,
    S_HOME,
    S_CONNECTING,
    S_TALK,
    S_STANDBY,
    S_INFO,
    S_SETTINGS,
    S_CHECK,
    S_ASK,
    S_ERROR
} screen_t;

static screen_t shown = S_NONE;
static bool info;      // Info asked (over Home or a talk)
static bool settings;  // Settings asked (from Home)
static bool checking;  // Check open (from Settings): the camera and the audio run
static int page;       // the info page
static int64_t asking; // when "Turn off?" opened; 0 when it is not open
// live_error_seq() of the error dismissed last (none yet: an error from the boot shows).
static uint32_t error_dismissed = UINT32_MAX;
static EXT_RAM_BSS_ATTR char last_err[120]; // the error the Error screen shows
static uint16_t *pip;                       // the camera window's pixels, PSRAM
static int vol_step = 2;                    // 0..3, the Volume button
static const int vol_steps[4] = {45, 65, 85, 100};
static int bright = 20; // the backlight, 10..100 %: Settings

// ---------------------------------------------------------------------------
// Small drawing helpers

static int text_center(int cx, int y, gfx_font_t f, uint16_t c, const char *s)
{
    const int w = gfx_text_width(f, s);
    return gfx_text(cx - w / 2, y, GFX_W, f, c, s);
}

static void text_right(int xr, int y, gfx_font_t f, uint16_t c, const char *s)
{
    gfx_text(xr - gfx_text_width(f, s), y, GFX_W, f, c, s);
}

// Buttons. Every screen registers its buttons as it draws them, so a touch finds the one under the
// finger, a pressed button lights up (only it is drawn again), and the button acts when the finger
// lets go.
typedef enum {
    B_CAMERA,
    B_VOLUME,
    B_SETTINGS,
    B_INFO,
    B_END,
    B_MUTE,
    B_CANCEL,
    B_BACK,
    B_TALK,
    B_TURN_OFF,
    B_HOME,
    B_RETRY,
    B_ASK_NO,
    B_ASK_OFF,
    B_BRIGHT_DOWN,
    B_BRIGHT_UP,
    B_VOL_DOWN,
    B_VOL_UP,
    B_CHECK,
    B_TONE,
} btn_id_t;

typedef struct {
    btn_id_t id;
    int x, y, w, h, r;
    const icon_t *icon;
    const char *label; // a string that stays (a literal)
    uint16_t bg, fg, under;
    bool wide; // the icon beside the label (GFX_MID), not over it
} btn_t;

#define BTN_MAX 12
static btn_t btns[BTN_MAX];
static int n_btns;

static void btn_draw(const btn_t *b, bool pressed)
{
    gfx_rect(b->x, b->y, b->w, b->h, b->under);
    gfx_round_rect(b->x, b->y, b->w, b->h, b->r, b->bg);
    if (pressed) { // lighter, so the finger sees it took
        gfx_blend(b->x, b->y, b->w, b->h, WHITE, 70);
        gfx_round_corners(b->x, b->y, b->w, b->h, b->r, b->under);
    }
    if (b->wide) {
        const int tw = b->label ? gfx_text_width(GFX_MID, b->label) : 0,
                  iw = b->icon ? b->icon->w + (tw ? 10 : 0) : 0;
        const int x = b->x + (b->w - tw - iw) / 2;
        if (b->icon) {
            gfx_icon(x, b->y + (b->h - b->icon->h) / 2, b->icon, b->fg);
        }
        if (b->label) {
            gfx_text(x + iw, b->y + (b->h - gfx_line_h(GFX_MID)) / 2, GFX_W, GFX_MID, b->fg,
                     b->label);
        }
    } else {
        gfx_icon(b->x + (b->w - b->icon->w) / 2, b->y + 5, b->icon, b->fg);
        text_center(b->x + b->w / 2, b->y + 31, GFX_BOLD, b->fg, b->label);
    }
}

// Adds a button, or changes the one with the same id, and draws it.
static btn_t *btn_put(const btn_t *b)
{
    int i = 0;
    while (i < n_btns && btns[i].id != b->id) {
        i++;
    }
    if (i == n_btns) {
        if (n_btns == BTN_MAX) {
            return NULL;
        }
        n_btns++;
    }
    btns[i] = *b;
    btn_draw(&btns[i], false);
    return &btns[i];
}

static int btn_hit(int x, int y)
{
    for (int i = n_btns - 1; i >= 0; i--) { // the last drawn is on top
        const btn_t *b = &btns[i];
        if (x >= b->x - 2 && x < b->x + b->w + 2 && y >= b->y - 4 && y < b->y + b->h + 4) {
            return i;
        }
    }
    return -1;
}

static void btn_show(int i, bool pressed)
{
    btn_draw(&btns[i], pressed);
    gfx_flush_rect(btns[i].x, btns[i].y, btns[i].w, btns[i].h);
}

// A button's new look, drawn alone (no redraw of the screen).
static void btn_set(btn_id_t id, const icon_t *icon, const char *label, uint16_t bg, uint16_t fg)
{
    for (int i = 0; i < n_btns; i++) {
        if (btns[i].id == id) {
            btns[i].icon = icon;
            btns[i].label = label;
            btns[i].bg = bg;
            btns[i].fg = fg;
            btn_show(i, false);
        }
    }
}

// The i-th of n buttons across the bottom: an icon over its label.
static void button(btn_id_t id, int i, int n, const icon_t *icon, const char *label, uint16_t bg,
                   uint16_t fg)
{
    const int gap = 4, w = (GFX_W - gap * (n + 1)) / n;
    btn_put(&(btn_t){.id = id,
                     .x = gap + i * (w + gap),
                     .y = BTN_Y,
                     .w = w,
                     .h = BTN_H,
                     .r = 10,
                     .icon = icon,
                     .label = label,
                     .bg = bg,
                     .fg = fg,
                     .under = BG});
}

// One button across the bottom, the icon (optional) beside the label.
static void wide_button(btn_id_t id, const icon_t *icon, const char *label, uint16_t bg,
                        uint16_t fg)
{
    btn_put(&(btn_t){.id = id,
                     .x = 4,
                     .y = BTN_Y,
                     .w = GFX_W - 8,
                     .h = BTN_H,
                     .r = 12,
                     .icon = icon,
                     .label = label,
                     .bg = bg,
                     .fg = fg,
                     .under = BG,
                     .wide = true});
}

// A pill: a round rectangle around a label, with a dot before it if dot. Returns its width.
static int pill(int x, int y, const char *label, uint16_t bg, uint16_t fg, bool dot)
{
    const int h = 25, pad = 12, dw = dot ? 14 : 0;
    const int w = gfx_text_width(GFX_MID, label) + 2 * pad + dw;
    gfx_round_rect(x, y, w, h, h / 2, bg);
    if (dot) {
        gfx_disc(x + pad + 4, y + h / 2.0f, 4.5f, fg, 255);
    }
    gfx_text(x + pad + dw, y + (h - gfx_line_h(GFX_MID)) / 2, GFX_W, GFX_MID, fg, label);
    return w;
}

// ---------------------------------------------------------------------------
// The status bar: Wi-Fi, the clock (once it is known), the battery

typedef struct {
    int wifi; // arcs, 0..3; -1 not connected
    char clock[8];
    int percent; // -1: no battery
    bool charging, dim;
} bar_t;

static bar_t bar_now, bar_drawn;

// Battery time left. The CoreS3 Lite has no current sensor, so it comes from how fast the fuel
// gauge falls: the times of its last drops of 1 % (the gauge only moves in whole percent), and the
// percent left at that pace. Only on battery; USB power starts it again. Until the second drop it
// cannot tell.
#define DROPS 8 // the pace over the last 7 % at most: it follows what the robot does now

static int64_t drop_t[DROPS];
static int drop_p[DROPS], n_drops, lowest = -1;

static void battery_track(const tr_power_t *p)
{
    if (!p->battery || p->usb) {
        n_drops = 0;
        lowest = -1;
        return;
    }
    if (lowest >= 0 &&
        p->percent < lowest) { // a rise is the gauge settling, not a charge: only falls count
        if (n_drops == DROPS) {
            memmove(drop_t, drop_t + 1, (DROPS - 1) * sizeof(*drop_t));
            memmove(drop_p, drop_p + 1, (DROPS - 1) * sizeof(*drop_p));
            n_drops--;
        }
        drop_t[n_drops] =
            esp_timer_get_time(); // runs on in light sleep: the pace includes the sleep
        drop_p[n_drops] = p->percent;
        n_drops++;
    }
    if (lowest < 0 || p->percent < lowest) {
        lowest = p->percent;
    }
}

// Minutes left at the pace of the last drops; -1 while it cannot tell.
static int battery_minutes(int percent)
{
    if (n_drops < 2) {
        return -1;
    }
    const float minutes = (drop_t[n_drops - 1] - drop_t[0]) / 60e6f,
                fell = drop_p[0] - drop_p[n_drops - 1];
    return minutes > 0 && fell > 0 ? (int)(percent * minutes / fell) : -1;
}

static void bar_read(void)
{
    memset(&bar_now, 0, sizeof(bar_now));
    wifi_ap_record_t ap;
    bar_now.wifi = esp_wifi_sta_get_ap_info(&ap) != ESP_OK ? -1
                   : ap.rssi >= -60                        ? 3
                   : ap.rssi >= -70                        ? 2
                   : ap.rssi >= -80                        ? 1
                                                           : 0;
    const time_t now = time(NULL);
    if (now > 1700000000) { // set by SNTP
        struct tm tm;
        localtime_r(&now, &tm);
        strftime(bar_now.clock, sizeof(bar_now.clock), "%H:%M", &tm);
    }
    static int64_t power_at;
    static tr_power_t p;
    static bool have;
    const int64_t t = esp_timer_get_time();
    if (!power_at || t - power_at > 10000000) { // the power chip every 10 s
        power_at = t;
        have = tr_power_read(&p) == ESP_OK;
        if (have) {
            battery_track(&p);
        }
    }
    bar_now.percent = have && p.battery ? p.percent : -1;
    bar_now.charging = have && p.usb;
    bar_now.dim = shown == S_STANDBY;
}

static void bar_draw(void)
{
    const uint16_t fg = bar_now.dim ? GRAY : WHITE;
    gfx_rect(0, 0, GFX_W, BAR_H, BG);
    static const icon_t *const arcs[4] = {&icon_wifi0, &icon_wifi1, &icon_wifi2, &icon_wifi3};
    gfx_icon(6, 3, &icon_wifi3, SLATE);
    if (bar_now.wifi >= 0) {
        gfx_icon(6, 3, arcs[bar_now.wifi], fg);
    }
    if (bar_now.clock[0]) {
        text_center(GFX_W / 2, 2, GFX_BOLD, fg, bar_now.clock);
    }
    if (bar_now.percent >= 0) {
        const int bx = GFX_W - 32, by = 5;
        gfx_round_rect(bx, by, 23, 12, 3, fg);
        gfx_round_rect(bx + 2, by + 2, 19, 8, 2, BG);
        const int fill = bar_now.percent * 17 / 100;
        gfx_rect(bx + 3, by + 3, fill < 1 ? 1 : fill, 6,
                 bar_now.percent < 20 ? RED
                 : bar_now.charging   ? GREEN
                                      : fg);
        gfx_rect(bx + 23, by + 4, 2, 4, fg);
        char s[8];
        snprintf(s, sizeof(s), "%d%%", bar_now.percent);
        text_right(bx - 5, 2, GFX_BOLD, fg, s);
    } else {
        text_right(GFX_W - 8, 2, GFX_BOLD, fg, "USB");
    }
    bar_drawn = bar_now;
}

// Once a second: the bar again only if something on it changed.
static void bar_tick(void)
{
    bar_read();
    if (memcmp(&bar_now, &bar_drawn, sizeof(bar_now))) {
        bar_draw();
        gfx_flush(0, BAR_H);
    }
}

// ---------------------------------------------------------------------------
// Home

#define HOME_CX 160
#define HOME_CY 120
#define HOME_R  52

static const icon_t *const vol_icons[4] = {&icon_vol0, &icon_vol1, &icon_vol2, &icon_vol3};

static void draw_home(void)
{
    text_center(GFX_W / 2, 24, GFX_BIG, WHITE, "Hi, I'm ready");
    for (int i = 0; i < 3; i++) { // the glow: faint rings, then a soft edge
        gfx_ring(HOME_CX, HOME_CY, HOME_R + 7 + i * 4, 1.2f, TEAL, 70 - i * 20);
    }
    gfx_disc(HOME_CX, HOME_CY, HOME_R + 4, TEAL, 45);
    gfx_disc(HOME_CX, HOME_CY, HOME_R, TEAL, 255);
    gfx_icon(HOME_CX - icon_mic_big.w / 2, HOME_CY - 44, &icon_mic_big, DARK);
    text_center(HOME_CX, HOME_CY + 8, GFX_BOLD, DARK, "Tap to talk");
    const bool cam = live_camera_on();
    button(B_CAMERA, 0, 4, cam ? &icon_cam : &icon_cam_off, "Camera", cam ? TEAL : CARD,
           cam ? DARK : WHITE);
    button(B_VOLUME, 1, 4, vol_icons[vol_step], "Volume", CARD, WHITE);
    button(B_SETTINGS, 2, 4, &icon_gear, "Settings", CARD, WHITE);
    button(B_INFO, 3, 4, &icon_info, "Info", CARD, WHITE);
}

// The big circle; the buttons are in on_button().
static void tap_home(int x, int y)
{
    const int dx = x - HOME_CX, dy = y - HOME_CY;
    if (y < BTN_Y - 4 && dx * dx + dy * dy <= (HOME_R + 10) * (HOME_R + 10)) {
        live_start();
    }
}

// ---------------------------------------------------------------------------
// Connecting

#define RING_CX 82
#define RING_CY 116
#define RING_R  52
#define STEP_X  152
#define STEP_Y0 64
#define STEP_DY 29

static int conn_step_drawn = -1;

static void draw_spinner(int cx, int cy, int phase)
{
    gfx_rect(cx - 11, cy - 11, 22, 22, BG);
    for (int i = 0; i < 8; i++) {
        const float a = (i * 45 + phase * 45) / 57.29578f;
        gfx_disc(cx + 8 * sinf(a), cy - 8 * cosf(a), 1.8f, TEAL, 50 + i * 205 / 7);
    }
}

static void draw_steps(int step, int phase)
{
    static const char *const names[4] = {"Server", "Network", "Secure link", "Assistant"};
    gfx_rect(STEP_X, STEP_Y0 - 2, GFX_W - STEP_X, 4 * STEP_DY, BG);
    for (int i = 0; i < 4; i++) {
        const int cy = STEP_Y0 + i * STEP_DY + 11, cx = STEP_X + 11;
        if (i < step) {
            gfx_ring(cx, cy, 10.5f, 2.2f, TEAL, 255);
            gfx_icon(cx - 7, cy - 7, &icon_check, TEAL);
        } else if (i == step) {
            draw_spinner(cx, cy, phase);
        } else {
            gfx_ring(cx, cy, 10.5f, 2.2f, GRAY, 255);
        }
        gfx_text(STEP_X + 30, cy - gfx_line_h(GFX_MID) / 2, GFX_W, GFX_MID, WHITE, names[i]);
    }
    // The ring: a quarter more for each step done.
    gfx_rect(RING_CX - RING_R - 1, RING_CY - RING_R - 1, 2 * RING_R + 2, 2 * RING_R + 2, BG);
    gfx_ring(RING_CX, RING_CY, RING_R, 8, TRACK, 255);
    gfx_arc(RING_CX, RING_CY, RING_R, 8, 0, 30 + step * 82, TEAL);
    gfx_icon(RING_CX - icon_mic_ring.w / 2, RING_CY - icon_mic_ring.h / 2, &icon_mic_ring, TEAL);
    conn_step_drawn = step;
}

static void draw_connecting(void)
{
    text_center(GFX_W / 2, 24, GFX_BIG, WHITE, "Connecting");
    draw_steps(live_step(), 0);
    wide_button(B_CANCEL, NULL, "Cancel", CARD, WHITE);
}

// Every 150 ms: the spinner turns (a 22 x 22 block); a new step draws the steps and the ring again.
static void tick_connecting(void)
{
    static int phase;
    const int step = live_step();
    if (step != conn_step_drawn) {
        draw_steps(step, phase);
        gfx_flush(RING_CY - RING_R - 1, 2 * RING_R + 3);
        return;
    }
    if (step < 4) {
        phase = (phase + 1) % 8;
        const int cx = STEP_X + 11, cy = STEP_Y0 + step * STEP_DY + 11;
        draw_spinner(cx, cy, phase);
        gfx_flush_rect(cx - 11, cy - 11, 22, 22);
    }
}

// ---------------------------------------------------------------------------
// Talk and Standby

static bool talk_cam; // the layout drawn has the camera window
static int bars_y, bars_h;
static uint8_t bars_drawn[BARS];
static int words_x, words_y, words_w, words_h, words_lines;
static int time_x, time_drawn = -1;

static void draw_time(void)
{
    const int s = live_seconds();
    char t[12];
    snprintf(t, sizeof(t), "%02d:%02d", s / 60 % 100, s % 60);
    gfx_rect(time_x, 24, 80, 29, BG);
    gfx_text(time_x, 24, GFX_W, GFX_BIG, WHITE, t);
    time_drawn = s;
}

// The voice: bars in a bell shape, as high as the louder side (you or the bot), each moving a
// little on its own. Heights in steps of 2 px, so tiny changes draw nothing; silence gives the same
// short bars every time.
static void bars_compute(uint8_t *h)
{
    const float mic = audio_muted() ? 0 : audio_mic_level(), spk = audio_speaker_level();
    const float level = mic > spk ? mic : spk;
    static uint32_t seed = 1;
    static float bell_w[BARS];
    if (!bell_w[0]) { // the bell's shape: once
        for (int i = 0; i < BARS; i++) {
            const float u = (i - (BARS - 1) / 2.0f) / (BARS / 2.6f);
            bell_w[i] = expf(-u * u);
        }
    }
    for (int i = 0; i < BARS; i++) {
        const float bell = bell_w[i];
        seed = seed * 1664525u + 1013904223u;
        const float jitter = level > 0.02f ? 0.55f + 0.45f * (float)(seed >> 24) / 255.0f : 0;
        int v = 6 + (int)((bars_h - 6) * level * bell * jitter);
        v = v > bars_h ? bars_h : v;
        h[i] = (uint8_t)(v & ~1);
    }
}

static void bars_draw(const uint8_t *h)
{
    const int pitch = (GFX_W - 12) / BARS, x0 = (GFX_W - pitch * BARS) / 2,
              cy = bars_y + bars_h / 2;
    gfx_rect(0, bars_y, GFX_W, bars_h, BG);
    for (int i = 0; i < BARS; i++) {
        gfx_round_rect(x0 + i * pitch + (pitch - 5) / 2, cy - h[i] / 2, 5, h[i], 2, TEAL);
    }
    memcpy(bars_drawn, h, BARS);
}

// The newest turn in a card: the bot's on grey-blue, yours on teal; its end if it is long.
static unsigned words_version;

static void words_draw(void)
{
    static EXT_RAM_BSS_ATTR char text[400];
    bool bot = true;
    const bool any = live_last_turn(text, sizeof(text), &bot);
    const char *p = text;
    while (*p == ' ') {
        p++;
    }
    const bool none = !any || !*p;
    const uint16_t bg = none || bot ? CARD : TEAL, fg = none ? GRAY : bot ? WHITE : DARK;
    if (none) {
        p = live_camera_on() ? "Ask me what I can see" : "I'm listening";
    }
    gfx_rect(words_x, words_y, words_w, words_h, BG);
    gfx_round_rect(words_x, words_y, words_w, words_h, 12, bg);
    // Wrap, then keep the last lines that fit.
    const int lh = gfx_line_h(GFX_TEXT), inner = words_w - 20;
    const char *starts[40];
    int n = 0;
    for (const char *q = p; *q && n < 40;) {
        starts[n++] = q;
        q += gfx_fit(GFX_TEXT, q, inner);
        while (*q == ' ') {
            q++;
        }
    }
    const int first = n > words_lines ? n - words_lines : 0;
    const int y0 = words_y + (words_h - (n - first) * lh) / 2;
    for (int i = first; i < n; i++) {
        char line[160];
        const char *end = i + 1 < n ? starts[i + 1] : starts[i] + strlen(starts[i]);
        int len = (int)(end - starts[i]);
        len = len >= (int)sizeof(line) ? (int)sizeof(line) - 1 : len;
        memcpy(line, starts[i], len);
        line[len] = 0;
        gfx_text(words_x + 10, y0 + (i - first) * lh, words_x + words_w - 10, GFX_TEXT, fg, line);
    }
    words_version = live_talk_version();
}

static unsigned pip_count;

static void pip_draw(void)
{
    // The count before the read: a copy made during the read shows as new, so it is drawn next
    // time. Taken after, it would be marked as drawn, and video.c makes no copy until the screen
    // reads again: frozen.
    pip_count = video_preview_count();
    if (video_preview(pip, PIP_W, PIP_H)) {
        gfx_image(PIP_X, PIP_Y, PIP_W, PIP_H, pip);
    } else {
        gfx_rect(PIP_X, PIP_Y, PIP_W, PIP_H, CARD);
        gfx_icon(PIP_X + (PIP_W - 24) / 2, PIP_Y + (PIP_H - 24) / 2, &icon_cam, GRAY);
    }
    gfx_round_corners(PIP_X, PIP_Y, PIP_W, PIP_H, 10, BG);
    gfx_disc(PIP_X + PIP_W - 10, PIP_Y + 10, 4.5f, RED, 255);
}

// End, Camera, Mute, Info: the same four, in the same places, in a talk and in standby.
static void talk_buttons(bool standby)
{
    const bool cam = live_camera_on(), m = audio_muted();
    button(B_END, 0, 4, &icon_end, "End", standby ? DARKRED : RED, WHITE);
    button(B_CAMERA, 1, 4, cam ? &icon_cam : &icon_cam_off, "Camera", cam ? TEAL : CARD,
           cam ? DARK : WHITE);
    button(B_MUTE, 2, 4, m ? &icon_mic_off : &icon_mic, m ? "Muted" : "Mute", m ? AMBER : CARD,
           m ? DARK : WHITE);
    button(B_INFO, 3, 4, &icon_info, "Info", CARD, WHITE);
}

static void draw_talk(void)
{
    talk_cam = live_camera_on();
    if (talk_cam) {
        time_x = 6 + pill(6, 26, "LIVE", GREEN, DARK, true) + 10;
        words_x = 4, words_y = 58, words_w = PIP_X - 10, words_h = 62, words_lines = 3;
        bars_y = 124, bars_h = 56;
        pip_draw();
    } else {
        const int pw = gfx_text_width(GFX_MID, "LIVE") + 38, tw = gfx_text_width(GFX_BIG, "00:00");
        const int x = (GFX_W - pw - 10 - tw) / 2;
        time_x = x + pill(x, 26, "LIVE", GREEN, DARK, true) + 10;
        bars_y = 58, bars_h = 48;
        words_x = 4, words_y = 110, words_w = GFX_W - 8, words_h = 70, words_lines = 3;
    }
    draw_time();
    uint8_t h[BARS];
    bars_compute(h);
    bars_draw(h);
    words_draw();
    talk_buttons(false);
}

static void tick_talk(int64_t now)
{
    static int64_t bars_at, words_at, pip_at;
    if (live_seconds() != time_drawn) {
        draw_time();
        gfx_flush_rect(time_x, 24, 80, 29);
    }
    if (now - bars_at >= 125000) { // 8 Hz, and only when a bar moved
        bars_at = now;
        uint8_t h[BARS];
        bars_compute(h);
        if (memcmp(h, bars_drawn, BARS)) {
            bars_draw(h);
            gfx_flush(bars_y, bars_h);
        }
    }
    if (live_talk_version() != words_version && now - words_at >= 250000) { // 4 Hz at most
        words_at = now;
        words_draw();
        gfx_flush_rect(words_x, words_y, words_w, words_h);
    }
    if (talk_cam && video_preview_count() != pip_count && now - pip_at >= 200000) { // 5 Hz at most
        pip_at = now;
        pip_draw();
        gfx_flush_rect(PIP_X, PIP_Y, PIP_W, PIP_H);
    }
}

static int left_drawn = -1;

static void draw_left(void)
{
    const int left = live_standby_left();
    char t[24];
    snprintf(t, sizeof(t), "Ends in %d:%02d", left / 60, left % 60);
    gfx_rect(0, 152, GFX_W, 20, BG);
    text_center(GFX_W / 2, 153, GFX_BOLD, GRAY, t);
    left_drawn = left;
}

static void draw_standby(void)
{
    const int w = gfx_text_width(GFX_MID, "STANDBY") + 24;
    pill((GFX_W - w) / 2, 26, "STANDBY", AMBER, DARK, false);
    gfx_disc(160, 90, 30, AMBER, 24); // a soft glow behind the moon
    gfx_disc(160, 90, 22, AMBER, 24);
    gfx_icon(160 - icon_moon.w / 2, 90 - icon_moon.h / 2, &icon_moon, AMBER);
    text_center(GFX_W / 2, 124, GFX_MID, WHITE, "Say something to continue");
    draw_left();
    talk_buttons(true);
}

static void tick_standby(void)
{
    if (live_standby_left() != left_drawn) {
        draw_left();
        gfx_flush(152, 20);
    }
}

// ---------------------------------------------------------------------------
// Info

#define ROW_Y0  62
#define ROW_MAX 6

typedef struct {
    const icon_t *icon;
    char label[24];
    char value[40];
    int bar;      // 0..100, -1 none
    uint16_t dot; // a colored dot before the value, 0 none
    bool dim;     // a number from the last talk, not live: grey
} row_t;

static EXT_RAM_BSS_ATTR row_t rows[ROW_MAX], rows_drawn[ROW_MAX];
static int n_rows, row_h;
static bool stale; // row() marks its row dim

static const char *const page_names[PAGES] = {"Network", "Power", "Camera", "Audio", "System"};

static void row(const icon_t *icon, const char *label, int bar, uint16_t dot, const char *fmt, ...)
{
    if (n_rows >= ROW_MAX) {
        return;
    }
    row_t *r = &rows[n_rows++];
    r->icon = icon;
    snprintf(r->label, sizeof(r->label), "%s", label);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->value, sizeof(r->value), fmt, ap);
    va_end(ap);
    r->bar = bar;
    r->dot = dot;
    r->dim = stale;
}

// The first row of Camera and Audio: whose numbers these are. Their talk numbers are live only in a
// talk; after it they keep the last talk's, in grey.
static void data_row(void)
{
    const bool live = live_state() == LIVE_TALKING;
    row(&icon_r_clock, "Data", -1, live ? GREEN : 0,
        live            ? "Live"
        : live_talked() ? "Last talk"
                        : "No talk yet");
    stale = !live;
}

static const char *signal_word(int rssi)
{
    return rssi >= -55 ? "Very good" : rssi >= -67 ? "Good" : rssi >= -75 ? "Fair" : "Weak";
}

// The values of the page, into rows[].
static void info_read(void)
{
    static tr_power_t power;
    static bool have_power, have_light;
    static int light, near;
    static int64_t read_at;
    const int64_t now = esp_timer_get_time();
    if (!read_at || now - read_at > 2000000) { // the power chip and the light sensor every 2 s
        read_at = now;
        have_power = tr_power_read(&power) == ESP_OK;
        have_light = tr_light_read(&light, &near) == ESP_OK;
    }
    memset(rows, 0, sizeof(rows));
    n_rows = 0;
    stale = false;
    switch (page) {
        case 0: {
            wifi_ap_record_t ap;
            const bool on = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
            row(&icon_r_wifi, "Wi-Fi", -1, 0, "%.24s",
                on ? (const char *)ap.ssid : "Not connected");
            if (on) {
                row(&icon_r_signal, "Signal", -1, 0, "%s  %d dBm", signal_word(ap.rssi), ap.rssi);
            } else {
                row(&icon_r_signal, "Signal", -1, 0, "-");
            }
            esp_netif_ip_info_t ip = {0};
            esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            if (sta && esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr) {
                row(&icon_r_globe, "IP", -1, 0, IPSTR, IP2STR(&ip.ip));
            } else {
                row(&icon_r_globe, "IP", -1, 0, "None");
            }
            // The Worker's name: the first part of TALK_URL's host.
            const char *h = strstr(CONFIG_TALK_URL, "://");
            h = h ? h + 3 : CONFIG_TALK_URL;
            const int hl = (int)strcspn(h, "./:");
            const live_state_t s = live_state();
            row(&icon_r_server, "Server", -1,
                s == LIVE_TALKING ? GREEN
                : live_error()[0] ? RED
                                  : GRAY,
                "%.*s", hl > 24 ? 24 : hl, h);
            break;
        }
        case 1:
            if (have_power && power.battery) {
                row(&icon_r_battery, "Battery", power.percent, 0, "%d%%  %d.%02d V", power.percent,
                    power.millivolts / 1000, power.millivolts % 1000 / 10);
                row(&icon_r_bolt, "State", -1, 0, "%c%s", power.state[0] - 32, power.state + 1);
                if (!power.usb) {
                    const int m = battery_minutes(power.percent);
                    if (m < 0) {
                        row(&icon_r_clock, "Time left", -1, 0, "Estimating");
                    } else {
                        row(&icon_r_clock, "Time left", -1, 0, "%d h %02d min", m / 60, m % 60);
                    }
                }
            } else {
                row(&icon_r_battery, "Battery", -1, 0, have_power ? "None" : "No answer");
            }
            if (have_power) {
                row(&icon_r_plug, "USB", -1, power.usb ? GREEN : 0,
                    power.usb ? "Plugged in" : "Not plugged in");
                row(&icon_r_bolt, "System", -1, 0, "%d.%02d V", power.system_mv / 1000,
                    power.system_mv % 1000 / 10);
            }
            break;
        case 2:
            data_row();
            row(&icon_r_cam, "Camera", -1, 0, "%.1f fps", video_cam_fps());
            row(&icon_r_up, "Sent", -1, 0, "%.1f of %d fps", video_sent_fps(), video_get_fps());
            row(&icon_r_chip, "Encoding", -1, 0, "%d ms a frame", video_encode_ms());
            stale = false;
            row(&icon_r_cam, "Size", -1, 0, "%d × %d H.264", VIDEO_W, VIDEO_H);
            if (have_light) {
                row(&icon_r_sun, "Light", -1, 0, "%s  %d",
                    light < 10    ? "Dark"
                    : light < 200 ? "Dim"
                                  : "Bright",
                    light);
            }
            break;
        case 3: {
            const bool talking = live_state() == LIVE_TALKING;
            data_row();
            row(&icon_r_up, "Audio up", -1, 0, "%d packets/s", live_audio_tx());
            row(&icon_r_down, "Audio down", -1, 0, "%d packets/s", live_audio_rx());
            stale = false;
            row(&icon_r_mic, "Microphone", talking ? (int)(audio_mic_level() * 100) : -1, 0, "%s",
                !talking        ? "Off"
                : audio_muted() ? "Muted"
                                : "On");
            row(&icon_r_speaker, "Volume", audio_get_volume(), 0, "%d%%", audio_get_volume());
            row(&icon_r_wave, "Codec", -1, 0,
                audio_rx_is_opus() ? "Opus in, PCMU out" : "PCMU 8 kHz");
            break;
        }
        default: {
            row(&icon_r_chip, "Firmware", -1, 0, "evo-06 %.10s",
                esp_app_get_description()->version);
            const int64_t m = now / 60000000;
            row(&icon_r_clock, "Uptime", -1, 0, "%lldh %02lldm", (long long)(m / 60),
                (long long)(m % 60));
            const size_t ifree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                         itot = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
            row(&icon_r_ram, "RAM", (int)(ifree * 100 / (itot ? itot : 1)), 0, "%u KB free",
                (unsigned)(ifree / 1024));
            const size_t pfree = heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                         ptot = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
            row(&icon_r_ram, "PSRAM", (int)(pfree * 100 / (ptot ? ptot : 1)), 0, "%.1f MB free",
                pfree / 1048576.0);
            row(&icon_r_cam, "Video", -1, 0, "%.0f fps", video_sent_fps());
            char sl[64];
            tr_sleep_status(sl, sizeof(sl));
            sl[strcspn(sl, "\n")] = 0;
            const char *c = strchr(sl, ':');
            row(&icon_r_clock, "Sleep", -1, 0, "%.22s", c ? c + 2 : sl);
            break;
        }
    }
    row_h = page == PAGES - 1 ? 20 : n_rows ? (BTN_Y - 4 - ROW_Y0) / n_rows : 24;
    if (row_h > 29) {
        row_h = 29;
    }
}

static void row_draw(int i)
{
    const row_t *r = &rows[i];
    const int y = ROW_Y0 + i * row_h;
    gfx_rect(0, y, GFX_W, row_h, BG);
    const int ty = y + (row_h - 1 - gfx_line_h(GFX_BOLD)) / 2;
    if (r->icon) {
        gfx_icon(8, y + (row_h - 1 - r->icon->h) / 2, r->icon, TEAL);
    }
    gfx_text(36, ty, GFX_W, GFX_BOLD, WHITE, r->label);
    const int vw = gfx_text_width(GFX_BOLD, r->value);
    gfx_text(GFX_W - 8 - vw, ty, GFX_W, GFX_BOLD, r->dim ? GRAY : WHITE, r->value);
    if (r->dot) {
        gfx_disc(GFX_W - 8 - vw - 10, y + (row_h - 1) / 2.0f, 4, r->dot, 255);
    }
    if (r->bar >= 0) { // between the label and the value
        const int lw = 36 + gfx_text_width(GFX_BOLD, r->label) + 12, bx = lw > 118 ? lw : 118,
                  bw = GFX_W - 8 - vw - 12 - bx, bh = 8, by = y + (row_h - 1 - bh) / 2;
        if (bw > 20) {
            gfx_round_rect(bx, by, bw, bh, 4, CARD);
            const int fw = bw * (r->bar > 100 ? 100 : r->bar) / 100;
            if (fw >= bh) {
                gfx_round_rect(bx, by, fw, bh, 4, TEAL);
            }
        }
    }
    if (i < n_rows - 1) {
        gfx_rect(6, y + row_h - 1, GFX_W - 12, 1, LINE);
    }
    rows_drawn[i] = *r;
}

static void draw_info(void)
{
    gfx_icon(8, 30, &icon_chev_l, WHITE);
    gfx_icon(GFX_W - 26, 30, &icon_chev_r, WHITE);
    text_center(GFX_W / 2, 22, GFX_BIG, WHITE, page_names[page]);
    for (int i = 0; i < PAGES; i++) {
        gfx_disc(GFX_W / 2 + (i - 2) * 13, 57.5f, 3, i == page ? TEAL : SLATE, 255);
    }
    info_read();
    for (int i = 0; i < n_rows; i++) {
        row_draw(i);
    }
    // Bottom left goes back where Info came from: Home, or the talk going on (it never stops for
    // Info). Bottom right: Talk starts one (only with no talk); on System, Turn off.
    const bool talk = live_state() == LIVE_TALKING;
    if (talk) {
        button(B_BACK, 0, 2, &icon_mic, "Back to talk", GREEN, DARK);
    } else {
        button(B_BACK, 0, 2, &icon_home, "Home", CARD, WHITE);
    }
    if (page == PAGES - 1) {
        button(B_TURN_OFF, 1, 2, &icon_power, "Turn off", RED, WHITE);
    } else if (!talk) {
        button(B_TALK, 1, 2, &icon_mic, "Talk", TEAL, DARK);
    }
}

// Once a second: only the rows whose words changed.
static void tick_info(void)
{
    const int before = n_rows;
    info_read();
    if (n_rows != before) { // a row came or went (a sensor answered): the page again
        shown = S_NONE;
        return;
    }
    for (int i = 0; i < n_rows; i++) {
        if (strcmp(rows[i].value, rows_drawn[i].value) || rows[i].bar != rows_drawn[i].bar ||
            rows[i].dot != rows_drawn[i].dot || rows[i].dim != rows_drawn[i].dim) {
            row_draw(i);
            gfx_flush(ROW_Y0 + i * row_h, row_h);
        }
    }
}

// The arrows; the buttons are in on_button().
static void tap_info(int x, int y)
{
    if (y < ROW_Y0 && x < 70) {
        page = (page + PAGES - 1) % PAGES;
    } else if (y < ROW_Y0 && x > GFX_W - 70) {
        page = (page + 1) % PAGES;
    }
}

// ---------------------------------------------------------------------------
// Settings: the brightness and the volume, each with - and +. Kept in NVS when Settings closes.

#define SET_Y0 64
#define SET_H  52
#define SET_DY 58

static void settings_row(int i)
{
    const int y = SET_Y0 + i * SET_DY;
    gfx_round_rect(4, y, GFX_W - 8, SET_H, 12, CARD);
    gfx_icon(16, y + (SET_H - 20) / 2, i ? &icon_r_speaker : &icon_r_sun, TEAL);
    gfx_text(46, y + (SET_H - gfx_line_h(GFX_MID)) / 2, GFX_W, GFX_MID, WHITE,
             i ? "Volume" : "Brightness");
    const int v = i ? vol_steps[vol_step] : bright;
    const bool low = i ? vol_step == 0 : bright <= 10, high = i ? vol_step == 3 : bright >= 100;
    char s[8];
    snprintf(s, sizeof(s), "%d%%", v);
    text_center(232, y + (SET_H - gfx_line_h(GFX_MID)) / 2, GFX_MID, WHITE, s);
    const int by = y + (SET_H - 38) / 2;
    btn_put(&(btn_t){.id = i ? B_VOL_DOWN : B_BRIGHT_DOWN,
                     .x = 156,
                     .y = by,
                     .w = 48,
                     .h = 38,
                     .r = 10,
                     .icon = &icon_minus,
                     .bg = SLATE,
                     .fg = low ? GRAY : WHITE,
                     .under = CARD,
                     .wide = true});
    btn_put(&(btn_t){.id = i ? B_VOL_UP : B_BRIGHT_UP,
                     .x = GFX_W - 12 - 48,
                     .y = by,
                     .w = 48,
                     .h = 38,
                     .r = 10,
                     .icon = &icon_plus,
                     .bg = SLATE,
                     .fg = high ? GRAY : WHITE,
                     .under = CARD,
                     .wide = true});
}

static void draw_settings(void)
{
    text_center(GFX_W / 2, 22, GFX_BIG, WHITE, "Settings");
    settings_row(0);
    settings_row(1);
    button(B_BACK, 0, 2, &icon_home, "Home", CARD, WHITE);
    button(B_CHECK, 1, 2, &icon_cam, "Check", CARD, WHITE);
}

// NVS writes the flash, which a task with its stack in PSRAM (this one) must not do: a small task
// saves.
static void save_task(void *arg)
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "bright", (uint8_t)bright);
        nvs_set_u8(h, "vol", (uint8_t)vol_step);
        nvs_commit(h);
        nvs_close(h);
    }
    vTaskDelete(NULL);
}

static int64_t save_at; // when to save the settings (Volume on Home), 0 none

static void settings_save(void)
{
    save_at = 0;
    xTaskCreatePinnedToCore(save_task, "ui_save", 3072, NULL, 2, NULL, 0);
}

static void settings_load(void)
{
    nvs_handle_t h;
    uint8_t v;
    if (nvs_open("ui", NVS_READONLY, &h) != ESP_OK) {
        return; // nothing saved yet
    }
    if (nvs_get_u8(h, "bright", &v) == ESP_OK && v >= 10 && v <= 100) {
        bright = v;
    }
    if (nvs_get_u8(h, "vol", &v) == ESP_OK && v < 4) {
        vol_step = v;
    }
    nvs_close(h);
}

static void check_close(void);

static void settings_close(void)
{
    check_close();
    if (settings) {
        settings = false;
        settings_save();
    }
}

// ---------------------------------------------------------------------------
// Check: is everything working, without a talk (nothing goes to OpenAI). The camera runs as in a
// talk (its frames are thrown away) and shows large, live. The audio runs as in a talk, echo
// canceller included, and the microphone's level moves live. The microphone is not played on the
// speaker: so close to it, that would howl. Tone plays a short chime through the same path as their
// voice instead.

#define CHK_W    192
#define CHK_H    144
#define CHK_X    6
#define CHK_Y    28
#define TONE_LEN 8000 // 1 s of u-law at 8 kHz

static uint16_t *chk_px; // the camera, CHK_W x CHK_H, PSRAM
static uint8_t *tone;    // the chime, PSRAM
static int tone_n = -1;  // bytes of it played; -1 not playing
static int64_t tone_at;
static bool chk_audio; // the audio started
static unsigned chk_count;
static int chk_mic_drawn = -1, chk_spk_drawn = -1, chk_text_drawn = -1;

static void chk_send(const uint8_t *ulaw, int n)
{
    // Nothing goes anywhere: audio_mic_level() is all the screen wants.
}

static void chk_video(const uint8_t *h264, int len, int64_t ts_us)
{
    // Not sent anywhere: only the screen's copy (video_preview) is wanted.
}

// Two notes (880 Hz, then 1320 Hz), each fading out: a chime, not a beep.
static void tone_make(void)
{
    for (int i = 0; i < TONE_LEN; i++) {
        const int half = TONE_LEN / 2, j = i % half;
        const float f = i < half ? 880 : 1320,
                    env = expf(-4.0f * j / half) * (j < 80 ? j / 80.0f : 1);
        tone[i] = ulaw_enc((int)(12000 * env * sinf(6.2831853f * f * j / 8000)));
    }
}

static void check_open(void)
{
    // A talk that is closing (End a moment ago) still has the audio and the camera: up to about 2
    // s.
    for (int i = 0; i < 50 && !live_hold(true); i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (!live_hold(true)) {
        return; // a talk runs: no check
    }
    chk_px = heap_caps_malloc(CHK_W * CHK_H * 2, MALLOC_CAP_SPIRAM);
    tone = heap_caps_malloc(TONE_LEN, MALLOC_CAP_SPIRAM);
    if (tone) {
        tone_make();
    }
    tone_n = -1;
    chk_audio = tone && audio_talk_start(chk_send) == ESP_OK;
    video_on(chk_video);
    checking = true;
}

static void check_close(void)
{
    if (!checking) {
        return;
    }
    checking = false;
    video_off();
    if (chk_audio) {
        audio_talk_stop();
        chk_audio = false;
    }
    tone_n = -1;
    heap_caps_free(chk_px);
    heap_caps_free(tone);
    chk_px = NULL;
    tone = NULL;
    live_hold(false);
}

static void chk_camera(void)
{
    chk_count = video_preview_count(); // before the read, as in pip_draw()
    if (chk_px && video_preview(chk_px, CHK_W, CHK_H)) {
        gfx_image(CHK_X, CHK_Y, CHK_W, CHK_H, chk_px);
    } else {
        gfx_rect(CHK_X, CHK_Y, CHK_W, CHK_H, CARD);
        gfx_icon(CHK_X + (CHK_W - 24) / 2, CHK_Y + (CHK_H - 24) / 2, &icon_cam, GRAY);
    }
    gfx_round_corners(CHK_X, CHK_Y, CHK_W, CHK_H, 12, BG);
}

// A level, 0..100, as a bar under its label.
static void chk_meter(int y, const icon_t *icon, const char *label, int v)
{
    const int x = CHK_X + CHK_W + 10, w = GFX_W - 6 - x;
    gfx_rect(x, y, w, 40, BG);
    gfx_icon(x, y, icon, TEAL);
    gfx_text(x + 26, y + 1, GFX_W, GFX_BOLD, WHITE, label);
    gfx_round_rect(x, y + 26, w, 10, 5, CARD);
    const int f = w * v / 100;
    if (f >= 10) {
        gfx_round_rect(x, y + 26, f, 10, 5, TEAL);
    }
}

static int chk_state(void)
{
    return !chk_audio ? 2 : tone_n >= 0 ? 1 : 0;
}

static void chk_text(void)
{
    static const char *const lines[3][2] = {
        {"Speak: the", "Mic bar moves"}, {"Playing", "the tone"}, {"No audio", ""}};
    const int s = chk_state(), x = CHK_X + CHK_W + 10;
    gfx_rect(x, 118, GFX_W - x, 50, BG);
    gfx_text(x, 120, GFX_W - 4, GFX_TEXT, GRAY, lines[s][0]);
    gfx_text(x, 120 + gfx_line_h(GFX_TEXT), GFX_W - 4, GFX_TEXT, GRAY, lines[s][1]);
    chk_text_drawn = s;
}

static void chk_buttons(void)
{
    const bool playing = chk_state() == 1;
    button(B_BACK, 0, 2, &icon_back, "Settings", CARD, WHITE);
    button(B_TONE, 1, 2, &icon_vol3, playing ? "Playing" : "Tone", playing ? AMBER : TEAL, DARK);
}

static void draw_check(void)
{
    chk_camera();
    chk_mic_drawn = (int)(audio_mic_level() * 20) * 5;
    chk_spk_drawn = (int)(audio_speaker_level() * 20) * 5;
    chk_meter(30, &icon_r_mic, "Mic", chk_mic_drawn);
    chk_meter(74, &icon_r_speaker, "Speaker", chk_spk_drawn);
    chk_text();
    chk_buttons();
}

static void tick_check(int64_t now)
{
    static int64_t cam_at, lvl_at;
    if (tone_n >= 0) { // the tone, paced as the network would send it
        int due = (int)((now - tone_at) * 8 / 1000);
        due = due > TONE_LEN ? TONE_LEN : due;
        while (tone_n < due) {
            const int k = due - tone_n > 160 ? 160 : due - tone_n;
            audio_rx(tone + tone_n, k);
            tone_n += k;
        }
        if (tone_n >= TONE_LEN && now - tone_at > 1500000) { // its end has played too
            tone_n = -1;
        }
    }
    if (chk_state() != chk_text_drawn) {
        chk_text();
        chk_buttons();
        gfx_flush(118, GFX_H - 118);
    }
    if (now - lvl_at >= 125000) { // 8 Hz, in steps of 5 %
        lvl_at = now;
        const int m = (int)(audio_mic_level() * 20) * 5, sp = (int)(audio_speaker_level() * 20) * 5;
        if (m != chk_mic_drawn || sp != chk_spk_drawn) {
            chk_mic_drawn = m;
            chk_spk_drawn = sp;
            chk_meter(30, &icon_r_mic, "Mic", m);
            chk_meter(74, &icon_r_speaker, "Speaker", sp);
            gfx_flush_rect(CHK_X + CHK_W + 10, 30, GFX_W - 6 - (CHK_X + CHK_W + 10), 84);
        }
    }
    if (video_preview_count() != chk_count && now - cam_at >= 100000) { // 10 Hz at most
        cam_at = now;
        chk_camera();
        gfx_flush_rect(CHK_X, CHK_Y, CHK_W, CHK_H);
    }
}

// ---------------------------------------------------------------------------
// Turn off?

#define ASK_Y 148
#define ASK_H 44

static void draw_ask(void)
{
    gfx_shade(0, BAR_H, GFX_W, GFX_H - BAR_H, 90);
    gfx_round_rect(30, 54, 260, 150, 16, CARD);
    gfx_icon(160 - icon_power_big.w / 2, 63, &icon_power_big, RED);
    text_center(GFX_W / 2, 102, GFX_BIG, WHITE, "Turn off?");
    btn_put(&(btn_t){.id = B_ASK_NO,
                     .x = 40,
                     .y = ASK_Y,
                     .w = 114,
                     .h = ASK_H,
                     .r = 12,
                     .label = "Cancel",
                     .bg = SLATE,
                     .fg = WHITE,
                     .under = CARD,
                     .wide = true});
    btn_put(&(btn_t){.id = B_ASK_OFF,
                     .x = 166,
                     .y = ASK_Y,
                     .w = 114,
                     .h = ASK_H,
                     .r = 12,
                     .label = "Off",
                     .bg = RED,
                     .fg = WHITE,
                     .under = CARD,
                     .wide = true});
}

// Ends the talk (2 s at most), then the backlight, then the power: the AXP2101's REG 10 bit 0, as
// 04-talk's power_off().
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

// ---------------------------------------------------------------------------
// Error

static void error_words(const char *e, const char **title, const char **hint)
{
    if (strstr(e, "the Worker") || strstr(e, "socket") || strstr(e, "no ip")) {
        *title = "Can't reach the server";
        *hint =
            strstr(e, "http 4") ? "The robot's key was refused" : "Check the Wi-Fi and try again";
    } else if (strstr(e, "ICE") || strstr(e, "DTLS") || strstr(e, "SRTP") ||
               strstr(e, "the answer")) {
        *title = "Can't connect the call";
        *hint = "The network may be blocking it";
    } else if (strstr(e, "connection lost")) {
        *title = "The call dropped";
        *hint = "Check the Wi-Fi and try again";
    } else if (strstr(e, "session.started")) {
        *title = "No answer from the assistant";
        *hint = "Try again in a moment";
    } else if (strstr(e, "memory")) {
        *title = "Not enough memory";
        *hint = "Try again, or restart the robot";
    } else {
        *title = "Something went wrong";
        *hint = e;
    }
}

static void draw_error(void)
{
    const int cx = 160, cy = 80;
    gfx_disc(cx, cy, 40, TEAL, 22);
    gfx_ring(cx, cy, 46, 1.2f, TEAL, 60);
    gfx_ring(cx, cy, 54, 1.2f, TEAL, 32);
    gfx_icon(cx - icon_cloud_off.w / 2, cy - icon_cloud_off.h / 2, &icon_cloud_off, TEAL);
    const char *title, *hint;
    error_words(last_err, &title, &hint);
    char t[128];
    snprintf(t, sizeof(t), "%s", title);
    t[gfx_fit(GFX_BIG, t, GFX_W - 8)] = 0;
    text_center(GFX_W / 2, 130, GFX_BIG, WHITE, t);
    snprintf(t, sizeof(t), "%s", hint);
    t[gfx_fit(GFX_TEXT, t, GFX_W - 16)] = 0;
    text_center(GFX_W / 2, 162, GFX_TEXT, GRAY, t);
    button(B_HOME, 0, 2, &icon_home, "Home", CARD, WHITE);
    button(B_RETRY, 1, 2, &icon_retry, "Retry", TEAL, DARK);
}

// ---------------------------------------------------------------------------
// Which screen, and the loop

static screen_t which(void)
{
    if (asking) {
        return S_ASK;
    }
    if (info) {
        return S_INFO;
    }
    const live_state_t s = live_state();
    if (s == LIVE_CONNECTING) {
        return S_CONNECTING;
    }
    if (s == LIVE_TALKING) {
        return live_standby() ? S_STANDBY : S_TALK;
    }
    if (settings) {
        return checking ? S_CHECK : S_SETTINGS;
    }
    // LIVE_CLOSING (after Cancel or End) is already Home: the talk winds down behind it.
    const char *e = live_error();
    if (e[0] && live_error_seq() != error_dismissed) {
        snprintf(last_err, sizeof(last_err), "%s", e);
        return S_ERROR;
    }
    return S_HOME;
}

// What, besides the screen, makes it draw again whole: the buttons' states and the talk's layout.
// Mute and, outside a talk, Camera change only their button: on_button() draws it alone.
static uint32_t layout_key(screen_t s)
{
    return (uint32_t)(s == S_TALK && live_camera_on()) | (uint32_t)(s == S_INFO ? page : 0) << 4 |
           (uint32_t)(s == S_INFO && live_state() == LIVE_TALKING) << 8;
}

static void draw_all(screen_t s)
{
    shown = s;
    n_btns = 0;       // the screen drawn registers its own
    if (s != S_ASK) { // the question goes over what was there
        gfx_rect(0, 0, GFX_W, GFX_H, BG);
        bar_read();
        bar_draw();
    }
    switch (s) {
        case S_HOME:
            draw_home();
            break;
        case S_CONNECTING:
            draw_connecting();
            break;
        case S_TALK:
            draw_talk();
            break;
        case S_STANDBY:
            draw_standby();
            break;
        case S_INFO:
            draw_info();
            break;
        case S_SETTINGS:
            draw_settings();
            break;
        case S_CHECK:
            draw_check();
            break;
        case S_ASK:
            draw_ask();
            break;
        default:
            draw_error();
            break;
    }
    gfx_flush(0, GFX_H);
}

static void on_button(btn_id_t id)
{
    switch (id) {
        case B_CAMERA: {
            const bool cam = !live_camera_on();
            live_camera(cam);
            if (shown !=
                S_TALK) { // in a talk the picture comes and goes: layout_key() draws it all
                btn_set(B_CAMERA, cam ? &icon_cam : &icon_cam_off, "Camera", cam ? TEAL : CARD,
                        cam ? DARK : WHITE);
            }
            break;
        }
        case B_VOLUME:
            vol_step = (vol_step + 1) % 4;
            audio_volume(vol_steps[vol_step]);
            btn_set(B_VOLUME, vol_icons[vol_step], "Volume", CARD, WHITE);
            save_at = esp_timer_get_time() + 3000000; // kept once the taps stop
            break;
        case B_SETTINGS:
            settings = true;
            break;
        case B_INFO:
            info = true;
            break;
        case B_END:
        case B_CANCEL:
            live_stop();
            break;
        case B_MUTE: {
            const bool m = !audio_muted();
            audio_mute(m);
            btn_set(B_MUTE, m ? &icon_mic_off : &icon_mic, m ? "Muted" : "Mute", m ? AMBER : CARD,
                    m ? DARK : WHITE);
            break;
        }
        case B_BACK: // Info, Settings or Check: back where they came from
            if (checking) {
                check_close();
            } else {
                info = false;
                settings_close();
            }
            break;
        case B_CHECK:
            check_open();
            break;
        case B_TONE:
            if (chk_audio && tone_n < 0) {
                tone_n = 0;
                tone_at = esp_timer_get_time();
            }
            break;
        case B_TALK:
            info = false;
            live_start();
            break;
        case B_TURN_OFF:
            asking = esp_timer_get_time();
            break;
        case B_HOME:
            error_dismissed = live_error_seq();
            break;
        case B_RETRY:
            error_dismissed = live_error_seq();
            live_start();
            break;
        case B_ASK_NO:
            asking = 0;
            break;
        case B_ASK_OFF:
            asking = 0;
            power_off();
            break;
        case B_BRIGHT_DOWN:
        case B_BRIGHT_UP:
        case B_VOL_DOWN:
        case B_VOL_UP:
            if (id == B_BRIGHT_DOWN || id == B_BRIGHT_UP) {
                bright += id == B_BRIGHT_UP ? 10 : -10;
                bright = bright < 10 ? 10 : bright > 100 ? 100 : bright;
                tr_lcd_brightness(bright);
            } else {
                vol_step += id == B_VOL_UP ? 1 : -1;
                vol_step = vol_step < 0 ? 0 : vol_step > 3 ? 3 : vol_step;
                audio_volume(vol_steps[vol_step]);
            }
            const int r = id == B_VOL_DOWN || id == B_VOL_UP;
            settings_row(r);
            gfx_flush_rect(4, SET_Y0 + r * SET_DY, GFX_W - 8, SET_H);
            break;
    }
}

// A tap away from the buttons.
static void tap(screen_t s, int x, int y)
{
    if (s == S_HOME) {
        tap_home(x, y);
    } else if (s == S_INFO) {
        tap_info(x, y);
    } else if (s == S_ASK) {
        asking = 0; // outside the question: Cancel
    }
}

#if CONFIG_EVO06_DEBUG
static volatile int show_page = -2; // from ui_show(), for ui_task; -2 none

void ui_show(int p)
{
    show_page = p < 0 ? -1 : p % PAGES;
}

static volatile int show_check = -1; // from ui_check(), for ui_task; -1 none

void ui_check(bool on)
{
    show_check = on;
}
#endif

static void ui_task(void *arg)
{
    bool was_down = false;
    int x0 = 0, y0 = 0, last_x = 0, pressed = -1;
    uint32_t key = 0;
    int64_t second_at = 0, fast_at = 0;
    live_state_t state_was = LIVE_OFF;
    for (;;) {
        if (tr_sleep_asleep()) { // the panel is off: wait for the touch that wakes it, then draw it
                                 // all
            tr_sleep_wait_awake();
            // Awake again on Home: an old Info page or error is no use after a pause.
            was_down = false;
            pressed = -1;
            asking = 0;
            info = false;
            settings_close();
            error_dismissed = live_error_seq();
            shown = S_NONE;
            live_prewarm(); // a tap on Talk is likely now: open the Worker's connection
            continue;
        }
        int x, y;
        const bool down = tr_touch_read(&x, &y);
        if (down && !was_down) {
            x0 = x;
            y0 = y;
            pressed = btn_hit(x, y);
            if (pressed >= 0) {
                btn_show(pressed, true);
            }
        }
        if (down) {
            last_x = x;
        }
        if (!down && was_down) {
            const screen_t s = which();
            const int dx = last_x - x0;
            if (pressed >= 0) {
                btn_show(pressed, false);
                if (abs(dx) < SWIPE && shown == s) {
                    on_button(btns[pressed].id);
                }
            } else if (s == S_INFO && abs(dx) >= SWIPE &&
                       y0 < BTN_Y) { // a swipe: next or previous page
                page = (page + (dx < 0 ? 1 : PAGES - 1)) % PAGES;
            } else if (abs(dx) < SWIPE) {
                tap(s, x0, y0);
            }
            pressed = -1;
        }
        was_down = down;
        // A new talk clears the old error and shows itself.
        const live_state_t st = live_state();
        if (st != state_was) {
            if (st == LIVE_CONNECTING) {
                info = false;
                settings_close();
            }
            state_was = st;
        }
#if CONFIG_EVO06_DEBUG
        if (show_page != -2) {
            info = show_page >= 0;
            page = info ? show_page : page;
            show_page = -2;
        }
        if (show_check != -1) { // as the taps: Settings then Check, or Back twice
            if (show_check) {
                settings = true;
                check_open();
            } else {
                settings_close();
            }
            show_check = -1;
        }
#endif
        const int64_t now = esp_timer_get_time();
        if (asking && now - asking > 5000000) { // no answer: keep it on
            asking = 0;
        }
        const screen_t s = which();
        const uint32_t k = layout_key(s);
        if (s != shown || k != key) {
            key = k;
            pressed = -1; // its button is gone
            draw_all(s);
            second_at = fast_at = now;
        } else {
            if (now - second_at >= 1000000) {
                second_at = now;
                if (s != S_ASK) {
                    bar_tick();
                }
                if (s == S_CHECK) {
                    tr_sleep_activity(); // no sleep while checking
                }
                if (save_at && now >= save_at) {
                    settings_save();
                }
                if (s == S_INFO) {
                    tick_info();
                } else if (s == S_STANDBY) {
                    tick_standby();
                }
            }
            if (s == S_CONNECTING && now - fast_at >= 150000) {
                fast_at = now;
                tick_connecting();
            }
            if (s == S_TALK) {
                tick_talk(now);
            }
            if (s == S_CHECK) {
                tick_check(now);
            }
        }
        // 20 ms while touched, 40 ms in a talk or a check (the bars move 8 times a second), else 50
        // ms.
        vTaskDelay(pdMS_TO_TICKS(down ? 20 : s == S_TALK || s == S_CHECK ? 40 : 50));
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
    pip = heap_caps_malloc(PIP_W * PIP_H * 2, MALLOC_CAP_SPIRAM);
    if (!pip) {
        return ESP_ERR_NO_MEM;
    }
    settings_load();
    audio_volume(vol_steps[vol_step]);
    tr_lcd_brightness(bright);
    // Low priority, on core 0: drawing must not slow the audio or the encoder (core 1). Its stack
    // in PSRAM, to keep internal RAM for talks: this task never writes the flash, and the screen's
    // DMA copies from tr_lcd's own bands, not from this stack.
    return xTaskCreatePinnedToCoreWithCaps(ui_task, "ui", 4096, NULL, 2, NULL, 0,
                                           MALLOC_CAP_SPIRAM) == pdPASS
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
