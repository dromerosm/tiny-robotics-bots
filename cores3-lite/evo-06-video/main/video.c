// video: see video.h.
//
// Why esp_video and not esp32-camera (as tr_board's tr_cam does): in 04-talk
// esp32-camera gave no frames while the audio (I2S) ran, so each picture
// paused the audio for 1 to 2 s. xiaozhi-esp32 drives this board's camera
// with esp_video, set up before the audio, and its audio always runs. This
// evo checks that frames keep coming with the audio on.
//
// The GC0308 gives YUV422 at 320 x 240, 20 frames per second. The software
// H.264 encoder (openh264 in esp_h264) takes that format as it is: no
// conversion. Espressif measured 11.2 frames per second at this size on an
// ESP32-S3 with the whole core, so we encode only a few frames a second, on
// core 1 next to the echo canceller.
#include "video.h"
#include "audio.h"
#include "tr_ota.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "esp_check.h"
#include "esp_h264_enc_single_sw.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_video_device.h"
#include "esp_video_ioctl.h"
#include "esp_video_init.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "linux/videodev2.h"
#include "live.h"
#include "tr_board.h"

static const char *TAG = "video";

// One camera frame, given to the driver only just before the next frame
// is due. With no buffer queued, the DVP driver copies nothing to PSRAM, so
// between frames the camera costs nothing (at 20 frames per second it
// copied 3 MB/s, and that slowed Opus and the encoder in a talk).
#define BUFFERS 1
#define LEAD_US 60000                   // queue the buffer this long before the frame is due
#define OUT_MAX (VIDEO_W * VIDEO_H * 2) // the largest H.264 frame we take

static int fd = -1;
static uint8_t *bufs[BUFFERS];
static size_t buf_len[BUFFERS];
static uint32_t pixfmt; // what the sensor gives: YUYV or UYVY
static esp_h264_enc_handle_t enc;
static esp_h264_enc_param_sw_handle_t param;
static uint8_t *out;
static uint8_t *i420; // the frame to encode: VIDEO_W x VIDEO_H, I420
// A copy of the last frame sent, for the screen (video_preview), and how
// many there have been. The lock keeps the screen from reading half a frame.
static uint8_t *preview;
static volatile unsigned preview_n;
// ready: video_init() got everything (the camera, its buffers and the
// encoder's). have_frame: i420 holds a frame, not uninitialized memory.
static bool ready;
static volatile bool have_frame;
// The sleep (tr_sleep) cut the camera's power: the sensor lost its register
// table, which esp_video writes only at start and on a format change.
static volatile bool sensor_lost;
static void on_sleep(bool going_to_sleep);
static SemaphoreHandle_t preview_lock;
static TaskHandle_t task;
static video_sink_fn volatile sink;
static volatile bool want_on, running, want_key;
static struct v4l2_buffer held; // the frame we hold (not queued) while holding
static bool holding;
static volatile int fps = 4, kbps = 250;
static char error[80];

// Numbers for the screen and GET /video.
static volatile float cam_fps, sent_fps;
static volatile int enc_ms, enc_max_ms, frame_bytes, idr, frames_sent, cam_frames, dq_errors,
    frames_held;
static volatile int64_t bytes_sent;

static void fail(const char *what)
{
    snprintf(error, sizeof(error), "%s: errno %d", what, errno);
    ESP_LOGW(TAG, "%s", error);
}

// The capture buffers: asked for, mapped and queued.
static bool buffers_setup(void)
{
    struct v4l2_requestbuffers req = {
        .count = BUFFERS, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
    if (ioctl(fd, VIDIOC_REQBUFS, &req) != 0) {
        fail("VIDIOC_REQBUFS");
        return false;
    }
    for (int i = 0; i < BUFFERS; i++) {
        struct v4l2_buffer b = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP, .index = i};
        if (ioctl(fd, VIDIOC_QUERYBUF, &b) != 0) {
            fail("VIDIOC_QUERYBUF");
            return false;
        }
        bufs[i] = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
        buf_len[i] = b.length;
        if (bufs[i] == MAP_FAILED || ioctl(fd, VIDIOC_QBUF, &b) != 0) {
            fail("mmap/VIDIOC_QBUF");
            return false;
        }
    }
    return true;
}

