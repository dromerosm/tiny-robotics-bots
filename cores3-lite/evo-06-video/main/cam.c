#include "cam.h"
#include "esp_cam_ctlr.h"
#include "esp_cam_ctlr_dvp.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "gc0308_init.h"
#include <string.h>

#define CAM_ADDR 0x21
#include "tr_board.h"                   // AW9523 P1_0 (camera reset), shared with the screen and audio
#define MAXF (CAM_W * CAM_H * 2)
#define GUARD 4096                      // room past the frame, to see a sensor that sends too much
#define FILL 0xA5

// A 512x384 window centred on the 640x480 array (80% of the field), the ISP subsample 1/2, then the ISP output
// crop to exactly 256x192 (the subsample leaves a few extra rows and columns: at 320x240 it sent 156288 bytes
// instead of 153600 without it, measured). Subsample register P1:0x54 as in Espressif's esp32-camera driver.
#define WIN_W (CAM_W * 2)
#define WIN_H (CAM_H * 2)

static i2c_master_dev_handle_t cam;
static esp_cam_ctlr_handle_t ctlr;
static SemaphoreHandle_t frame_done;

// Two buffers in turn. A frame asked for is held: the DMA only writes the other buffer until the next request.
static uint8_t *bufs[2];
static int64_t ends[2];
static volatile int wr, held = -1, want;
static volatile uint32_t seq;

static bool IRAM_ATTR on_new_trans(esp_cam_ctlr_handle_t h, esp_cam_ctlr_trans_t *t, void *u)
{
    t->buffer = bufs[wr];
    t->buflen = MAXF;
    return false;
}

static bool IRAM_ATTR on_finished(esp_cam_ctlr_handle_t h, esp_cam_ctlr_trans_t *t, void *u)
{
    BaseType_t woke = pdFALSE;
    int idx = (t->buffer == bufs[1]);
    ends[idx] = esp_timer_get_time();
    seq++;
    if (want && --want == 0) { held = idx; xSemaphoreGiveFromISR(frame_done, &woke); }
    wr = (held >= 0) ? !held : !idx;
    return woke == pdTRUE;
}

static int reg_write(i2c_master_dev_handle_t d, uint8_t r, uint8_t v)
{
    uint8_t b[2] = { r, v };
    return i2c_master_transmit(d, b, 2, 50) == ESP_OK ? 0 : -1;
}

static int reg_read(i2c_master_dev_handle_t d, uint8_t r, uint8_t *v)
{
    return i2c_master_transmit_receive(d, &r, 1, v, 1, 50) == ESP_OK ? 0 : -1;
}

static int write_list(const uint8_t (*l)[2], size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (reg_write(cam, l[i][0], l[i][1])) return -1;
    return 0;
}

// Our settings on top of the vendor table (which leaves page 0 selected).
static const uint8_t cam_mode[][2] = {
    {0x24, 0xa2},                       // YUV422 as Y Cb Y Cr
    // The vendor table caps exposure at 625 lines (one frame) at every level. Rooms are often dim: let the
    // AEC use up to 3 frames' worth; the frame rate drops only when it needs the long levels.
    {0xe4, 0x02}, {0xe5, 0x71}, {0xe6, 0x04}, {0xe7, 0xe2}, {0xe8, 0x07}, {0xe9, 0x53}, {0xea, 0x09}, {0xeb, 0xc4},
    {0xec, 0x20},
};

#define R0 ((480 - WIN_H) / 2)
#define C0 ((640 - WIN_W) / 2)
static const uint8_t cam_size[][2] = {
    {0x05, R0 >> 8}, {0x06, R0 & 0xff}, {0x07, C0 >> 8}, {0x08, C0 & 0xff},
    {0x09, (WIN_H + 8) >> 8}, {0x0a, (WIN_H + 8) & 0xff}, {0x0b, (WIN_W + 8) >> 8}, {0x0c, (WIN_W + 8) & 0xff},
    {0x46, 0x80}, {0x47, 0x00}, {0x48, 0x00},
    {0x49, CAM_H >> 8}, {0x4a, CAM_H & 0xff}, {0x4b, CAM_W >> 8}, {0x4c, CAM_W & 0xff},
    {0xfe, 0x01},
    {0x53, 0x83}, {0x54, 0x22}, {0x55, 0x03}, {0x56, 0x00}, {0x57, 0x00}, {0x58, 0x00}, {0x59, 0x00},
    {0xfe, 0x00},
    {0x25, 0x0f},                       // data, pclk, hsync, vsync outputs on
};

