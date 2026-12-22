// Tests for the parts that need a person or a sound: the screen and touch,
// the microphones and the speaker.
//
//   screen          color bars at boot, then a dot where the finger is
//   GET  /test/mic          1 s from the four ES7210 inputs: level of each
//   GET  /test/mic.wav?s=2 (token)  MIC1 and MIC2 as a stereo WAV, up to 5 s
//   POST /test/screen?bright=50 (token)  the backlight, 1 to 100 %
//   POST /test/tone?hz=1000&ms=1000&vol=60 (token)
//                           plays a tone and records it at the same time:
//                           the tone's level in each input, against the
//                           level before it. The speaker works if the
//                           microphones hear the tone.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "test.h"
#include "tr_board.h"
#include "tr_ota.h"
#include <stdarg.h>

#define RATE  16000 // tr_board: keep the microphones at 16 kHz or less
#define CHUNK 256   // frames per read or write

// Appends to b (size bytes, n used). n never passes size - 1, so the next append stays inside b
// and b stays a string: what does not fit is cut.
__attribute__((format(printf, 4, 5))) static size_t addf(char *b, size_t n, size_t size,
                                                         const char *f, ...)
{
    if (n >= size)
        return size ? size - 1 : 0;
    va_list a;
    va_start(a, f);
    const int r = vsnprintf(b + n, size - n, f, a);
    va_end(a);
    if (r < 0)
        return n;
    return (size_t)r < size - n ? n + (size_t)r : size - 1;
}

static const char *TAG = "test";
static SemaphoreHandle_t audio_lock;
static bool audio_on;

// ---- screen and touch ----

static const uint16_t bars[] = {
    TR_LCD_WHITE,
    TR_LCD_RGB(255, 255, 0),
    TR_LCD_RGB(0, 255, 255),
    TR_LCD_RGB(0, 255, 0),
    TR_LCD_RGB(255, 0, 255),
    TR_LCD_RGB(255, 0, 0),
    TR_LCD_RGB(0, 0, 255),
    TR_LCD_BLACK,
};

static void draw_bars(void)
{
    for (int i = 0; i < 8; i++) {
        tr_lcd_fill_rect(i * 40, 0, 40, 160, bars[i]);
    }
    tr_lcd_fill_rect(0, 160, TR_LCD_W, 80, TR_LCD_RGB(238, 238, 239));
    tr_lcd_text(8, 168, 2, TR_LCD_RGB(51, 44, 43), TR_LCD_RGB(238, 238, 239), "CoreS3 Lite check");
    tr_lcd_text(8, 192, 1, TR_LCD_RGB(0, 143, 215), TR_LCD_RGB(238, 238, 239),
                "Touch the screen: a dot follows your finger.");
}

// The last touch, for the page: the page asks every 2 s, so it would miss
// most touches if it read the touch chip itself.
static volatile int touch_x = -1, touch_y = -1, touch_count;
static volatile int64_t touch_at_us;
static int brightness = 100;

void test_touch(int *x, int *y, int *count, int *age_ms)
{
    *x = touch_x;
    *y = touch_y;
    *count = touch_count;
    *age_ms = touch_count ? (int)((esp_timer_get_time() - touch_at_us) / 1000) : -1;
}

int test_brightness(void)
{
    return brightness;
}