// After the camera's power came back: the sensor's whole table again.
// esp_video refuses a sensor format while capture buffers exist (EBUSY), so
// they go first and come back after. Only with the stream off.
static bool sensor_setup_again(void)
{
    holding = false; // the held buffer goes with the others
    for (int i = 0; i < BUFFERS; i++) {
        if (bufs[i] && bufs[i] != MAP_FAILED) {
            munmap(bufs[i], buf_len[i]);
        }
        bufs[i] = NULL;
    }
    struct v4l2_requestbuffers none = {
        .count = 0, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
    esp_cam_sensor_format_t sf;
    if (ioctl(fd, VIDIOC_REQBUFS, &none) != 0) {
        fail("VIDIOC_REQBUFS 0");
    } else if (ioctl(fd, VIDIOC_G_SENSOR_FMT, &sf) != 0 ||
               ioctl(fd, VIDIOC_S_SENSOR_FMT, &sf) != 0) {
        fail("VIDIOC_S_SENSOR_FMT");
    }
    return buffers_setup(); // the buffers back in any case
}

esp_err_t video_init(void)
{
    esp_err_t err = tr_cam_power(); // the AXP2101's camera LDOs and AW9523 P1_0
    if (err != ESP_OK) {
        snprintf(error, sizeof(error), "camera power: %s", esp_err_to_name(err));
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    i2c_master_bus_handle_t bus;
    ESP_RETURN_ON_ERROR(tr_board_i2c(&bus), TAG, "I2C");
    // The CoreS3's pins (as tr_cam.c). The GC0308 has its own clock, so no XCLK.
    static const esp_video_init_dvp_config_t dvp = {
        .sccb_config = {.init_sccb = false, .i2c_handle = NULL, .freq = 100000},
        .reset_pin = -1,
        .pwdn_pin = -1,
        .dvp_pin =
            {
                .data_width = CAM_CTLR_DATA_WIDTH_8,
                .data_io = {39, 40, 41, 42, 15, 16, 48, 47},
                .vsync_io = 46,
                .de_io = 38,
                .pclk_io = 45,
                .xclk_io = -1,
            },
        .xclk_freq = 20000000,
    };
    esp_video_init_dvp_config_t cfg = dvp;
    cfg.sccb_config.i2c_handle = bus; // share tr_board's I2C bus
    const esp_video_init_config_t init = {.dvp = &cfg};
    err = esp_video_init(&init);
    if (err != ESP_OK) {
        snprintf(error, sizeof(error), "esp_video_init: %s", esp_err_to_name(err));
        return err;
    }
    fd = open(ESP_VIDEO_DVP_DEVICE_NAME, O_RDWR);
    if (fd < 0) {
        fail("open " ESP_VIDEO_DVP_DEVICE_NAME);
        return ESP_FAIL;
    }
    // 320 x 240, YUYV (sdkconfig.defaults picks the sensor's YUYV mode). UYVY
    // works too: video_task() swaps its bytes for the encoder.
    static const uint32_t wanted[] = {V4L2_PIX_FMT_YUYV, V4L2_PIX_FMT_UYVY};
    struct v4l2_format f = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
    for (int i = 0; i < 2 && !pixfmt; i++) {
        memset(&f, 0, sizeof(f));
        f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        f.fmt.pix.width = CAM_W;
        f.fmt.pix.height = CAM_H;
        f.fmt.pix.pixelformat = wanted[i];
        if (ioctl(fd, VIDIOC_S_FMT, &f) == 0 && ioctl(fd, VIDIOC_G_FMT, &f) == 0 &&
            f.fmt.pix.pixelformat == wanted[i] && f.fmt.pix.width == CAM_W &&
            f.fmt.pix.height == CAM_H) {
            pixfmt = wanted[i];
        }
    }
    if (!pixfmt) {
        snprintf(error, sizeof(error), "no 320x240 YUV422 (got %.4s %lux%lu)",
                 (char *)&f.fmt.pix.pixelformat, (unsigned long)f.fmt.pix.width,
                 (unsigned long)f.fmt.pix.height);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (!buffers_setup()) {
        return ESP_FAIL;
    }
    out = heap_caps_malloc(OUT_MAX, MALLOC_CAP_SPIRAM);
    i420 = heap_caps_aligned_alloc(16, VIDEO_W * VIDEO_H * 3 / 2, MALLOC_CAP_SPIRAM);
    preview = heap_caps_malloc(VIDEO_W * VIDEO_H * 3 / 2, MALLOC_CAP_SPIRAM);
    preview_lock = preview_lock ? preview_lock : xSemaphoreCreateMutex();
    if (!out || !i420 || !preview || !preview_lock) {
        snprintf(error, sizeof(error), "no memory for the video buffers");
        return ESP_ERR_NO_MEM;
    }
    ready = true;
    tr_sleep_add_hook(on_sleep);
    ESP_LOGI(TAG, "camera ready: %.4s %dx%d", (char *)&pixfmt, CAM_W, CAM_H);
    return ESP_OK;
}

// The camera's YUV422 (YUYV or UYVY) at CAM_W x CAM_H to I420 at half the
// size, which the encoder takes as it is: Y from every other pixel of every
// other line, U and V from every other pair of every fourth line.

static void to_i420(const uint8_t *src)
{
    const int y_off = pixfmt == V4L2_PIX_FMT_UYVY ? 1 : 0, u_off = 1 - y_off, v_off = u_off + 2;
    uint8_t *y = i420, *u = i420 + VIDEO_W * VIDEO_H, *v = u + VIDEO_W * VIDEO_H / 4;
    for (int row = 0; row < VIDEO_H; row++) {
        const uint8_t *line = src + (size_t)row * 2 * CAM_W * 2;
        for (int x = 0; x < VIDEO_W; x++) {
            *y++ = line[x * 4 + y_off]; // one pair of pixels (4 bytes) per output pixel
        }
        if (row % 2 == 0) {
            for (int x = 0; x < VIDEO_W / 2; x++) {
                *u++ = line[x * 8 + u_off];
                *v++ = line[x * 8 + v_off];
            }
        }
    }
}

static void encoder_close(void)
{
    if (enc) {
        esp_h264_enc_close(enc);
        esp_h264_enc_del(enc);
        enc = NULL;
        param = NULL;
    }
}

// A new encoder starts with an IDR frame (with SPS and PPS), so it also
// answers a PLI. GOP: a new IDR every 2 s, so a lost one does not last.
static bool encoder_open(void)
{
    encoder_close();
    const esp_h264_enc_cfg_sw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_I420, // to_i420() makes it
        .gop = (uint8_t)(fps * 2),
        .fps = (uint8_t)fps,
        .res = {.width = VIDEO_W, .height = VIDEO_H},
        .rc = {.bitrate = (uint32_t)kbps * 1000, .qp_min = 22, .qp_max = 42},
    };
    esp_h264_err_t e = esp_h264_enc_sw_new(&cfg, &enc);
    if (e == ESP_H264_ERR_OK) {
        e = esp_h264_enc_open(enc);
    }
    if (e != ESP_H264_ERR_OK) {
        snprintf(error, sizeof(error), "H.264 encoder did not open (%d)", e);
        encoder_close();
        return false;
    }
    esp_h264_enc_sw_get_param_hd(enc, &param);
    return true;
}

static bool stream(bool on)
{
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, on ? VIDIOC_STREAMON : VIDIOC_STREAMOFF, &type) != 0) {
        fail(on ? "VIDIOC_STREAMON" : "VIDIOC_STREAMOFF");
        return false;
    }
    return true;
}

