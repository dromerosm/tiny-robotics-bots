// audio: see audio.h. The audio and echo canceller tasks of 04-talk's talk.c
// (from StackChan's 12-talk), with the tests and the network taken out.
//
// - audio (core 0): every AEC frame it plays the next piece of the voice
//   (or silence) and reads the same amount from the ES7210's four inputs.
//   It passes both microphones and the reference (what it played, delayed
//   to line up with the microphones) to the echo canceller;
// - aec (core 1): esp-sr's AEC on both microphones, then their average.
//
// The numbers (reference delay, filter length, volume) are 04-talk's,
// measured on this board.
#include "audio.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_aec.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "live.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "tr_board.h"

static const char *TAG = "audio";

// Powers of two: the indexes are free-running uint32_t, and `% size` must
// stay continuous when they wrap (after about 74 h).
#define RING     16384 // about 1 s of voice to play
#define MIC_RING 32768 // about 2 s of cleaned sound to send
_Static_assert((RING & (RING - 1)) == 0 && (MIC_RING & (MIC_RING - 1)) == 0, "powers of two");
#define MAX_DELAY 2048 // reference delay line, in samples
#define SLOTS     4    // frames on their way to the AEC
#define FILTER    4    // AEC filter, in frames
// Microphones through the echo canceller. Two (04-talk) take 136 KB of
// internal RAM, measured here; one takes about half, and leaves room for
// the video and WebRTC.
#define MICS 1
// The voice comes in 20 ms packets. After the buffer runs empty, play waits
// for PREFILL (fewer gaps); above MAX_BUFFERED the oldest part goes. With the
// camera on, packets come in bursts: 60 ms gave 20 to 50 gaps per talk.
#define PREFILL      (AUDIO_RATE * 160 / 1000)
#define MAX_BUFFERED (AUDIO_RATE * 400 / 1000)
// ES7210 inputs 0 and 2 are the microphones (1 is the amplifier's output).
#define MIC_A 0
#define MIC_B 2
static const int ref_delay = 79; // 04-talk's tone test

typedef struct {
    int16_t *s;
    uint32_t size;
    volatile uint32_t in, out;
} ring_t;
static ring_t voice = {.size = RING}, clean = {.size = MIC_RING};
static bool ready;             // audio_start() finished: the rings and tasks exist
static volatile bool loopback; // test: the voice we play goes up as the microphone

static volatile int mic_lost; // cleaned samples dropped: the sender fell behind

// Returns how many samples did not fit.
static int ring_push(ring_t *r, const int16_t *s, int n)
{
    int i = 0;
    for (; i < n && r->in - r->out < r->size; i++) {
        r->s[r->in % r->size] = s[i];
        r->in++;
    }
    return n - i;
}

static int ring_pop(ring_t *r, int16_t *s, int n)
{
    int got = 0;
    while (got < n && r->out != r->in) {
        s[got++] = r->s[r->out % r->size];
        r->out++;
    }
    return got;
}

static aec_handle_t *aec;
static int frame; // samples per AEC frame
static QueueHandle_t to_aec;
static int16_t *slots[SLOTS]; // the microphones, then the reference: each `frame` samples
static volatile float mic_level;
// Loudest 1 s of the microphone before and after the echo canceller (RMS).
static volatile int raw_peak_rms, clean_peak_rms;
static volatile int volume = 60; // 04-talk: 40 was too quiet
static volatile int frames10, aec_us, io_us, overruns, gaps, skips;
// How long each gap stayed silent, once the voice came back. A reply that
// ends also empties the buffer, so `gaps` counts the ends of replies too: the
// short ones are the cuts that can be heard in the middle of a sentence.
static volatile int gaps_short, gaps_mid, gaps_long, gap_ms;

// The tasks' buffers, made (and checked) by audio_start() before the tasks.
static int16_t *io_play, *io_in, *io_delay; // audio_task
static int16_t *aec_out, *aec_mono;         // aec_task

