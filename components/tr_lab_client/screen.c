// The screen of the lab client. KEY2 (the side button) picks a test: all
// profiles, auto, or one profile. The screen shows it with its last result
// (auth, cipher, PMF, PWE, address, RSSI, times or the failure); for "all",
// a table. KEY1 (the blue button) starts it. While it runs, the screen shows
// each step and the last try.
//
// It wakes only on a key and sleeps after a minute without one, also while
// a test runs. A change redraws it only while it is lit. Panel settings
// come from M5Stack's M5GFX, as in 01-ota; the font is tr_board's 5x7.
#include "screen.h"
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
#include "esp_timer.h"
#include "font5x7.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lab.h"
#include "probe_io.h"

static const char *TAG = "screen";

#define PIN_MOSI 39
#define PIN_SCLK 40
#define PIN_CS   41
#define PIN_DC   45
#define PIN_RST  21
#define PIN_BL   38
#define W        240
#define H        135
#define ON_MS    60000
#define BL_DUTY  160 // of 255

// RGB565 colors
#define BLACK 0x0000
#define WHITE 0xFFFF
#define GREY  0x8410
#define GREEN 0x2E8A
#define AMBER 0xFD20
#define RED   0xE8E4
#define BLUE  0x3D9F

#define WAKE   BIT0
#define KEY1   BIT1
#define KEY2   BIT2
#define CHANGE BIT3

static esp_lcd_panel_handle_t panel;
static uint16_t *frame;
static SemaphoreHandle_t sent;
static TaskHandle_t task;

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

// Text at scale 2 (12-pixel cells, 20 letters a line) or 1 (6 pixels, 40).
static void text(int x, int y, int scale, uint16_t c, const char *s)
{
    const int cell = 6 * scale;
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
                    for (int dx = 0; dx < scale; dx++) {
                        const int px = x + col * scale + dx, py = y + row * scale + dy;
                        if (px < W && py < H) {
                            frame[py * W + px] = v;
                        }
                    }
                }
            }
        }
    }
}

// The menu of KEY2: every profile, all of them, and auto. Without the AP
// token the stick cannot switch profiles, so only auto is there.
static int menu[16];
static int menu_n;

static void make_menu(bool can_run)
{
    menu_n = 0;
#ifdef CONFIG_TR_LAB_PROBE
    menu[menu_n++] = LAB_PROBE_TEST;
    return;
#endif
    if (can_run) {
        menu[menu_n++] = LAB_ALL;
    }
    menu[menu_n++] = LAB_AUTO;
    if (LAB_TLS) {
        menu[menu_n++] = LAB_TLS_TEST;
    }
    if (can_run) {
        menu[menu_n++] = LAB_NEG_TEST;
    }
    for (int i = 0; can_run && i < lab_profile_count(); i++) {
        menu[menu_n++] = i;
    }
}

static const char *title_of(int which)
{
    const lab_profile_t *p = lab_profile(which);
    return p                       ? p->label
           : which == LAB_ALL      ? "All profiles"
           : which == LAB_TLS_TEST ? "TLS"
           : which == LAB_NEG_TEST ? "Negative"
                                   : "Auto";
}

// One try in four lines from y: verdict and auth, cipher, PMF and PWE,
// address and RSSI, times or the failure.
static int draw_result(const lab_result_t *r, int y)
{
    const lab_profile_t *p = lab_profile(r->profile);
    const int step = 19;
    char line[48];
    if (!r->done) {
        text(4, y, 2, GREY, "not tried yet");
        return y + step;
    }
    const bool ok = lab_passed(r);
    snprintf(line, sizeof line, "%s %s", ok ? "PASS" : "FAIL", r->joined ? r->auth : "");
    text(4, y, 2, ok ? GREEN : RED, line);
    y += step;
    if (r->joined) {
        char cipher[12];
        snprintf(cipher, sizeof cipher, "%.*s", (int)strcspn(r->cipher, "/"), r->cipher);
        if (p) {
            snprintf(line, sizeof line, "%s PMF %s %s", cipher, p->pmf_required ? "req" : "opt",
                     p->min == LAB_MIN_WPA3 ? lab_pwe_name(p->pwe) : "");
        } else {
            snprintf(line, sizeof line, "%s", cipher);
        }
        text(4, y, 2, WHITE, line);
        y += step;
    }
    if (r->got_ip) {
        const uint8_t *b = (const uint8_t *)&r->ip;
        snprintf(line, sizeof line, "%u.%u.%u.%u %d", b[0], b[1], b[2], b[3], r->rssi);
        text(4, y, 2, r->rssi > -70 ? GREEN : AMBER, line);
        y += step;
        snprintf(line, sizeof line, "join %u ip %u ms", (unsigned)r->join_ms, (unsigned)r->ip_ms);
        text(4, y, 2, WHITE, line);
        y += step;
    }
    if (r->why[0]) {
        text(4, y, 2, RED, r->why);
        y += step;
    }
    return y;
}

