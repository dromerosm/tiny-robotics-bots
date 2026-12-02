// The status screen. A task draws the whole frame (240 x 135, 63 KB) in one
// buffer and sends it in one go, four times a second while the screen is on.
// Off, the panel sleeps and the backlight is dark.
//
// The text turns with the stick: the IMU says which way is down (tr_stick),
// and the drawing turns each pixel in the buffer. The panel setup never
// changes. Upright, the text has 11 columns instead of 20.
//
// KEY1 shows the status, KEY2 a round bubble level for checking that a
// surface is flat. The same key again turns the screen off.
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
#include <math.h>
#include "font5x7.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "tr_stick.h"

static const char *TAG = "screen";

#define PIN_MOSI       39
#define PIN_SCLK       40
#define PIN_CS         41
#define PIN_DC         45
#define PIN_RST        21
#define PIN_BL         38
#define W              240
#define H              135
#define ON_MS          15000
#define LEVEL_ON_MS    120000
#define FRAME_MS       250
#define LEVEL_FRAME_MS 100
// The bubble level: ring radius, bubble radius, and the tilt that puts the
// bubble at the ring.
#define RING_R   62
#define BUBBLE_R 10
#define FULL_DEG 5.0f
#define FLAT_DEG 0.5f
#define BL_DUTY  160 // of 255

// RGB565 colors
#define BLACK 0x0000
#define WHITE 0xFFFF
#define GREY  0x8410
#define GREEN 0x2E8A
#define AMBER 0xFD20
#define RED   0xE8E4
#define BLUE  0x3D9F

static esp_lcd_panel_handle_t panel;
static uint16_t *frame;
static SemaphoreHandle_t sent;
static TaskHandle_t task;
typedef enum { OFF, STATUS, LEVEL } view_t;
static volatile view_t mode;
static int rot;    // quarter turns, from stick_state_t.rotation
static int lw, lh; // the size the text sees: 240 x 135, or 135 x 240 upright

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

// Circles, on the buffer itself: they look the same at every turn.
static void ring(int cx, int cy, int r, int width, uint16_t c)
{
    const uint16_t v = wire(c);
    const int out = r * r, in = (r - width) * (r - width);
    for (int y = -r; y <= r; y++) {
        for (int x = -r; x <= r; x++) {
            int d = x * x + y * y, px = cx + x, py = cy + y;
            if (d <= out && d > in && px >= 0 && px < W && py >= 0 && py < H) {
                frame[py * W + px] = v;
            }
        }
    }
}

static void line_h(int x0, int x1, int y, uint16_t c)
{
    for (int x = x0; x <= x1; x++) {
        frame[y * W + x] = wire(c);
    }
}

static void line_v(int x, int y0, int y1, uint16_t c)
{
    for (int y = y0; y <= y1; y++) {
        frame[y * W + x] = wire(c);
    }
}

static void turn(int rotation)
{
    rot = rotation;
    lw = rot & 1 ? H : W;
    lh = rot & 1 ? W : H;
}

static void draw_level(void)
{
    static float ax, ay, az;
    static bool started;
    stick_state_t s;
    stick_get(&s);
    turn(s.rotation);
    // A little smoothing: the sensor's noise is about 0.5 degrees.
    if (!started) {
        ax = s.accel[0], ay = s.accel[1], az = s.accel[2];
        started = true;
    }
    ax += 0.4f * (s.accel[0] - ax);
    ay += 0.4f * (s.accel[1] - ay);
    az += 0.4f * (s.accel[2] - az);

    fill(BLACK);
    const int cx = W / 2, cy = H / 2;
    if (!s.imu_ok) {
        text(4, 4, RED, "no motion");
        text(4, 23, RED, "sensor");
        return;
    }
    const float side = sqrtf(ax * ax + ay * ay);
    const float tilt = atan2f(side, az) * 180.0f / (float)M_PI;
    const bool flat = tilt < FLAT_DEG;
    const uint16_t col = flat ? GREEN : tilt < 2.0f ? AMBER : RED;

    ring(cx, cy, RING_R, 2, GREY);
    line_h(cx - RING_R + 4, cx - BUBBLE_R - 8, cy, GREY);
    line_h(cx + BUBBLE_R + 8, cx + RING_R - 4, cy, GREY);
    line_v(cx, cy - RING_R + 4, cy - BUBBLE_R - 8, GREY);
    line_v(cx, cy + BUBBLE_R + 8, cy + RING_R - 4, GREY);
    // The bubble fits in this ring when the surface is flat.
    ring(cx, cy, BUBBLE_R + (int)(FLAT_DEG / FULL_DEG * (RING_R - BUBBLE_R - 2)) + 2, 1, WHITE);

    // The bubble goes to the high side, where the accelerometer points.
    // At turn 0, board +x points up on the screen and +y left.
    float k = 0;
    if (side > 0.0001f) {
        float f = tilt / FULL_DEG;
        k = (f > 1 ? 1 : f) * (RING_R - BUBBLE_R - 2) / side;
    }
    if (az < 0) {
        k = (RING_R - BUBBLE_R - 2) / (side > 0.0001f ? side : 1); // upside down: at the edge
    }
    const int bx = cx - (int)lroundf(ay * k), by = cy - (int)lroundf(ax * k);
    for (int r = BUBBLE_R; r > 0; r -= 2) {
        ring(bx, by, r, 2, col);
    }

    char line[16];
    if (az < 0) {
        snprintf(line, sizeof line, "flip");
    } else {
        snprintf(line, sizeof line, tilt < 10 ? "%.1f" : "%.0f", tilt);
    }
    // The angle in the corners: beside the ring when wide, above and below
    // it when upright.
    if (rot & 1) {
        text(4, 8, col, line);
        text(4 + 11 * (int)strlen(line) + 6, 8, GREY, "deg");
        text(4, lh - 26, col, flat ? "flat" : "");
    } else {
        text(4, 8, col, line);
        text(4, 27, GREY, "deg");
        text(4, lh - 26, col, flat ? "flat" : "");
    }
}