// The camera drives VSYNC on GPIO46 and PCLK on GPIO45, both strapping pins: it must be off at any chip reset.
void gcam_stop(void)
{
    if (ctlr) { esp_cam_ctlr_stop(ctlr); esp_cam_ctlr_disable(ctlr); esp_cam_ctlr_del(ctlr); ctlr = NULL; }
    reg_write(cam, 0xfe, 0x00);
    reg_write(cam, 0x25, 0x00);         // outputs off
    tr_board_aw9523_off(0, 0x01);       // P1_0 low: camera held in reset
    held = -1;
    want = 0;
}

int gcam_init(i2c_master_bus_handle_t bus)
{
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .scl_speed_hz = 400000 };
    dc.device_address = CAM_ADDR;
    if (i2c_master_bus_add_device(bus, &dc, &cam) != ESP_OK) return -1;
    gcam_stop();
    for (int i = 0; i < 2; i++)
        if (!(bufs[i] = heap_caps_aligned_alloc(64, MAXF + GUARD, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA))) return -1;
    frame_done = xSemaphoreCreateBinary();
    return frame_done ? 0 : -1;
}

int gcam_start(void)
{
    uint8_t id = 0;
    gcam_stop();
    if (tr_board_aw9523_on(0, 0x01) != ESP_OK) return -1;
    vTaskDelay(pdMS_TO_TICKS(20));
    if (reg_write(cam, 0xfe, 0x00) || reg_read(cam, 0x00, &id) || id != 0x9b) return -1;
    // Out of reset the sensor is not usable (analog powered down, no gamma, no AEC): soft reset, then the
    // vendor start-up table, which also turns AEC and AWB on.
    reg_write(cam, 0xfe, 0x80);
    vTaskDelay(pdMS_TO_TICKS(5));
    if (reg_write(cam, 0xfe, 0x00) || write_list(gc0308_init, sizeof gc0308_init / sizeof gc0308_init[0])
        || write_list(cam_mode, sizeof cam_mode / sizeof cam_mode[0]) || write_list(cam_size, sizeof cam_size / sizeof cam_size[0]))
        return -1;

    static const esp_cam_ctlr_dvp_pin_config_t pins = {
        .data_width = CAM_CTLR_DATA_WIDTH_8,
        .data_io = { 39, 40, 41, 42, 15, 16, 48, 47 },
        .vsync_io = 46, .de_io = 38, .pclk_io = 45, .xclk_io = GPIO_NUM_NC,
    };
    esp_cam_ctlr_dvp_config_t c = {
        .ctlr_id = 0, .clk_src = CAM_CLK_SRC_DEFAULT, .h_res = CAM_W, .v_res = CAM_H,
        .input_data_color_type = CAM_CTLR_COLOR_YUV422_YUYV, .output_data_color_type = CAM_CTLR_COLOR_YUV422_YUYV,
        .cam_data_width = 8, .external_xtal = 1, .bk_buffer_dis = 1, .dma_burst_size = 64, .pin = &pins,
    };
    esp_cam_ctlr_evt_cbs_t cbs = { .on_get_new_trans = on_new_trans, .on_trans_finished = on_finished };
    if (esp_cam_new_dvp_ctlr(&c, &ctlr) != ESP_OK) { ctlr = NULL; return -2; }
    if (esp_cam_ctlr_register_event_callbacks(ctlr, &cbs, NULL) != ESP_OK || esp_cam_ctlr_enable(ctlr) != ESP_OK
        || esp_cam_ctlr_start(ctlr) != ESP_OK) { gcam_stop(); return -2; }
    return 0;
}

static int wait_frames(int n)
{
    if (!ctlr) return -1;
    xSemaphoreTake(frame_done, 0);
    held = -1;
    want = n;
    if (xSemaphoreTake(frame_done, pdMS_TO_TICKS(3000)) != pdTRUE) { want = 0; return -2; }
    return 0;
}

int gcam_next(const uint8_t **frame, int64_t *ts, uint32_t *s)
{
    int e = wait_frames(1);
    if (e) return e;
    *frame = bufs[held];
    *ts = ends[held];
    *s = seq;
    return 0;
}

int gcam_check(void)
{
    if (!ctlr) return -1;
    if (held < 0 && wait_frames(1)) return -2;
    memset(bufs[held], FILL, MAXF + GUARD);      // not being written: mark it, then see what lands in it
    int mark = held;
    for (int i = 0; i < 4; i++) {                // frames alternate; take the next one that lands in it
        if (wait_frames(1)) return -2;
        if (held == mark) break;
    }
    if (held != mark) return -3;
    int n = MAXF + GUARD;
    while (n > 0 && bufs[held][n - 1] == FILL) n--;
    return n;
}

int gcam_reg(int page, int reg, int val)
{
    uint8_t v = 0;
    if (reg_write(cam, 0xfe, page & 1)) return -1;
    if (val >= 0) return reg_write(cam, reg, val) ? -1 : val;
    return reg_read(cam, reg, &v) ? -1 : v;
}