// A test runs: what it is, the step, the time, and the last try.
static void draw_busy(const lab_state_t *s)
{
    char line[48];
    fill(BLACK);
    if (s->test == LAB_ALL) {
        snprintf(line, sizeof line, "All %d/%d  %d ok", s->step, s->steps, s->ok);
    } else if (s->test == LAB_TLS_TEST) {
        snprintf(line, sizeof line, "TLS %d/%d", s->step, s->steps);
    } else if (s->test == LAB_NEG_TEST) {
        snprintf(line, sizeof line, "Neg %d/%d  %d ok", s->step, s->steps, s->ok);
    } else {
        snprintf(line, sizeof line, "%s", title_of(s->test));
    }
    text(4, 2, 2, BLUE, line);
    text(4, 21, 2, AMBER, s->note);
    const int secs = (int)((esp_timer_get_time() / 1000 - s->started_ms) / 1000);
    snprintf(line, sizeof line, "%d s", secs);
    text(4, 40, 2, GREY, line);
    if (s->last.done && s->step > 1 && s->test == LAB_ALL) {
        snprintf(line, sizeof line, "%s:", lab_test_name(s->last.profile));
        text(4 + 6 * 12, 40, 2, GREY, line);
        draw_result(&s->last, 59);
    }
}

// The table of the last run over all profiles, in the small font.
static void draw_table(const lab_state_t *s)
{
    char line[48];
    static lab_result_t rows[16];
    const int n = lab_rows(rows, 16);
    snprintf(line, sizeof line, "All: %d of %d ok   blue: run again", s->run_ok, s->run_n);
    text(2, 1, 1, s->run_ok == s->run_n ? GREEN : AMBER, line);
    for (int i = 0; i < n; i++) {
        lab_row(&rows[i], line, sizeof line);
        text(2, 12 + i * 9, 1, lab_passed(&rows[i]) ? WHITE : RED, line);
    }
}

// TLS: the four cases against the AP, with the handshake times.
static void draw_tls(void)
{
    char line[48];
    text(4, 2, 2, BLUE, "TLS");
    text(4 + 4 * 12, 2, 2, GREY, "443 / 8443");
    lab_tls_result_t t[4];
    const int n = lab_tls_rows(t, 4);
    for (int i = 0; i < n; i++) {
        const lab_tls_case_t *c = lab_tls_case(i);
        lab_tls_row(c, &t[i], line, sizeof line);
        const uint16_t color = !t[i].done ? GREY : lab_tls_as_expected(c, &t[i]) ? GREEN : RED;
        text(4, 28 + i * 14, 1, color, line);
    }
    text(4, H - 19, 2, GREY, "side: next blue: go");
}

// Negative joins: each case, and whether it ended as it should.
static void draw_neg(void)
{
    char line[48];
    text(4, 2, 2, BLUE, "Negative");
    text(4, 21, 2, GREY, "should not join");
    static lab_result_t r[8];
    const int n = lab_neg_rows(r, 8);
    for (int i = 0; i < n; i++) {
        const lab_neg_case_t *c = lab_neg_case(i);
        lab_neg_row(c, &r[i], line, sizeof line);
        const uint16_t color = !r[i].done ? GREY : lab_neg_as_expected(c, &r[i]) ? GREEN : RED;
        text(4, 42 + i * 11, 1, color, line);
    }
    text(4, H - 19, 2, GREY, "side: next blue: go");
}

