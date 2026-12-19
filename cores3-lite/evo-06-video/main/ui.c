// ui: the screen and the touch, as small as it can be. The numbers that
// matter for this evo (camera and sent frames per second, encode time, audio
// packets, free internal RAM) and three buttons:
//
//   START/STOP   a talk with video
//   CAM          send the camera or not, during a talk
//   FPS          frames per second to send: 1, 2, 4, 6, 8, 10
//
// The text uses tr_board's 5x7 font. Lines are padded to the screen's width,
// so a shorter line clears what was there.
#include "ui.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "audio.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "live.h"
#include "tr_board.h"
#include "video.h"

#define BG    TR_LCD_RGB(16, 18, 28)
#define BAR   TR_LCD_RGB(30, 60, 120)
#define DIM   TR_LCD_RGB(150, 155, 170)
#define RED   TR_LCD_RGB(240, 80, 70)
#define GREEN TR_LCD_RGB(70, 200, 110)
#define AMBER TR_LCD_RGB(240, 180, 60)
#define BTN   TR_LCD_RGB(45, 50, 70)
#define BTN_Y 180
#define BTN_H 60
#define COLS  53 // characters per line at scale 1
#define FPS_N 6

static const int fps_steps[FPS_N] = {1, 2, 4, 6, 8, 10};

static void line(int y, uint16_t fg, const char *fmt, ...)
{
    char text[COLS + 1];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    char padded[COLS + 1];
    snprintf(padded, sizeof(padded), "%-*s", COLS, text);
    tr_lcd_text(2, y, 1, fg, BG, padded);
}

// Two lines of words, the end of the text if it is longer.
static void words(int y, uint16_t fg, const char *who, const char *text)
{
    const int room = 2 * COLS - 5;
    const size_t n = strlen(text);
    const char *t = n > (size_t)room ? text + n - room : text;
    char a[COLS + 1];
    snprintf(a, sizeof(a), "%s %s", who, t);
    line(y, fg, "%s", a);
    const size_t first = strlen(a) - strlen(who) - 1;
    line(y + 10, fg, "%s", strlen(t) > first ? t + first : "");
}

static void button(int x, int w, const char *label, uint16_t fg)
{
    tr_lcd_fill_rect(x + 2, BTN_Y, w - 4, BTN_H - 4, BTN);
    const int len = (int)strlen(label);
    tr_lcd_text(x + (w - len * 12) / 2, BTN_Y + (BTN_H - 4 - 16) / 2, 2, fg, BTN, label);
}

static void buttons(void)
{
    const live_state_t s = live_state();
    button(0, 128, s == LIVE_OFF ? "START" : "STOP", s == LIVE_OFF ? GREEN : RED);
    button(128, 96, live_camera_on() ? "CAM" : "NO CAM", live_camera_on() ? TR_LCD_WHITE : DIM);
    char fps[12];
    snprintf(fps, sizeof(fps), "%d FPS", video_get_fps());
    button(224, 96, fps, TR_LCD_WHITE);
}

static void draw(void)
{
    static const char *names[] = {"OFF", "CONNECTING", "LIVE", "CLOSING"};
    static const uint16_t colors[] = {DIM, AMBER, GREEN, AMBER};
    const live_state_t s = live_state();
    char head[32];
    snprintf(head, sizeof(head), "%-12s", names[s]);
    tr_lcd_text(4, 26, 2, colors[s], BG, head);
    const char *err = live_error();
    line(46, RED, "%s", err);
    line(60, TR_LCD_WHITE, "camera %4.1f fps  sent %4.1f/%d  encode %d ms", video_cam_fps(),
         video_sent_fps(), video_get_fps(), video_encode_ms());
    line(72, TR_LCD_WHITE, "audio out %d/s in %d/s  voice %3.0f%%  mic %3.0f%%", live_audio_tx(),
         live_audio_rx(), audio_level() * 100, audio_mic_level() * 100);
    line(84, DIM, "RAM internal %u KB (lowest %u)  PSRAM %u KB",
         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024,
         (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024,
         (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
    words(104, AMBER, "you:", live_heard());
    words(130, GREEN, "bot:", live_said());
}

static void ui_task(void *arg)
{
    tr_lcd_fill(BG);
    tr_lcd_fill_rect(0, 0, TR_LCD_W, 22, BAR);
    tr_lcd_text(4, 3, 2, TR_LCD_WHITE, BAR, "06-video gpt-live-1.2");
    buttons();
    bool was_down = false;
    live_state_t last_state = LIVE_OFF;
    int tick = 0;
    for (;;) {
        int x, y;
        const bool down = tr_touch_read(&x, &y);
        if (down && !was_down && y >= BTN_Y) {
            if (x < 128) {
                live_state() == LIVE_OFF ? live_start() : live_stop();
            } else if (x < 224) {
                live_camera(!live_camera_on());
            } else {
                int i = 0;
                while (i < FPS_N && fps_steps[i] != video_get_fps()) {
                    i++;
                }
                video_set_fps(fps_steps[(i + 1) % FPS_N]);
            }
            buttons();
        }
        was_down = down;
        if (live_state() != last_state) {
            last_state = live_state();
            buttons();
        }
        if (++tick % 10 == 0) { // every 0.5 s
            draw();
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
