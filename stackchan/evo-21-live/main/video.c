// video: see video.h.
//
// One task (core 1, priority 3) runs while the video is on: it waits for each camera frame
// (cam_next: the DMA writes the other buffer meanwhile, no copy), drops those that come faster than
// the fps asked, converts YUYV to I420 and encodes it (h264cam). The camera is in reset and its
// capture off whenever the video is off.
//
// On the StackChan the video runs only inside a talk, after the face finder has stopped and given
// the camera back (track_quiet). The encoder's memory is taken at boot and kept, as in
// evo-06-video: see enc_alloc().
#include "video.h"

#include <stdio.h>
#include <string.h>
#include "cam.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "h264cam.h"
#include "sdkconfig.h"
#include "tr_board.h"
#include "tr_ota.h"

static const char *TAG = "video";

_Static_assert(VIDEO_W == CAM_W && VIDEO_H == CAM_H, "we encode the camera's own size");

static h264cam_t enc;
static void *mem[4];      // the encoder's state, its scratch, the frame's luma and its chroma
static int mem_mask = -1; // which of them are in internal RAM (bits 0 to 3)
static bool ready;
static TaskHandle_t task;
static SemaphoreHandle_t stopped;
static volatile bool want_on, running;
static volatile video_sink_fn sink;
static volatile int fps = 12, qp = 30;
static volatile bool key;
static char error[80];
// Numbers, per second.
static volatile int cam_n, sent_n, enc_us_sum, skipped_n;
static volatile float cam_fps, sent_fps;
static volatile int enc_ms;
static int64_t window;
#if CONFIG_EVO06_DEBUG
// A copy of the last frame encoded (I420), for GET /video/frame.
static uint8_t *preview;
static volatile unsigned preview_n;
static SemaphoreHandle_t preview_lock;
#endif

// Encoder memory: the persistent state (bit 0 of the mask) and the frame's luma (bit 2) in
// internal RAM; the chroma and the scratch in PSRAM. Taken once at boot, before Wi-Fi, and kept:
// when a talk starts the free internal RAM is in pieces of 68 KB at most, and the state alone is
// 97 KB. Measured on the StackChan, 2026-12-28, the time to encode a frame in a talk:
//   state and luma in internal RAM (5):  76 to 86 ms, 7.9 frames a second
//   only the state (1):                 115 ms, 4 frames a second
//   only the luma (4):                  142 ms
//   all in PSRAM (0):                   141 to 156 ms
// The chroma in PSRAM costs nothing we could measure, and gives 25 KB of internal RAM back to
// the face finder. While the robot speaks the voice decoder shares this core and goes first
// (voice.c): then 5 to 7.9 frames a second.
static int enc_alloc(const h264cam_config_t *c)
{
    static const int order[] = {5, 1, 4, 0};
    int sz[4], frame;
    h264cam_sizeof(c, &sz[0], &sz[1], &frame);
    sz[2] = c->width * c->height;
    sz[3] = frame - sz[2];
    for (int t = 0; t < 4; t++) {
        for (int i = 0; i < 4; i++) {
            mem[i] = heap_caps_aligned_alloc(
                16, sz[i],
                (order[t] >> i & 1) ? (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) : MALLOC_CAP_SPIRAM);
        }
        if (mem[0] && mem[1] && mem[2] && mem[3]) {
            return order[t];
        }
        for (int i = 0; i < 4; i++) {
            heap_caps_free(mem[i]);
            mem[i] = NULL;
        }
    }
    return -1;
}

