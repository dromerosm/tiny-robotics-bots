// ui: the screen and the touch, as small as it can be. Two screens, with
// four buttons along the bottom:
//
//   START/STOP   a talk with video
//   CAM          send the camera or not, during a talk
//   FPS          frames per second to send: 1, 2, 4, 6, 8, 10
//   INFO/TALK    the talk screen (the state and the last words of each side)
//                or the info screen (Wi-Fi, battery, light, camera, audio, RAM)
//
// The text uses tr_board's 5x7 font at double size (12 x 16 pixels, 26
// characters a line). Lines are padded to the screen's width, so a shorter
// line clears what was there.
#include "ui.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "live.h"
#include "tr_board.h"
#include "video.h"

#define BG     TR_LCD_RGB(16, 18, 28)
#define BAR    TR_LCD_RGB(30, 60, 120)
#define DIM    TR_LCD_RGB(150, 155, 170)
#define RED    TR_LCD_RGB(240, 80, 70)
#define GREEN  TR_LCD_RGB(70, 200, 110)
#define AMBER  TR_LCD_RGB(240, 180, 60)
#define BTN    TR_LCD_RGB(45, 50, 70)
#define BTN_Y  180
#define BTN_H  60
#define BTN_W  80
#define TOP    26 // first line under the title bar
#define LINE_H 18 // a line at double size, and a gap of 2 pixels
#define COLS   26 // characters a line at double size
#define WORDS  3  // lines for the words of each side
#define FPS_N  6

static const int fps_steps[FPS_N] = {1, 2, 4, 6, 8, 10};
static bool info; // the info screen, not the talk screen

// The text is UTF-8 (the words of the talk): count and cut characters, not
// bytes. A character is one byte that is not 10xxxxxx, and its tail.
static int chars(const char *s)
{
    int n = 0;
    for (; *s; s++) {
        n += (*s & 0xC0) != 0x80;
    }
    return n;
}

static const char *skip(const char *s, int n)
{
    while (*s && n-- > 0) {
        s++;
        while ((*s & 0xC0) == 0x80) {
            s++;
        }
    }
    return s;
}

// One line at double size, cut or padded with spaces to COLS characters.
static void line(int y, uint16_t fg, const char *fmt, ...)
{
    char text[4 * COLS + 1];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    *(char *)skip(text, COLS) = 0;
    const size_t n = strlen(text);
    snprintf(text + n, sizeof(text) - n, "%*s", COLS - chars(text), "");
    tr_lcd_text(4, y, 2, fg, BG, text);
}

// The words of one side after its label, wrapped at spaces, on WORDS lines:
// the last ones if they need more.
static void words(int y, uint16_t fg, const char *who, const char *text)
{
    char all[200];
    snprintf(all, sizeof(all), "%s %s", who, text);
    const char *start[12];
    int len[12], n = 0;
    for (const char *p = all; *p && n < 12;) {
        const char *end = skip(p, COLS);
        if (*end) { // more follows: break at the last space, if there is one
            const char *space = NULL;
            for (const char *q = p; q < end; q++) {
                if (*q == ' ') {
                    space = q;
                }
            }
            if (space && space > p) {
                end = space;
            }
        }
        start[n] = p;
        len[n++] = (int)(end - p);
        p = end;
        while (*p == ' ') {
            p++;
        }
    }
    const int first = n > WORDS ? n - WORDS : 0;
    for (int i = 0; i < WORDS; i++) {
        const int k = first + i;
        line(y + i * LINE_H, fg, "%.*s", k < n ? len[k] : 0, k < n ? start[k] : "");
    }
}

static void button(int i, const char *label, uint16_t fg)
{
    const int x = i * BTN_W;
    tr_lcd_fill_rect(x + 2, BTN_Y, BTN_W - 4, BTN_H - 4, BTN);
    const int len = (int)strlen(label);
    tr_lcd_text(x + (BTN_W - len * 12) / 2, BTN_Y + (BTN_H - 4 - 16) / 2, 2, fg, BTN, label);
}

static void buttons(void)
{
    const live_state_t s = live_state();
    button(0, s == LIVE_OFF ? "START" : "STOP", s == LIVE_OFF ? GREEN : RED);
    button(1, live_camera_on() ? "CAM" : "NO CAM", live_camera_on() ? TR_LCD_WHITE : DIM);
    char fps[12];
    snprintf(fps, sizeof(fps), "%d FPS", video_get_fps());
    button(2, fps, TR_LCD_WHITE);
    button(3, info ? "TALK" : "INFO", AMBER);
}