// Idle: the test KEY2 picked, what it does, and its last result.
static void draw_pick(const lab_state_t *s, int which)
{
    char line[48];
    fill(BLACK);
    if (which == LAB_ALL && s->has_run) {
        draw_table(s);
        return;
    }
    if (which == LAB_TLS_TEST) {
        draw_tls();
        return;
    }
    if (which == LAB_NEG_TEST) {
        draw_neg();
        return;
    }
    text(4, 2, 2, BLUE, title_of(which));
    const char *what = which == LAB_ALL    ? "12 profiles, 4 min"
                       : which == LAB_AUTO ? "join, AP as it is"
                                           : "AP to it, then join";
    text(4, 21, 2, GREY, what);
    int y = 40;
    if (which == LAB_AUTO) {
        if (s->last.profile == LAB_AUTO) {
            y = draw_result(&s->last, y);
        } else {
            text(4, y, 2, GREY, "not tried yet");
        }
    } else if (which != LAB_ALL) {
        static lab_result_t rows[16];
        lab_rows(rows, 16);
        y = draw_result(&rows[which], y);
    }
    snprintf(line, sizeof line, "side: next blue: go");
    text(4, H - 19, 2, GREY, line);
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
    bool on = false;
    int sel = 0;
#ifdef CONFIG_TR_LAB_PROBE
    int row = -1;
#endif
    int64_t until = 0;
    for (;;) {
        uint32_t ev = 0;
        xTaskNotifyWait(0, UINT32_MAX, &ev, on ? pdMS_TO_TICKS(1000) : portMAX_DELAY);
        const int64_t now = esp_timer_get_time() / 1000;
        lab_state_t s;
        lab_get(&s);
        if (!menu_n) {
            make_menu(s.can_run);
        }

        if (ev & (KEY1 | KEY2) && !on) {
            ev = WAKE; // a key on a dark screen only wakes it
        } else if (!on && !(ev & WAKE)) {
            continue; // a change on a dark screen: wait for a key
        } else if (ev & KEY2 && !s.busy) {
#ifdef CONFIG_TR_LAB_PROBE
            row++;
#endif
            sel = (sel + 1) % menu_n;
        } else if (ev & KEY1 && !s.busy) {
            lab_test(menu[sel]);
        }
        if (ev & (KEY1 | KEY2 | WAKE)) {
            until = now + ON_MS;
        }
        if (on && now >= until) {
            power(false);
            on = false;
            continue;
        }
        if (!on && !ev) {
            continue;
        }
        const bool woke = !on;
        if (woke) {
            power(true);
            on = true;
        }
        lab_get(&s); // a key may have started a test
#ifdef CONFIG_TR_LAB_PROBE
        if (menu[sel] == LAB_PROBE_TEST) {
            char latest[120];
            row = probe_status(s.busy ? -1 : row, latest, sizeof latest);
            fill(BLACK);
            text(4, 3, 2, BLUE, "CoreS3 lab probe");
            text(4, 30, 1, WHITE, s.note);
            for (int i = 0; i < 3 && i * 38 < strlen(latest); i++) {
                char line[39];
                snprintf(line, sizeof line, "%.38s", latest + i * 38);
                text(4, 52 + i * 12, 1, AMBER, line);
            }
            text(4, 114, 1, GREY, s.busy ? "Running" : "Blue: run   Side: result   Web: /lab");
        } else
#endif
            if (s.busy) {
            draw_busy(&s);
        } else {
            draw_pick(&s, menu[sel]);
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
    // Sideways, as in 01-ota: the picture sits 40 and 53 pixels into the
    // panel's 240 x 320 memory.
    esp_lcd_panel_swap_xy(panel, true);
    esp_lcd_panel_mirror(panel, true, false);
    esp_lcd_panel_set_gap(panel, 40, 53);
    power(false);

    xTaskCreate(screen_task, "screen", 4096, NULL, 4, &task);
    xTaskNotify(task, WAKE, eSetBits);
    return ESP_OK;
}

void screen_key(int key)
{
    if (task && (key == 0 || key == 1)) {
        xTaskNotify(task, key == 0 ? KEY1 : KEY2, eSetBits);
    }
}

void screen_changed(void)
{
    if (task) {
        xTaskNotify(task, CHANGE, eSetBits);
    }
}