static esp_err_t sensor_write(int page, int reg, int val);

// The GC0308's auto exposure, set again each time the camera starts (the
// driver writes its own table at stream on). Its table stops the exposure
// at 480 lines: in a room with little light the auto exposure sat at that
// ceiling and the picture's mean brightness was 29 to 44 of 255. Four
// levels up to 1920 lines (0xe4 to 0xeb, level 4 picked by 0xec) give about
// 105; the sensor then runs at 2 to 3 frames a second in the dark, still
// enough for 1 to 4 sent. With more light it uses the short levels and runs
// at 20. Up to 2880 lines gave 121, but a moving hand was a blur.
static void camera_tune(void)
{
    static const uint8_t regs[][2] = {
        {0xe4, 0x00}, {0xe5, 0xf0}, // level 1: 240 lines
        {0xe6, 0x01}, {0xe7, 0xe0}, // level 2: 480
        {0xe8, 0x03}, {0xe9, 0xc0}, // level 3: 960
        {0xea, 0x07}, {0xeb, 0x80}, // level 4: 1920
        {0xec, 0x30},               // the auto exposure may go up to level 4
    };
    for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
        if (sensor_write(0, regs[i][0], regs[i][1]) != ESP_OK) {
            ESP_LOGW(TAG, "camera register 0x%02x not set", regs[i][0]);
            return;
        }
    }
}