static void audio_task(void *arg)
{
    int16_t *play = io_play, *in = io_in, *delay = io_delay;
    uint32_t delay_pos = 0;
    int slot = 0, count = 0;
    bool waiting = true;
    int64_t gap_start = 0;
    int64_t t_io = 0, window = esp_timer_get_time();
    for (;;) {
        // Asleep (tr_sleep: never in a talk): stop the speaker, the
        // microphones and I2S until a touch wakes the robot. I2S keeps the
        // CPU awake, so without this there is no light sleep.
        if (tr_sleep_asleep()) {
            tr_audio_pause(true);
            ESP_LOGI(TAG, "asleep: audio stopped");
            tr_sleep_wait_awake();
            tr_audio_pause(false);
            ESP_LOGI(TAG, "awake: audio on again");
            voice.out = voice.in; // nothing old to play or to send
            clean.out = clean.in;
            waiting = true;
            window = esp_timer_get_time();
            count = 0;
            t_io = 0;
            continue;
        }
        if (waiting && voice.in - voice.out >= PREFILL) {
            waiting = false;
            if (gap_start) {
                const int ms = (int)((esp_timer_get_time() - gap_start) / 1000);
                if (ms < 250) {
                    gaps_short++;
                    gap_ms += ms;
                } else if (ms < 1000) {
                    gaps_mid++;
                    gap_ms += ms;
                } else {
                    gaps_long++;
                }
                gap_start = 0;
            }
        }
        const int got = waiting ? 0 : ring_pop(&voice, play, frame);
        if (!waiting && got < frame) {
            waiting = true;
            gaps++;
            gap_start = esp_timer_get_time();
        }
        memset(play + got, 0, (frame - got) * 2);
        const int64_t t0 = esp_timer_get_time();
        tr_audio_write(play, frame);
        tr_audio_read(in, frame);
        t_io += esp_timer_get_time() - t0;

        int16_t *s = slots[slot];
        for (int i = 0; i < frame; i++) {
            delay[delay_pos % MAX_DELAY] = play[i];
            s[i] = in[i * TR_AUDIO_INPUTS + MIC_A];
            if (MICS == 2) {
                s[frame + i] = in[i * TR_AUDIO_INPUTS + MIC_B];
            }
            s[MICS * frame + i] = delay[(delay_pos + MAX_DELAY - ref_delay) % MAX_DELAY];
            delay_pos++;
        }
        if (xQueueSend(to_aec, &slot, 0) == pdTRUE) {
            slot = (slot + 1) % SLOTS;
        } else {
            overruns++; // the AEC fell behind: this frame is lost
        }
        if (++count == 5 * AUDIO_RATE / frame) { // every 5 s
            const int64_t now = esp_timer_get_time();
            frames10 = count * 10 * 1000000LL / (now - window);
            io_us = t_io / count;
            count = 0;
            t_io = 0;
            window = now;
        }
    }
}

static void aec_task(void *arg)
{
    int16_t *out = aec_out, *mono = aec_mono;
    int slot, n = 0;
    int64_t t_sum = 0;
    for (;;) {
        xQueueReceive(to_aec, &slot, portMAX_DELAY);
        int16_t *s = slots[slot];
        const int64_t t0 = esp_timer_get_time();
        aec_process(aec, s, s + MICS * frame, out);
        t_sum += esp_timer_get_time() - t0;
        if (++n == 64) {
            aec_us = t_sum / n;
            n = 0;
            t_sum = 0;
        }
        int64_t sq_raw = 0;
        for (int i = 0; i < frame; i++) {
            sq_raw += s[i] * s[i];
        }
        int64_t sq = 0;
        for (int i = 0; i < frame; i++) {
            mono[i] = MICS == 2 ? (out[i] + out[frame + i]) / 2 : out[i];
            sq += mono[i] * mono[i];
        }
        if (!loopback) {
            mic_lost += ring_push(&clean, mono, frame);
        }
        mic_level = fminf(1.0f, sqrtf((float)sq / frame) / 3000.0f);
        static int frames, raw_max, clean_max;
        const int rr = (int)sqrtf((float)sq_raw / frame), cr = (int)sqrtf((float)sq / frame);
        raw_max = rr > raw_max ? rr : raw_max;
        clean_max = cr > clean_max ? cr : clean_max;
        if (++frames * frame >= AUDIO_RATE) { // every second
            raw_peak_rms = raw_max;
            clean_peak_rms = clean_max;
            frames = raw_max = clean_max = 0;
        }
    }
}

