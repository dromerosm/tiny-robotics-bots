// The screen of the remote. It is on while remote mode is on, and shows
// whether the robot follows (KEY1 held), the stick's tilt as a dot in a
// square, the angles and how many messages went out.
//
// The drawing and the panel setup are the same as in 01-ota's screen.c
// (panel settings from M5Stack's M5GFX, tr_board's 5x7 font at twice its
// size). The view is always upright, with the stick's nose at the top.
#include "screen.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_log.h"
#include "font5x7.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "remote.h"
#include "tr_remote.h"

static const char *TAG = "screen";

#define PIN_MOSI 39
#define PIN_SCLK 40
#define PIN_CS 41
#define PIN_DC 45
#define PIN_RST 21
#define PIN_BL 38
#define W 240
#define H 135
#define FRAME_MS 100
#define CHECK_MS 200 // how often an off screen looks at remote mode
// The tilt square: half its side in pixels, and the angle at its edge.
#define BOX_R 60
#define BOX_DEG 45.0f
// tr_stick's turn 3: board +y (the nose) up, +x right.
#define UPRIGHT 3
#define BL_DUTY 160 // of 255

// RGB565 colors
#define BLACK 0x0000
#define WHITE 0xFFFF
#define GREY 0x8410
#define GREEN 0x2E8A
#define AMBER 0xFD20
#define RED 0xE8E4
#define BLUE 0x3D9F

static esp_lcd_panel_handle_t panel;
static uint16_t *frame;
static SemaphoreHandle_t sent;
static TaskHandle_t task;
static int rot;     // quarter turns, as stick_state_t.rotation
static int lw, lh;  // the size the text sees: 240 x 135, or 135 x 240 upright

static bool on_sent(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(sent, &woken);
    return woken == pdTRUE;
}

// The panel takes the high byte first.
static inline uint16_t wire(uint16_t c)
{
    return c >> 8 | c << 8;
}

static void fill(uint16_t c)
{
    const uint16_t v = wire(c);
    for (int i = 0; i < W * H; i++) {
        frame[i] = v;
    }
}

// One pixel, from turned coordinates to the buffer.
static inline void plot(int x, int y, uint16_t v)
{
    if (x < 0 || y < 0 || x >= lw || y >= lh) {
        return;
    }
    int px, py;
    switch (rot) {
    case 1:
        px = W - 1 - y;
        py = x;
        break;
    case 2:
        px = W - 1 - x;
        py = H - 1 - y;
        break;
    case 3:
        px = y;
        py = H - 1 - x;
        break;
    default:
        px = x;
        py = y;
        break;
    }
    frame[py * W + px] = v;
}

static void text(int x, int y, uint16_t c, const char *s)
{
    // Upright there is less room: one pixel between letters, not two.
    const int scale = 2, cell = lw < W ? 11 : 12;
    const uint16_t v = wire(c);
    for (; *s && x + 5 * scale <= lw; s++, x += cell) {
        unsigned char ch = (unsigned char)*s;
        if (ch < FONT_FIRST || ch > FONT_LAST) {
            ch = '?';
        }
        const uint8_t *g = &font5x7[(ch - FONT_FIRST) * 5];
        for (int col = 0; col < 5; col++) {
            for (int row = 0; row < 8; row++) {
                if (!(g[col] >> row & 1)) {
                    continue;
                }
                for (int dy = 0; dy < scale; dy++) {
                    for (int dx = 0; dx < scale; dx++) {
                        plot(x + col * scale + dx, y + row * scale + dy, v);
                    }
                }
            }
        }
    }
}

static void turn(int rotation)
{
    rot = rotation;
    lw = rot & 1 ? H : W;
    lh = rot & 1 ? W : H;
}

