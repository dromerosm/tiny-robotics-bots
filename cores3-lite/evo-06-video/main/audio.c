// audio: see audio.h.
#include "audio.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "codec.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tr_board.h"
#include "voice.h"

static const char *TAG = "audio";

#define BLOCK   (AUDIO_RATE / 50) // 20 ms
#define MIC_GAIN_DB 30            // ES7210 gain: what the echo canceller and the uplink gain were tuned with

static i2c_master_bus_handle_t bus;
static bool ready;
static volatile bool running;
static bool talking; // the codec and voice.c are on (from audio_talk_start to audio_talk_stop)
static volatile int volume = 85, aec_mode = 2; // 85 %: 6 dB under the loudest, checked by ear
static volatile float mic_level, spk_level;
static volatile bool muted;
static volatile int blocks, late;
static audio_send_fn send_fn;
static TaskHandle_t task;
static SemaphoreHandle_t done;
static int16_t *lr, *ref;
static uint8_t *ulaw;

static int ulaw_decode(uint8_t u)
{
    u = ~u;
    const int t = ((u & 0x0F) << 3) + 0x84;
    const int s = (t << ((u & 0x70) >> 4)) - 0x84;
    return u & 0x80 ? -s : s;
}

static float loudness(float mean_sq)
{
    const float db = 10 * log10f(mean_sq + 1) - 90.3f; // dBFS for 16-bit samples
    const float l = (db + 50) / 40;
    return l < 0 ? 0 : l > 1 ? 1 : l;
}

static int vol_db(int percent)
{
    return (100 - percent) * 60 / 100; // 100 % = 0 dB, 0 % = -60 dB
}

esp_err_t audio_start(void)
{
    esp_err_t err = tr_board_i2c(&bus);
    if (err != ESP_OK) {
        return err;
    }
    lr = heap_caps_malloc(BLOCK * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    ref = heap_caps_malloc(BLOCK * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    ulaw = heap_caps_malloc(BLOCK / 2, MALLOC_CAP_SPIRAM);
    done = xSemaphoreCreateBinary();
    if (!lr || !ref || !ulaw || !done) {
        return ESP_ERR_NO_MEM;
    }
    ready = true;
    return ESP_OK;
}

bool audio_ready(void)
{
    return ready;
}

// Every 20 ms: the microphones and the reference in, the cleaned u-law out. The I2S read paces it.
static void audio_task(void *arg)
{
    while (running) {
        if (codec_read(lr, ref, BLOCK) != BLOCK) {
            late++;
            continue;
        }
        const int n = voice_tx(lr, ref, BLOCK, ulaw);
        if (muted) {
            memset(ulaw, 0xFF, n); // u-law silence
        }
        // Loudness for the screen, on a log scale: -50 dBFS is 0, -10 dBFS is 1. What we send (decoded
        // u-law: the cleaned voice) and what the speaker plays (the amplifier output, the echo reference).
        float sq = 0, sr = 0;
        for (int i = 0; i < n; i++) {
            const int s = ulaw_decode(ulaw[i]);
            sq += (float)s * s;
        }
        for (int i = 0; i < BLOCK; i += 2) {
            sr += (float)ref[i] * ref[i];
        }
        mic_level = loudness(sq / (n ? n : 1));
        spk_level = loudness(sr / (BLOCK / 2));
        audio_send_fn s = send_fn;
        if (s) {
            s(ulaw, n);
        }
        blocks++;
    }
    xSemaphoreGive(done);
    vTaskSuspend(NULL); // audio_talk_stop() deletes it (its stack is in PSRAM)
}

esp_err_t audio_talk_start(audio_send_fn send)
{
    if (!ready || talking) {
        return ESP_ERR_INVALID_STATE;
    }
    const int e = codec_start(bus, AUDIO_RATE, MIC_GAIN_DB, vol_db(volume));
    if (e) {
        ESP_LOGE(TAG, "codec: %d", e);
        codec_stop();
        return ESP_FAIL;
    }
    if (voice_start(aec_mode)) {
        codec_stop();
        return ESP_ERR_NO_MEM;
    }
    talking = true;
    muted = false;
    send_fn = send;
    blocks = late = 0;
    running = true;
    // Core 0, above the network task (4) and below the playback (7): the echo canceller takes 1 to 4 ms of
    // each 20. Its stack in PSRAM: it never writes the flash.
    if (xTaskCreatePinnedToCoreWithCaps(audio_task, "audio", 4096, NULL, 6, &task, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        running = false;
        task = NULL;
        audio_talk_stop();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void audio_send_stop(void)
{
    if (!task) {
        return;
    }
    running = false;
    xSemaphoreTake(done, pdMS_TO_TICKS(500)); // one read: 20 ms
    vTaskDeleteWithCaps(task);
    task = NULL;
    send_fn = NULL;
    mic_level = spk_level = 0;
}

void audio_talk_stop(void)
{
    if (!talking) {
        return;
    }
    audio_send_stop();
    voice_stop();
    codec_stop();
    talking = false;
}

void audio_rx(const uint8_t *ulaw_in, int n)
{
    voice_rx(ulaw_in, n);
}

void audio_rx_opus(const uint8_t *p, int n)
{
    voice_rx_opus(p, n);
}

bool audio_rx_is_opus(void)
{
    return voice_opus();
}

float audio_mic_level(void)
{
    return mic_level;
}

float audio_speaker_level(void)
{
    return spk_level;
}

void audio_mute(bool on)
{
    muted = on;
}

bool audio_muted(void)
{
    return muted;
}

void audio_volume(int percent)
{
    volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    if (talking) {
        codec_volume(vol_db(volume));
    }
}

int audio_get_volume(void)
{
    return volume;
}

void audio_aec(int mode)
{
    aec_mode = mode < 0 ? 0 : mode > 2 ? 2 : mode;
}

void audio_stats(char *text, size_t size)
{
    char v[160] = "";
    if (talking) {
        voice_stats(v, sizeof(v));
    }
    snprintf(text, size, "audio: %s, volume %d %%, echo canceller %d, blocks %d, late %d, playback stack %d; %s\n",
             talking ? "on (talk)" : "off", volume, aec_mode, blocks, late, voice_stack_free(), v);
}