esp_err_t audio_start(void)
{
    esp_err_t err = tr_audio_start(AUDIO_RATE);
    if (err != ESP_OK) {
        return err;
    }
    tr_audio_volume(volume);
    live_mark("i2s");
    // 04-talk: full duplex mode, normal non-linear stage, its memory (about
    // 90 KB) in internal RAM (in PSRAM it took 28 ms of each 32).
    aec_config_t cfg = {
        .mic_num = MICS,
        .ref_num = 1,
        .out_num = MICS,
        .filter_length = FILTER,
        .sample_rate = AUDIO_RATE,
        .caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT,
        .mode = AEC_MODE_FD_LOW_COST,
        .nlp_level = AEC_NLP_LEVEL_NORMAL,
    };
    aec = aec_create_from_config(&cfg);
    if (!aec) {
        return ESP_FAIL;
    }
    live_mark("aec");
    frame = aec_get_chunksize(aec);
    voice.s = heap_caps_malloc(RING * 2, MALLOC_CAP_SPIRAM);
    clean.s = heap_caps_malloc(MIC_RING * 2, MALLOC_CAP_SPIRAM);
    to_aec = xQueueCreate(SLOTS - 2, sizeof(int)); // one being filled, one in the AEC
    if (!voice.s || !clean.s || !to_aec) {
        return ESP_ERR_NO_MEM;
    }
    for (int i = 0; i < SLOTS; i++) {
        slots[i] = heap_caps_aligned_alloc(16, frame * (MICS + 1) * 2, MALLOC_CAP_SPIRAM);
        if (!slots[i]) {
            return ESP_ERR_NO_MEM;
        }
    }
    io_play = heap_caps_malloc(frame * 2, MALLOC_CAP_SPIRAM);
    io_in = heap_caps_malloc(frame * TR_AUDIO_INPUTS * 2, MALLOC_CAP_SPIRAM);
    io_delay = heap_caps_calloc(MAX_DELAY, 2, MALLOC_CAP_SPIRAM);
    aec_out = heap_caps_aligned_alloc(16, frame * MICS * 2, MALLOC_CAP_INTERNAL);
    aec_mono = heap_caps_malloc(frame * 2, MALLOC_CAP_INTERNAL);
    if (!io_play || !io_in || !io_delay || !aec_out || !aec_mono) {
        return ESP_ERR_NO_MEM;
    }
    // The AEC on core 1, away from Wi-Fi and the WebRTC connection (core 0).
    // Both tasks or none: without either there is no microphone, and the
    // audio stays not ready (live_start() refuses).
    TaskHandle_t aec_h = NULL;
    if (xTaskCreatePinnedToCore(aec_task, "aec", 4096, NULL, 6, &aec_h, 1) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(audio_task, "audio", 4096, NULL, 7, NULL, 0) != pdPASS) {
        vTaskDelete(aec_h);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "AEC %s, frame %d", aec_get_config_string(aec), frame);
    ready = true;
    return ESP_OK;
}

int audio_clean_available(void)
{
    return clean.in - clean.out;
}

int audio_clean_read(int16_t *samples, int n)
{
    return ring_pop(&clean, samples, n);
}

void audio_clean_flush(void)
{
    clean.out = clean.in;
    mic_lost = 0; // counted again from the start of the next talk
}

static volatile int64_t last_play_us;

// OpenAI sends audio all the time, silence too: the voice is what is loud
// enough to hear.
#define VOICE_LEVEL 300

bool audio_voice_active(void)
{
    return esp_timer_get_time() - last_play_us < 700000;
}

void audio_play(const int16_t *samples, int n)
{
    for (int i = 0; i < n; i++) {
        if (samples[i] > VOICE_LEVEL || samples[i] < -VOICE_LEVEL) {
            // Played after what is already buffered: count until then.
            last_play_us =
                esp_timer_get_time() + (int64_t)(voice.in - voice.out) * 1000000 / AUDIO_RATE;
            break;
        }
    }
    if (voice.in - voice.out > MAX_BUFFERED) {
        voice.out = voice.in - PREFILL; // too far behind: drop the oldest part
        skips++;
    }
    ring_push(&voice, samples, n);
    if (loopback) {
        ring_push(&clean, samples, n);
    }
}

void audio_play_flush(void)
{
    voice.out = voice.in;
    gaps = skips = gaps_short = gaps_mid = gaps_long = gap_ms =
        0; // counted per talk (this runs when a talk ends)
}

float audio_mic_level(void)
{
    return mic_level;
}

void audio_volume(int percent)
{
    volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    tr_audio_volume(volume);
}

void audio_stats(char *text, size_t size)
{
    snprintf(text, size,
             "audio: %d frames per 10 s (real time: %d), AEC %d us, play+record %d us per %d us "
             "frame; AEC overruns %d, voice gaps %d (silent under 250 ms %d, 250 ms to 1 s %d, "
             "over 1 s %d; %d ms silent in those under 1 s), skips %d, buffered %d ms, volume %d; "
             "microphone lost in this talk (the sender fell behind) %d ms\n"
             "microphone RMS (loudest frame of the last second): %d before the echo canceller, %d "
             "after\n",
             frames10, frame ? 10 * AUDIO_RATE / frame : 0, aec_us, io_us,
             frame ? frame * 1000000 / AUDIO_RATE : 0, overruns, gaps, gaps_short, gaps_mid,
             gaps_long, gap_ms, skips, (int)((voice.in - voice.out) * 1000 / AUDIO_RATE), volume,
             mic_lost * 1000 / AUDIO_RATE, raw_peak_rms, clean_peak_rms);
}

bool audio_ready(void)
{
    return ready;
}

#if CONFIG_EVO06_DEBUG
void audio_loopback(bool on)
{
    loopback = on;
}

int audio_clean_last(int16_t *dst, int n)
{
    if (!ready) {
        return 0;
    }
    if (n > (int)clean.size) {
        n = (int)clean.size;
    }
    const uint32_t end = clean.in;
    for (int i = 0; i < n; i++) {
        dst[i] = clean.s[(end - n + i) % clean.size];
    }
    return n;
}
#endif