static void screen_task(void *arg)
{
    if (tr_lcd_init() != ESP_OK) {
        ESP_LOGW(TAG, "no screen");
        vTaskDelete(NULL);
    }
    draw_bars();
    int last_x = -1, last_y = -1, idle = 0;
    char text[32];
    for (;;) {
        int x, y;
        if (tr_touch_read(&x, &y)) {
            if (last_x < 0) {
                touch_count++; // a new touch, not a finger that stays
            }
            touch_x = x;
            touch_y = y;
            touch_at_us = esp_timer_get_time();
            if (x != last_x || y != last_y) {
                tr_lcd_fill_rect(x - 4, y - 4, 9, 9, TR_LCD_RGB(230, 29, 76));
                snprintf(text, sizeof(text), "touch %3d,%3d   ", x, y);
                tr_lcd_text(8, 216, 2, TR_LCD_RGB(51, 44, 43), TR_LCD_RGB(238, 238, 239), text);
                last_x = x;
                last_y = y;
            }
            idle = 0;
        } else if (last_x >= 0 && ++idle == 150) { // 3 s with no finger: clear the dots
            draw_bars();
            last_x = last_y = -1;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// ---- audio ----

static bool audio_paused; // test_audio_power(false)

esp_err_t test_audio_power(bool on)
{
    xSemaphoreTake(audio_lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (audio_on && audio_paused == on) {
        err = tr_audio_pause(!on);
    } else if (!audio_on && !on) {
        tr_board_aw9523_off(0x04, 0); // never started: just hold the amplifier off
    }
    if (err == ESP_OK) {
        audio_paused = !on;
    }
    xSemaphoreGive(audio_lock);
    return err;
}

static esp_err_t audio_begin(void)
{
    if (audio_paused) {
        return ESP_ERR_INVALID_STATE; // turned off from the page
    }
    if (!audio_on) {
        esp_err_t err = tr_audio_start(RATE);
        if (err != ESP_OK) {
            return err;
        }
        audio_on = true;
    }
    return ESP_OK;
}

typedef struct {
    double sum2[TR_AUDIO_INPUTS];
    int peak[TR_AUDIO_INPUTS];
    long n;
} level_t;

static void level_add(level_t *l, const int16_t *f, int frames)
{
    for (int i = 0; i < frames; i++) {
        for (int c = 0; c < TR_AUDIO_INPUTS; c++) {
            const int v = f[i * TR_AUDIO_INPUTS + c];
            l->sum2[c] += (double)v * v;
            if (abs(v) > l->peak[c]) {
                l->peak[c] = abs(v);
            }
        }
    }
    l->n += frames;
}

static float dbfs(double sum2, long n)
{
    const double rms = n ? sqrt(sum2 / n) : 0;
    return rms > 0 ? 20.0f * log10f((float)(rms / 32768.0)) : -120.0f;
}

static esp_err_t mic_get(httpd_req_t *req)
{
    int16_t *f = malloc(CHUNK * TR_AUDIO_INPUTS * sizeof(int16_t));
    if (!f) {
        tr_ota_send_error(req, "500 Internal Server Error", "no memory\n");
        return ESP_OK;
    }
    xSemaphoreTake(audio_lock, portMAX_DELAY);
    level_t l = {0};
    esp_err_t err = audio_begin();
    for (int i = 0; err == ESP_OK && i < RATE / CHUNK; i++) {
        err = tr_audio_read(f, CHUNK);
        if (err == ESP_OK && i >= 4) { // skip the first 64 ms while the inputs settle
            level_add(&l, f, CHUNK);
        }
    }
    xSemaphoreGive(audio_lock);
    free(f);
    if (err != ESP_OK) {
        tr_ota_send_error(req, "500 Internal Server Error", esp_err_to_name(err));
        return ESP_OK;
    }
    char text[256];
    int at = 0;
    for (int c = 0; c < TR_AUDIO_INPUTS; c++) {
        at = addf(text, at, sizeof(text), "input %d: %.1f dBFS, peak %d\n", c + 1,
                  dbfs(l.sum2[c], l.n), l.peak[c]);
    }
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_send(req, text, at);
}

static esp_err_t wav_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK; // it has sent the 403 answer
    }
    int seconds = 2;
    char q[16], v[4];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "s", v, sizeof(v)) == ESP_OK) {
        seconds = atoi(v);
    }
    if (seconds < 1 || seconds > 5) {
        seconds = 2;
    }
    const uint32_t frames = RATE * seconds, bytes = frames * 2 * sizeof(int16_t);
    int16_t *f = malloc(CHUNK * TR_AUDIO_INPUTS * sizeof(int16_t));
    int16_t *out = malloc(CHUNK * 2 * sizeof(int16_t));
    if (!f || !out) {
        free(f);
        free(out);
        tr_ota_send_error(req, "500 Internal Server Error", "no memory\n");
        return ESP_OK;
    }
    // A plain 44-byte WAV header: PCM, 2 channels, 16 bits.
    uint8_t h[44];
    const uint32_t byte_rate = RATE * 4;
    memcpy(h, "RIFF", 4);
    const uint32_t riff = 36 + bytes, fmt_len = 16, rate = RATE;
    memcpy(h + 4, &riff, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    memcpy(h + 16, &fmt_len, 4);
    const uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
    memcpy(h + 20, &pcm, 2);
    memcpy(h + 22, &ch, 2);
    memcpy(h + 24, &rate, 4);
    memcpy(h + 28, &byte_rate, 4);
    memcpy(h + 32, &align, 2);
    memcpy(h + 34, &bits, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &bytes, 4);
    httpd_resp_set_type(req, "audio/wav");
    esp_err_t err = httpd_resp_send_chunk(req, (const char *)h, sizeof(h));
    xSemaphoreTake(audio_lock, portMAX_DELAY);
    if (err == ESP_OK) {
        err = audio_begin();
    }
    for (uint32_t done = 0; err == ESP_OK && done < frames; done += CHUNK) {
        err = tr_audio_read(f, CHUNK);
        for (int i = 0; i < CHUNK; i++) {
            out[i * 2] = f[i * TR_AUDIO_INPUTS];
            out[i * 2 + 1] = f[i * TR_AUDIO_INPUTS + 1];
        }
        if (err == ESP_OK) {
            err = httpd_resp_send_chunk(req, (const char *)out, CHUNK * 2 * sizeof(int16_t));
        }
    }
    xSemaphoreGive(audio_lock);
    free(f);
    free(out);
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

// The level of one frequency in a block (Goertzel), as power per sample.
typedef struct {
    float coeff;
    double power[TR_AUDIO_INPUTS];
    long n;
} tone_t;

static void tone_add(tone_t *t, const int16_t *f, int frames)
{
    for (int c = 0; c < TR_AUDIO_INPUTS; c++) {
        float s1 = 0, s2 = 0;
        for (int i = 0; i < frames; i++) {
            const float s0 = f[i * TR_AUDIO_INPUTS + c] + t->coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        t->power[c] += (s1 * s1 + s2 * s2 - t->coeff * s1 * s2) / frames;
    }
    t->n += frames;
}

static esp_err_t tone_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    int hz = 1000, ms = 1000, vol = 60;
    char q[48], v[8];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) {
        if (httpd_query_key_value(q, "hz", v, sizeof(v)) == ESP_OK)
            hz = atoi(v);
        if (httpd_query_key_value(q, "ms", v, sizeof(v)) == ESP_OK)
            ms = atoi(v);
        if (httpd_query_key_value(q, "vol", v, sizeof(v)) == ESP_OK)
            vol = atoi(v);
    }
    if (hz < 100 || hz > 7000 || ms < 100 || ms > 5000 || vol < 0 || vol > 100) {
        tr_ota_send_error(req, "400 Bad Request", "hz 100-7000, ms 100-5000, vol 0-100\n");
        return ESP_OK;
    }
    int16_t *f = malloc(CHUNK * TR_AUDIO_INPUTS * sizeof(int16_t));
    int16_t *out = malloc(CHUNK * sizeof(int16_t));
    if (!f || !out) {
        free(f);
        free(out);
        tr_ota_send_error(req, "500 Internal Server Error", "no memory\n");
        return ESP_OK;
    }
    const float w = 2.0f * (float)M_PI * hz / RATE;
    tone_t quiet = {.coeff = 2.0f * cosf(w)}, loud = quiet;
    xSemaphoreTake(audio_lock, portMAX_DELAY);
    esp_err_t err = audio_begin();
    if (err == ESP_OK) {
        err = tr_audio_volume(vol);
    }
    // 250 ms of silence first: the level at that frequency with no tone.
    memset(out, 0, CHUNK * sizeof(int16_t));
    const int quiet_chunks = RATE / 4 / CHUNK, tone_chunks = (int)((long)RATE * ms / 1000 / CHUNK);
    float phase = 0;
    for (int i = 0; err == ESP_OK && i < quiet_chunks + tone_chunks; i++) {
        if (i >= quiet_chunks) {
            for (int k = 0; k < CHUNK; k++) {
                out[k] = (int16_t)(16000 * sinf(phase)); // about -6 dBFS
                phase += w;
                if (phase > 2 * (float)M_PI)
                    phase -= 2 * (float)M_PI;
            }
        }
        err = tr_audio_write(out, CHUNK);
        if (err == ESP_OK) {
            err = tr_audio_read(f, CHUNK);
        }
        // Skip the first chunks of each part: the inputs settle, and the
        // sound needs a moment through the output buffers.
        if (err == ESP_OK && i >= 4 && i < quiet_chunks)
            tone_add(&quiet, f, CHUNK);
        if (err == ESP_OK && i >= quiet_chunks + 4)
            tone_add(&loud, f, CHUNK);
    }
    memset(out, 0, CHUNK * sizeof(int16_t));
    for (int i = 0; err == ESP_OK && i < 8; i++) { // flush silence so the speaker stops clean
        tr_audio_write(out, CHUNK);
        tr_audio_read(f, CHUNK);
    }
    xSemaphoreGive(audio_lock);
    free(f);
    free(out);
    if (err != ESP_OK) {
        tr_ota_send_error(req, "500 Internal Server Error", esp_err_to_name(err));
        return ESP_OK;
    }
    char text[320];
    int at = addf(text, 0, sizeof(text), "tone %d Hz, %d ms, volume %d\n", hz, ms, vol);
    for (int c = 0; c < TR_AUDIO_INPUTS; c++) {
        const double a = loud.n ? loud.power[c] / (loud.n / CHUNK) : 0;
        const double b = quiet.n ? quiet.power[c] / (quiet.n / CHUNK) : 0;
        const float rise = (a > 0 && b > 0) ? 10.0f * log10f((float)(a / b)) : 0;
        at = addf(text, at, sizeof(text), "input %d: tone %+.1f dB over silence%s\n", c + 1, rise,
                  rise > 20 ? " (heard)" : "");
    }
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_send(req, text, at);
}

// POST /test/screen?bright=50 (token): the backlight, 1 to 100 %.
static esp_err_t screen_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char q[24], v[8];
    int b = -1;
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "bright", v, sizeof(v)) == ESP_OK) {
        b = atoi(v);
    }
    if (b < 1 || b > 100) {
        tr_ota_send_error(req, "400 Bad Request", "bright=1 to 100\n");
        return ESP_OK;
    }
    if (tr_lcd_brightness(b) != ESP_OK) {
        tr_ota_send_error(req, "503 Service Unavailable", "no screen\n");
        return ESP_OK;
    }
    brightness = b;
    char text[32];
    const int len = snprintf(text, sizeof(text), "backlight %d %%\n", b);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_send(req, text, len);
}

esp_err_t test_start(void)
{
    audio_lock = xSemaphoreCreateMutex();
    static const httpd_uri_t uris[] = {
        {.uri = "/test/mic", .method = HTTP_GET, .handler = mic_get},
        {.uri = "/test/mic.wav", .method = HTTP_GET, .handler = wav_get},
        {.uri = "/test/tone", .method = HTTP_POST, .handler = tone_post},
        {.uri = "/test/screen", .method = HTTP_POST, .handler = screen_post},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        ESP_RETURN_ON_ERROR(tr_ota_add_uri(&uris[i]), TAG, "uri");
    }
    xTaskCreate(screen_task, "screen", 3072, NULL, 3, NULL);
    return ESP_OK;
}