static void video_task(void *arg)
{
    int64_t next = 0, window = 0;
    int n_cam = 0, n_sent = 0, n_enc = 0;
    int64_t t_enc = 0;
    for (;;) {
        if (!want_on) {
            if (running) {
                stream(false);
                encoder_close();
                running = false;
                cam_fps = sent_fps = 0;
            }
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        if (!running) {
            error[0] = 0;
            live_mark("before encoder");
            const bool opened = encoder_open();
            live_mark("encoder");
            if (holding) { // stopped while we held the buffer: give it back first
                ioctl(fd, VIDIOC_QBUF, &held);
                holding = false;
            }
            if (sensor_lost) { // write the sensor's table again: same format, all registers
                error[0] = 0;
                if (sensor_setup_again() && !error[0]) {
                    sensor_lost = false;
                    live_mark("sensor again");
                }
            }
            if (!opened || !stream(true)) {
                encoder_close();
                want_on = false;
                continue;
            }
            camera_tune();
            live_mark("camera on");
            running = true;
            next = window = esp_timer_get_time();
            n_cam = n_sent = n_enc = 0;
            t_enc = 0;
        }
        // Waits for the next frame (the sensor gives one every 50 ms). If the
        // camera gives none, the task waits here and shows 0 frames per second.
        struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
        if (ioctl(fd, VIDIOC_DQBUF, &b) != 0) {
            dq_errors++;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        held = b;
        holding = true;
        n_cam++;
        cam_frames++;
        const int64_t now = esp_timer_get_time();
        video_sink_fn to = sink;
        // No encoding while the robot speaks: the encoder slows the other
        // core too (both share the PSRAM cache), and the voice it plays then
        // has gaps. The model hears itself then; a new picture can wait.
        const bool speaking = to && audio_voice_active();
        if (speaking && now >= next - LEAD_US) {
            frames_held++;
        }
        if (to && !speaking && now >= next - LEAD_US) {
            next += 1000000 / fps;
            if (next < now) {
                next = now; // we fell behind: do not try to catch up
            }
            if (want_key) {
                want_key = false;
                encoder_open();
            }
            esp_h264_enc_in_frame_t in = {
                .raw_data = {.buffer = i420, .len = VIDEO_W * VIDEO_H * 3 / 2},
                .pts = (uint32_t)(now / 1000),
            };
            esp_h264_enc_out_frame_t o = {.raw_data = {.buffer = out, .len = OUT_MAX}};
            const int64_t t0 = esp_timer_get_time();
            to_i420(bufs[b.index]);
            have_frame = true;
            if (preview && xSemaphoreTake(preview_lock, 0) == pdTRUE) { // busy: skip this one
                memcpy(preview, i420, VIDEO_W * VIDEO_H * 3 / 2);
                preview_n++;
                xSemaphoreGive(preview_lock);
            }
            const esp_h264_err_t e = enc ? esp_h264_enc_process(enc, &in, &o) : ESP_H264_ERR_FAIL;
            const int ms = (int)((esp_timer_get_time() - t0) / 1000);
            t_enc += ms;
            n_enc++;
            enc_max_ms = ms > enc_max_ms ? ms : enc_max_ms;
            if (e == ESP_H264_ERR_OK && o.length > 0) {
                to(out, (int)o.length, in.pts);
                n_sent++;
                frames_sent++;
                bytes_sent += o.length;
                frame_bytes = (int)o.length;
                idr += o.frame_type == ESP_H264_FRAME_TYPE_IDR;
            } else if (e != ESP_H264_ERR_OK) {
                snprintf(error, sizeof(error), "encode error %d", e);
            }
        }
        // Give the buffer back just before the next frame is due. video_on()
        // and video_off() wake the task early.
        const int64_t wait = next - LEAD_US - esp_timer_get_time();
        if (to && wait > 0) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait / 1000));
        }
        if (!want_on) {
            continue; // keep the buffer; the next start gives it back
        }
        ioctl(fd, VIDIOC_QBUF, &b);
        holding = false;
        if (now - window >= 1000000) {
            const float s = (now - window) / 1e6f;
            cam_fps = n_cam / s;
            sent_fps = n_sent / s;
            enc_ms = n_enc ? (int)(t_enc / n_enc) : 0;
            n_cam = n_sent = n_enc = 0;
            t_enc = 0;
            window = now;
        }
    }
}