static void draw_remote(const remote_state_t *r)
{
    turn(UPRIGHT);
    fill(BLACK);
    char line[16];
    text(4, 4, BLUE, "StackChan");
    if (r->live) {
        text(4, 24, GREEN, "live");
    } else {
        text(4, 24, AMBER, "hold KEY1");
    }

    // The square, in the turned frame: lw x lh is 135 x 240.
    const int cx = lw / 2, cy = 112;
    const uint16_t frame_c = r->live ? GREEN : GREY;
    for (int i = -BOX_R; i <= BOX_R; i++) {
        plot(cx + i, cy - BOX_R, wire(frame_c));
        plot(cx + i, cy + BOX_R, wire(frame_c));
        plot(cx - BOX_R, cy + i, wire(frame_c));
        plot(cx + BOX_R, cy + i, wire(frame_c));
        if (i % 4 == 0) {
            plot(cx + i, cy, wire(GREY));
            plot(cx, cy + i, wire(GREY));
        }
    }
    // The dot rolls like a marble to the low side: right for roll to the
    // right, up (to the nose) for nose down.
    float fx = r->roll / BOX_DEG, fy = -r->pitch / BOX_DEG;
    fx = fx > 1 ? 1 : fx < -1 ? -1 : fx;
    fy = fy > 1 ? 1 : fy < -1 ? -1 : fy;
    const int dx = cx + (int)lroundf(fx * (BOX_R - 6)), dy = cy - (int)lroundf(fy * (BOX_R - 6));
    const uint16_t dot = wire(r->live ? GREEN : WHITE);
    for (int y = -5; y <= 5; y++) {
        for (int x = -5; x <= 5; x++) {
            if (x * x + y * y <= 25) {
                plot(dx + x, dy + y, dot);
            }
        }
    }

    snprintf(line, sizeof line, "R %+4.0f", r->roll);
    text(4, 180, WHITE, line);
    snprintf(line, sizeof line, "P %+4.0f", r->pitch);
    text(4, 199, WHITE, line);
    snprintf(line, sizeof line, r->failed ? "err %lu" : "%lu", (unsigned long)(r->failed ? r->failed : r->sent));
    text(4, 220, r->failed ? RED : GREY, line);
}

static void backlight(bool lit)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, lit ? BL_DUTY : 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

static void power(bool wake)
{
    if (wake) {
        esp_lcd_panel_disp_sleep(panel, false);
        esp_lcd_panel_disp_on_off(panel, true);
    } else {
        backlight(false);
        esp_lcd_panel_disp_on_off(panel, false);
        esp_lcd_panel_disp_sleep(panel, true);
    }
}

static void screen_task(void *arg)
{
    bool lit = false;
    for (;;) {
        remote_state_t r;
        remote_get(&r);
        if (!r.on) {
            if (lit) {
                power(false);
                lit = false;
            }
            vTaskDelay(pdMS_TO_TICKS(CHECK_MS));
            continue;
        }
        const bool woke = !lit;
        if (woke) {
            power(true);
            lit = true;
        }
        draw_remote(&r);
        esp_lcd_panel_draw_bitmap(panel, 0, 0, W, H, frame);
        xSemaphoreTake(sent, pdMS_TO_TICKS(200));
        if (woke) {
            backlight(true); // after the first frame, so the old picture never shows
        }
        vTaskDelay(pdMS_TO_TICKS(FRAME_MS));
    }
}

esp_err_t screen_start(void)
{
    sent = xSemaphoreCreateBinary();
    frame = heap_caps_malloc(W * H * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    ESP_RETURN_ON_FALSE(sent && frame, ESP_ERR_NO_MEM, TAG, "no memory for the frame");

    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 1000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "backlight");
    const ledc_channel_config_t ch = {
        .gpio_num = PIN_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ch), TAG, "backlight");

    const spi_bus_config_t spi = {
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = W * H * 2,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI3_HOST, &spi, SPI_DMA_CH_AUTO), TAG, "SPI");
    esp_lcd_panel_io_handle_t io;
    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = PIN_CS,
        .dc_gpio_num = PIN_DC,
        .spi_mode = 0,
        .pclk_hz = 40 * 1000 * 1000,
        .trans_queue_depth = 4,
        .on_color_trans_done = on_sent,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI3_HOST, &io_cfg, &io), TAG, "IO");
    const esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(io, &dev, &panel), TAG, "panel");
    esp_lcd_panel_reset(panel);
    esp_lcd_panel_init(panel);
    esp_lcd_panel_invert_color(panel, true);
    // Sideways: 240 wide, 135 high. The panel's memory is 240 x 320, so the
    // picture sits 40 pixels in on the long side. On the short side it is 52
    // on one edge and 53 on the other: with 52 here, the last row was noise.
    esp_lcd_panel_swap_xy(panel, true);
    esp_lcd_panel_mirror(panel, true, false);
    esp_lcd_panel_set_gap(panel, 40, 53);
    power(false);

    xTaskCreate(screen_task, "screen", 3072, NULL, 4, &task);
    ESP_LOGI(TAG, "ready, off until remote mode");
    return ESP_OK;
}