// Before the robot sleeps: the video off. Its capture must not run while the camera's power goes.
static void on_sleep(bool going_to_sleep)
{
    if (!going_to_sleep) {
        return;
    }
    video_off();
    for (int i = 0; i < 20 && running; i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

static void video_task(void *arg);

esp_err_t video_init(void)
{
    // First, while the internal RAM is still in one piece: the encoder's memory.
    const h264cam_config_t c = {
        .width = VIDEO_W, .height = VIDEO_H, .gop = 24, .qp = 30, .speed = 10};
    mem_mask = enc_alloc(&c);
    if (mem_mask < 0) {
        snprintf(error, sizeof(error), "no memory for the encoder");
        return ESP_ERR_NO_MEM;
    }
    // gcam_init() holds the camera in reset; tr_sensors_init() and the finder's driver take it
    // out again. Nothing of ours holds the camera until the video starts.
    i2c_master_bus_handle_t bus;
    esp_err_t err = tr_board_i2c(&bus);
    if (err != ESP_OK || gcam_init(bus)) {
        snprintf(error, sizeof(error), "camera setup");
        return err != ESP_OK ? err : ESP_FAIL;
    }
#if CONFIG_EVO06_DEBUG
    preview = heap_caps_malloc(VIDEO_W * VIDEO_H * 3 / 2, MALLOC_CAP_SPIRAM);
    preview_lock = xSemaphoreCreateMutex();
    if (!preview || !preview_lock) {
        snprintf(error, sizeof(error), "no memory for the test frame");
        return ESP_ERR_NO_MEM;
    }
#endif
    stopped = xSemaphoreCreateBinary();
    if (!stopped) {
        snprintf(error, sizeof(error), "no memory for the video");
        return ESP_ERR_NO_MEM;
    }
    // Core 1, under the audio (6, core 0) and the network: the voice must never wait for a frame.
    // The encoder needs about 4 KB of stack; in PSRAM, as it never writes the flash.
    if (xTaskCreatePinnedToCoreWithCaps(video_task, "video", 6144, NULL, 3, &task, 1,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        task = NULL;
        snprintf(error, sizeof(error), "no memory for the video task");
        return ESP_ERR_NO_MEM;
    }
    tr_sleep_add_hook(on_sleep);
    ESP_LOGI(TAG, "encoder memory in internal RAM: mask %d", mem_mask);
    ready = true;
    return ESP_OK;
}

static void count_second(int64_t now)
{
    if (now - window < 1000000) {
        return;
    }
    const float s = (now - window) / 1e6f;
    cam_fps = cam_n / s;
    sent_fps = sent_n / s;
    enc_ms = sent_n ? enc_us_sum / sent_n / 1000 : 0;
    cam_n = sent_n = enc_us_sum = 0;
    window = now;
}

// One run: from video_on() to video_off().
static void run(void)
{
    const int f = fps;
    const h264cam_config_t c = {
        .width = VIDEO_W, .height = VIDEO_H, .gop = 2 * f, .qp = qp, .speed = 10};
    if (h264cam_init(&enc, &c, mem[0], mem[1], mem[2])) {
        snprintf(error, sizeof(error), "encoder");
        return;
    }
    enc.uv = mem[3];
    if (gcam_start()) {
        snprintf(error, sizeof(error), "camera does not answer");
        gcam_stop();
        return;
    }
    error[0] = 0;
    const int64_t period = 1000000 / f;
    int64_t due = 0;
    uint32_t last = 0;
    window = esp_timer_get_time();
    while (want_on) {
        const uint8_t *frame;
        int64_t ts;
        uint32_t seq;
        if (gcam_next(&frame, &ts, &seq)) {
            vTaskDelay(
                pdMS_TO_TICKS(10)); // no frame (timeout or capture gone): want_on is checked again
            continue;
        }
        cam_n++;
        if (last && seq != last + 1) {
            skipped_n += seq - last - 1;
        }
        last = seq;
        count_second(ts);
        if (ts < due - period / 4) {
            continue; // faster than asked: drop this one
        }
        due = (ts - due > period) ? ts + period : due + period;
        if (key) {
            key = false;
            enc.force_key = 1;
        }
        const int64_t t0 = esp_timer_get_time();
        h264cam_load_yuyv(&enc, frame);
        uint8_t *out;
        int len;
        if (h264cam_encode(&enc, &out, &len)) {
            continue;
        }
        enc_us_sum += (int)(esp_timer_get_time() - t0);
        video_sink_fn s = sink;
        if (s) {
            s(out, len, ts);
        }
        sent_n++;
#if CONFIG_EVO06_DEBUG
        // enc.yuv now holds the frame as the decoder will see it.
        if (xSemaphoreTake(preview_lock, 0) == pdTRUE) { // busy: skip this one
            memcpy(preview, enc.yuv, VIDEO_W * VIDEO_H);
            memcpy(preview + VIDEO_W * VIDEO_H, enc.uv, VIDEO_W * VIDEO_H / 2);
            preview_n++;
            xSemaphoreGive(preview_lock);
        }
#endif
    }
    gcam_stop(); // cam_fps, sent_fps and enc_ms keep the last numbers, for GET /video after the
                 // talk
}

static void video_task(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!want_on) {
            continue;
        }
        running = true;
        run();
        running = false;
        xSemaphoreGive(stopped);
    }
}

void video_on(video_sink_fn to)
{
    if (tr_sleep_asleep()) {
        tr_sleep_wake(); // the camera's power comes back first
    }
    sink = to;
    if (!ready || want_on) {
        return;
    }
    xSemaphoreTake(stopped, 0);
    want_on = true;
    key = true;
    xTaskNotifyGive(task);
}

// Waits for the task to stop the camera (a frame and the reset: under 200 ms), so a caller can tear
// down what the sink uses.
void video_off(void)
{
    sink = NULL;
    if (!want_on) {
        return;
    }
    want_on = false;
    if (xSemaphoreTake(stopped, pdMS_TO_TICKS(1500)) != pdTRUE) {
        ESP_LOGW(TAG, "the video task did not stop in time");
    }
}

void video_set_fps(int f)
{
    fps = f < 1 ? 1 : f > 15 ? 15 : f;
}

int video_get_fps(void)
{
    return fps;
}

void video_set_qp(int q)
{
    qp = q < 20 ? 20 : q > 45 ? 45 : q;
}

void video_key_frame(void)
{
    key = true;
}

float video_cam_fps(void)
{
    return cam_fps;
}

float video_sent_fps(void)
{
    return sent_fps;
}

int video_encode_ms(void)
{
    return enc_ms;
}

const char *video_error(void)
{
    return error;
}

void video_stats(char *text, size_t size)
{
    snprintf(
        text, size,
        "video: %s, %d x %d, %d fps asked, qp %d; camera %.1f fps, sent %.1f fps, encode %d ms, "
        "%d frames skipped by the sensor; encoder memory mask %d; stack left %u%s%s\n",
        running ? "on" : "off", VIDEO_W, VIDEO_H, fps, qp, cam_fps, sent_fps, enc_ms, skipped_n,
        mem_mask, task ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0u,
        error[0] ? ", error: " : "", error);
}

#if CONFIG_EVO06_DEBUG
esp_err_t video_frame_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    if (!preview_n) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no frame yet");
    }
    httpd_resp_set_type(req, "application/octet-stream");
    xSemaphoreTake(preview_lock, portMAX_DELAY);
    const esp_err_t err = httpd_resp_send(req, (const char *)preview, VIDEO_W * VIDEO_H * 3 / 2);
    xSemaphoreGive(preview_lock);
    return err;
}

static char reg_text[64]; // the last video_reg() result
#endif

esp_err_t video_reg(int page, int reg, int val)
{
    const int v = gcam_reg(page, reg, val);
#if CONFIG_EVO06_DEBUG
    if (v < 0) {
        snprintf(reg_text, sizeof(reg_text), "page %d reg 0x%02x: no answer\n", page, reg);
    } else {
        snprintf(reg_text, sizeof(reg_text), "page %d reg 0x%02x = 0x%02x\n", page, reg, v);
    }
#endif
    return v < 0 ? ESP_FAIL : ESP_OK;
}

const char *video_reg_text(void)
{
#if CONFIG_EVO06_DEBUG
    return reg_text;
#else
    return "";
#endif
}