// Before the robot sleeps: the video off (its stream must not run while the
// camera's power goes), and the sensor to set up again at the next start.
static void on_sleep(bool going_to_sleep)
{
    if (!going_to_sleep) {
        return;
    }
    video_off();
    for (int i = 0; i < 20 && running; i++) { // the task stops the stream
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    sensor_lost = true;
}

void video_on(video_sink_fn to)
{
    if (tr_sleep_asleep()) {
        tr_sleep_wake(); // the camera's power comes back first
    }
    if (!ready) { // video_init() failed part way: fd may be open, buffers missing
        return;
    }
    if (!task) {
        // Core 1, under the echo canceller (6): the AEC must never wait for
        // a frame. openh264 uses the stack a lot: 16 KB, in PSRAM (internal
        // RAM is what runs out).
        if (xTaskCreatePinnedToCoreWithCaps(video_task, "video", 16384, NULL, 3, &task, 1,
                                            MALLOC_CAP_SPIRAM) != pdPASS) {
            task = NULL;
            snprintf(error, sizeof(error), "no memory for the video task");
            return; // no video; the talk goes on with sound only
        }
    }
    sink = to;
    want_on = true;
    xTaskNotifyGive(task);
}

void video_off(void)
{
    sink = NULL;
    want_on = false;
    have_frame = false; // the last picture is not for later
    if (task) {
        xTaskNotifyGive(task);
    }
}

bool video_running(void)
{
    return running;
}

void video_set_fps(int f)
{
    fps = f < 1 ? 1 : f > 15 ? 15 : f;
    want_key = running; // the encoder takes the new rate when it opens again
}

int video_get_fps(void)
{
    return fps;
}

void video_set_kbps(int k)
{
    kbps = k < 50 ? 50 : k > 2000 ? 2000 : k;
    want_key = running;
}

void video_key_frame(void)
{
    want_key = true;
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
    snprintf(text, size,
             "video: %s, %.4s %dx%d sent as %dx%d, camera %.1f fps, sent %.1f fps (target %d), "
             "encode %d ms "
             "(max %d), last frame %d bytes, %d IDR, %d frames and %lld KB sent, %d camera "
             "frames (%d not encoded while the robot spoke), %d dequeue errors, %d kbit/s target, "
             "stack left %u bytes%s%s\n",
             running ? "on" : "off", fd >= 0 ? (char *)&pixfmt : "none", CAM_W, CAM_H, VIDEO_W,
             VIDEO_H, cam_fps, sent_fps, fps, enc_ms, enc_max_ms, frame_bytes, idr, frames_sent,
             bytes_sent / 1024, cam_frames, frames_held, dq_errors, kbps,
             task ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0u, error[0] ? ", error: " : "",
             error);
}

#if CONFIG_EVO06_DEBUG
esp_err_t video_frame_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    if (!ready || !have_frame) { // before the first frame i420 holds nothing yet
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no frame yet");
    }
    httpd_resp_set_type(req, "application/octet-stream");
    return httpd_resp_send(req, (const char *)i420, VIDEO_W * VIDEO_H * 3 / 2);
}