static void draw_status(void)
{
    char line[40];
    stick_state_t s;
    stick_get(&s);
    turn(s.rotation);
    const bool tall = rot & 1;
    fill(BLACK);
    int y = 2;
    const int step = 19;
    // Upright: 11 to 12 characters a line, so shorter words.
    text(4, y, BLUE, tall ? CONFIG_TR_OTA_HOSTNAME : CONFIG_TR_OTA_HOSTNAME ".local");
    y += step;

    esp_netif_ip_info_t ip = {0};
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    wifi_ap_record_t ap;
    if (sta && esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr &&
        esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        snprintf(line, sizeof line, IPSTR, IP2STR(&ip.ip));
        text(tall ? 2 : 4, y, WHITE, line);
        y += step;
        snprintf(line, sizeof line, tall ? "%d dBm" : "Wi-Fi %d dBm", ap.rssi);
        text(4, y, ap.rssi > -70 ? GREEN : AMBER, line);
    } else {
        text(4, y, RED, "no Wi-Fi");
        y += step;
    }
    y += step;
    if (tall) {
        y += step / 2;
    }

    if (s.ok) {
        snprintf(line, sizeof line, tall ? "%d.%02dV %d%%" : "Battery %d.%02dV %d%%",
                 s.battery_mv / 1000, s.battery_mv % 1000 / 10, s.battery_pct);
        text(4, y, s.battery_pct > 20 ? GREEN : s.battery_pct > 10 ? AMBER : RED, line);
        y += step;
        if (tall) {
            text(4, y, WHITE, stick_source_name(s.source));
            if (s.charging) {
                y += step;
                text(4, y, WHITE, "charging");
            }
        } else {
            snprintf(line, sizeof line, "%s%s", stick_source_name(s.source),
                     s.charging ? ", charging" : "");
            text(4, y, WHITE, line);
        }
    } else {
        text(4, y, RED, tall ? "no power" : "no power chip");
        y += step;
    }
    y += step;
    if (tall) {
        y = lh - 2 * step - 2; // the last two lines at the bottom
    }

    int64_t up = esp_timer_get_time() / 1000000;
    if (tall) {
        snprintf(line, sizeof line, "Up %d:%02d:%02d", (int)(up / 3600 % 100), (int)(up / 60 % 60),
                 (int)(up % 60));
    } else {
        snprintf(line, sizeof line, "Up %dh %02dm %02ds", (int)(up / 3600), (int)(up / 60 % 60),
                 (int)(up % 60));
    }
    text(4, y, GREY, line);
    y += step;
    snprintf(line, sizeof line, tall ? "%.10s" : "%.19s", esp_app_get_description()->version);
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
        // Woken by a key (bit 0 KEY1, bit 1 KEY2), or for the next frame.
        uint32_t keys = 0;
        TickType_t wait = mode == LEVEL    ? pdMS_TO_TICKS(LEVEL_FRAME_MS)
                          : mode == STATUS ? pdMS_TO_TICKS(FRAME_MS)
                                           : portMAX_DELAY;
        xTaskNotifyWait(0, UINT32_MAX, &keys, wait);
        int64_t now = esp_timer_get_time() / 1000;
        bool woke = false;
        if (keys) {
            view_t want = keys & 2 ? LEVEL : STATUS;
            if (want == mode) {
                mode = OFF;
                power(false);
                continue;
            }
            woke = mode == OFF;
            mode = want;
            until = now + (want == LEVEL ? LEVEL_ON_MS : ON_MS);
            if (woke) {
                power(true);
            }
        } else if (mode != OFF && now >= until) {
            mode = OFF;
            power(false);
            continue;
        }
        if (mode == LEVEL) {
            draw_level();
        } else {
            draw_status();
        }
        esp_lcd_panel_draw_bitmap(panel, 0, 0, W, H, frame);
        xSemaphoreTake(sent, pdMS_TO_TICKS(200));
        if (woke) {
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
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI3_HOST, &io_cfg, &io),
                        TAG, "IO");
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
    ESP_LOGI(TAG, "ready, off until KEY1 or KEY2");
    return ESP_OK;
}

void screen_key(int key)
{
    if (task && (key == 0 || key == 1)) {
        xTaskNotify(task, 1u << key, eSetBits);
    }
}

const char *screen_mode(void)
{
    return mode == LEVEL ? "level" : mode == STATUS ? "status" : "off";
}
