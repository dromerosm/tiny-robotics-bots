// sound: see sound.h. 16 kHz mono through tr_audio (tr_board).
#include "sound.h"
#include <math.h>
#include <stdlib.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "settings.h"
#include "tr_board.h"

#define RATE  16000
#define CHUNK 256
// An alarm is never quieter than this, whatever the volume setting: a timer
// that ends in silence is worse than no timer.
#define ALARM_VOLUME 70

typedef struct {
    int hz; // 0: silence
    int ms;
    bool alarm; // at ALARM_VOLUME or more
} tone_t;

static QueueHandle_t queue;

static void play(const tone_t *t)
{
    static int16_t buf[CHUNK];
    const int total = RATE * t->ms / 1000;
    const float w = 2.0f * (float)M_PI * t->hz / RATE;
    for (int done = 0; done < total; done += CHUNK) {
        for (int i = 0; i < CHUNK; i++) {
            const int n = done + i;
            // A short fade in and out, so it does not click.
            const float env = n < 80 ? n / 80.0f : n > total - 160 ? (total - n) / 160.0f : 1.0f;
            buf[i] = n < total && t->hz ? (int16_t)(12000 * env * sinf(w * n)) : 0;
        }
        tr_audio_write(buf, CHUNK);
    }
}

static void sound_task(void *arg)
{
    static int16_t quiet[CHUNK];
    for (;;) {
        tone_t t;
        if (xQueueReceive(queue, &t, pdMS_TO_TICKS(2000)) != pdTRUE) {
            tr_audio_pause(true); // 2 s of silence: amplifier and MCLK off
            continue;
        }
        tr_audio_pause(false); // both calls do nothing if already in that state
        tr_audio_volume(t.alarm && settings.volume < ALARM_VOLUME ? ALARM_VOLUME : settings.volume);
        play(&t);
        tr_audio_write(quiet, CHUNK); // let the last chunk out
        tr_audio_write(quiet, CHUNK);
    }
}

esp_err_t sound_start(void)
{
    esp_err_t err = tr_audio_start(RATE);
    if (err != ESP_OK) {
        ESP_LOGW("sound", "no audio: %s", esp_err_to_name(err));
        return err;
    }
    queue = xQueueCreate(8, sizeof(tone_t));
    return xTaskCreateWithCaps(sound_task, "sound", 3072, NULL, 3, NULL, MALLOC_CAP_SPIRAM) ==
                   pdPASS
               ? ESP_OK
               : ESP_ERR_NO_MEM;
}

static void send(int hz, int ms, bool alarm)
{
    const tone_t t = {.hz = hz, .ms = ms, .alarm = alarm};
    if (queue && (alarm || settings.volume > 0)) {
        xQueueSend(queue, &t, 0); // drop it if the queue is full
    }
}

void sound_click(void)
{
    send(2400, 18, false);
}

void sound_beep(int hz, int ms)
{
    send(hz, ms, false);
}

void sound_alarm(void)
{
    for (int i = 0; i < 3; i++) {
        send(2800, 140, true);
        if (i < 2) {
            send(0, 90, true);
        }
    }
}
