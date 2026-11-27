// The status screen. A task draws the whole frame (240 x 135, 63 KB) in one
// buffer and sends it in one go, once a second while the screen is on. Off,
// the panel sleeps and the backlight is dark.
//
// Panel settings (offsets, colors inverted, backlight on G38) come from
// M5Stack's M5GFX. The font is tr_board's 5x7, drawn at twice its size.
#include "screen.h"
#include <stdio.h>
#include <string.h>
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "font5x7.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "stick.h"

static const char *TAG = "screen";

#define PIN_MOSI 39
#define PIN_SCLK 40
#define PIN_CS 41
#define PIN_DC 45
#define PIN_RST 21
#define PIN_BL 38
#define W 240
#define H 135
#define ON_MS 15000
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
static volatile bool on;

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

static void text(int x, int y, uint16_t c, const char *s)
{
    const int scale = 2, cell = 6 * scale;
    const uint16_t v = wire(c);
    for (; *s && x + 5 * scale <= W; s++, x += cell) {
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
                    int py = y + row * scale + dy;
                    if (py < 0 || py >= H) {
                        continue;
                    }
                    for (int dx = 0; dx < scale; dx++) {
                        frame[py * W + x + col * scale + dx] = v;
                    }
                }
            }
        }
    }
}

static void draw_status(void)
{
    char line[40];
    stick_state_t s;
    stick_get(&s);
    fill(BLACK);
    int y = 2;
    const int step = 19;
    text(4, y, BLUE, CONFIG_TR_OTA_HOSTNAME ".local");
    y += step;

    esp_netif_ip_info_t ip = {0};
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    wifi_ap_record_t ap;
    if (sta && esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        snprintf(line, sizeof line, IPSTR, IP2STR(&ip.ip));
        text(4, y, WHITE, line);
        y += step;
        snprintf(line, sizeof line, "Wi-Fi %d dBm", ap.rssi);
        text(4, y, ap.rssi > -70 ? GREEN : AMBER, line);
    } else {
        text(4, y, RED, "no Wi-Fi");
        y += step;
    }
    y += step;

    if (s.ok) {
        snprintf(line, sizeof line, "Battery %d.%02dV %d%%", s.battery_mv / 1000, s.battery_mv % 1000 / 10,
                 s.battery_pct);
        text(4, y, s.battery_pct > 20 ? GREEN : s.battery_pct > 10 ? AMBER : RED, line);
        y += step;
        snprintf(line, sizeof line, "%s%s", stick_source_name(s.source), s.charging ? ", charging" : "");
        text(4, y, WHITE, line);
    } else {
        text(4, y, RED, "no power chip");
        y += step;
    }
    y += step;

    int64_t up = esp_timer_get_time() / 1000000;
    snprintf(line, sizeof line, "Up %dh %02dm %02ds", (int)(up / 3600), (int)(up / 60 % 60), (int)(up % 60));
    text(4, y, GREY, line);
    y += step;
    snprintf(line, sizeof line, "%.19s", esp_app_get_description()->version);
    text(4, y, GREY, line);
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
    int64_t until = 0;
    for (;;) {
        // Woken by a press, or every second while on.
        bool pressed = ulTaskNotifyTake(pdTRUE, on ? pdMS_TO_TICKS(1000) : portMAX_DELAY) > 0;
        int64_t now = esp_timer_get_time() / 1000;
        if (pressed && on) {
            on = false;
            power(false);
            continue;
        }
        if (pressed) {
            on = true;
            until = now + ON_MS;
            power(true);
        } else if (now >= until) {
            on = false;
            power(false);
            continue;
        }
        draw_status();
        esp_lcd_panel_draw_bitmap(panel, 0, 0, W, H, frame);
        xSemaphoreTake(sent, pdMS_TO_TICKS(200));
        if (pressed) {
            backlight(true); // after the first frame, so the old picture never shows
        }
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
    ESP_LOGI(TAG, "ready, off until KEY1");
    return ESP_OK;
}

void screen_toggle(void)
{
    if (task) {
        xTaskNotifyGive(task);
    }
}

bool screen_is_on(void)
{
    return on;
}