static void title(void)
{
    tr_lcd_fill_rect(0, 0, TR_LCD_W, 22, BAR);
    tr_lcd_text(4, 3, 2, TR_LCD_WHITE, BAR, info ? "06-video info" : "06-video gpt-live-1.2");
    tr_lcd_fill_rect(0, 22, TR_LCD_W, BTN_Y - 22, BG);
}

static void draw_talk(void)
{
    static const char *names[] = {"off", "connecting", "live", "closing"};
    static const uint16_t colors[] = {DIM, AMBER, GREEN, AMBER};
    const live_state_t s = live_state();
    const char *err = live_error();
    if (err[0]) {
        line(TOP, RED, "%s", err);
    } else {
        line(TOP, colors[s], "%s%s", names[s],
             s == LIVE_TALKING && live_camera_on() ? ", camera on" : "");
    }
    words(TOP + LINE_H + 6, AMBER, "you:", live_heard());
    words(TOP + (WORDS + 1) * LINE_H + 12, GREEN, "bot:", live_said());
}

static void draw_info(int tick)
{
    static tr_power_t power;
    static bool have_power, have_light;
    static int light, near;
    if (tick % 40 == 0) { // the power chip and the light sensor every 2 s
        have_power = tr_power_read(&power) == ESP_OK;
        have_light = tr_light_read(&light, &near) == ESP_OK;
    }
    int y = TOP;
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        line(y, TR_LCD_WHITE, "Wi-Fi %d dBm, channel %d", ap.rssi, ap.primary);
    } else {
        line(y, RED, "Wi-Fi: not connected");
    }
    y += LINE_H;
    esp_netif_ip_info_t ip = {0};
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta && esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr) {
        line(y, DIM, "IP " IPSTR, IP2STR(&ip.ip));
    } else {
        line(y, DIM, "IP none");
    }
    y += LINE_H;
    if (have_power && power.battery) {
        line(y, power.percent < 20 ? RED : TR_LCD_WHITE, "Battery %d%%, %d.%02d V", power.percent,
             power.millivolts / 1000, power.millivolts % 1000 / 10);
        line(y + LINE_H, DIM, "%s%s", power.state, power.usb ? ", USB in" : "");
    } else {
        line(y, DIM, "Battery: none");
        line(y + LINE_H, DIM, "%s", have_power && power.usb ? "USB in" : "");
    }
    y += 2 * LINE_H;
    if (have_light) {
        line(y, TR_LCD_WHITE, "Light %d, camera %.1f fps", light, video_cam_fps());
    } else {
        line(y, TR_LCD_WHITE, "Camera %.1f fps", video_cam_fps());
    }
    y += LINE_H;
    line(y, TR_LCD_WHITE, "Sent %.1f, enc %d ms, mic %.0f%%", video_sent_fps(), video_encode_ms(),
         audio_mic_level() * 100);
    y += LINE_H;
    line(y, TR_LCD_WHITE, "Audio up %d/s, down %d/s", live_audio_tx(), live_audio_rx());
    y += LINE_H;
    line(y, DIM, "RAM %u KB (low %u), PS %u",
         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024,
         (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024,
         (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
}

static void ui_task(void *arg)
{
    tr_lcd_fill(BG);
    title();
    buttons();
    bool was_down = false;
    live_state_t last_state = LIVE_OFF;
    int tick = 0;
    for (;;) {
        int x, y;
        const bool down = tr_touch_read(&x, &y);
        if (down && !was_down && y >= BTN_Y) {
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
                    title();
                    tick = -1; // draw it now, and read the battery
                    break;
            }
            buttons();
        }
        was_down = down;
        if (live_state() != last_state) {
            last_state = live_state();
            buttons();
        }
        if (++tick % 10 == 0) { // every 0.5 s
            info ? draw_info(tick) : draw_talk();
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

esp_err_t ui_start(void)
{
    esp_err_t err = tr_lcd_init();
    if (err != ESP_OK) {
        return err; // no screen (the emulator): the board still works over Wi-Fi
    }
    tr_lcd_brightness(60);
    // Low priority, on core 0: drawing must not slow the AEC or the encoder
    // (core 1). Its stack in internal RAM, as 04-talk's (the screen's SPI).
    return xTaskCreatePinnedToCore(ui_task, "ui", 4096, NULL, 2, NULL, 0) == pdPASS
               ? ESP_OK
               : ESP_ERR_NO_MEM;
}