#endif

// The GC0308 at 0x21 on tr_board's I2C bus, for video_reg(): its own device
// handle, made on first use (the camera driver keeps its own).
static i2c_master_dev_handle_t reg_dev;
#if CONFIG_EVO06_DEBUG
static char reg_text[64]; // the last video_reg() result
#endif

static esp_err_t reg_open(void)
{
    if (!reg_dev) {
        i2c_master_bus_handle_t bus;
        const i2c_device_config_t dc = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x21, .scl_speed_hz = 100000};
        if (tr_board_i2c(&bus) != ESP_OK ||
            i2c_master_bus_add_device(bus, &dc, &reg_dev) != ESP_OK) {
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

static esp_err_t sensor_write(int page, int reg, int val)
{
    if (reg_open() != ESP_OK) {
        return ESP_FAIL;
    }
    const uint8_t sel[2] = {0xfe, (uint8_t)page}, w[2] = {(uint8_t)reg, (uint8_t)val};
    esp_err_t err = i2c_master_transmit(reg_dev, sel, 2, 100);
    if (err == ESP_OK) {
        err = i2c_master_transmit(reg_dev, w, 2, 100);
    }
    if (page != 0) {
        const uint8_t back[2] = {0xfe, 0x00};
        i2c_master_transmit(reg_dev, back, 2, 100);
    }
    return err;
}

#if CONFIG_EVO06_DEBUG
esp_err_t video_reg(int page, int reg, int val)
{
    if (reg_open() != ESP_OK) {
        return ESP_FAIL;
    }
    const uint8_t sel[2] = {0xfe, (uint8_t)page};
    esp_err_t err = i2c_master_transmit(reg_dev, sel, 2, 100);
    if (err == ESP_OK && val >= 0) {
        const uint8_t w[2] = {(uint8_t)reg, (uint8_t)val};
        err = i2c_master_transmit(reg_dev, w, 2, 100);
    }
    uint8_t r = 0, a = (uint8_t)reg;
    if (err == ESP_OK) {
        err = i2c_master_transmit_receive(reg_dev, &a, 1, &r, 1, 100);
    }
    const uint8_t back[2] = {0xfe, 0x00}; // the driver expects page 0
    i2c_master_transmit(reg_dev, back, 2, 100);
    snprintf(reg_text, sizeof(reg_text), "camera register P%d:0x%02x = 0x%02x (%s)", page, reg, r,
             esp_err_to_name(err));
    return err;
}

const char *video_reg_text(void)
{
    return reg_text;
}
#endif

unsigned video_preview_count(void)
{
    return preview_n;
}

// I420 to RGB565 in the screen's byte order (BT.601, limited range), with
// the nearest pixel for the size asked.
bool video_preview(uint16_t *dst, int w, int h)
{
    if (!preview || !preview_n || xSemaphoreTake(preview_lock, pdMS_TO_TICKS(50)) != pdTRUE) {
        return false;
    }
    const uint8_t *py = preview, *pu = py + VIDEO_W * VIDEO_H, *pv = pu + VIDEO_W * VIDEO_H / 4;
    for (int j = 0; j < h; j++) {
        const int sy = j * VIDEO_H / h;
        for (int i = 0; i < w; i++) {
            const int sx = i * VIDEO_W / w;
            const int c = (py[sy * VIDEO_W + sx] - 16) * 298;
            const int k = (sy / 2) * (VIDEO_W / 2) + sx / 2, d = pu[k] - 128, e = pv[k] - 128;
            int r = (c + 409 * e + 128) >> 8, g = (c - 100 * d - 208 * e + 128) >> 8,
                b = (c + 516 * d + 128) >> 8;
            r = r < 0 ? 0 : r > 255 ? 255 : r;
            g = g < 0 ? 0 : g > 255 ? 255 : g;
            b = b < 0 ? 0 : b > 255 ? 255 : b;
            const uint16_t v = (uint16_t)((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
            dst[j * w + i] = (uint16_t)(v >> 8 | v << 8);
        }
    }
    xSemaphoreGive(preview_lock);
    return true;
}
