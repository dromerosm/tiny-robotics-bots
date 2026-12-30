// fridge: see fridge.h.
#include "fridge.h"
#include <time.h>
#include "door_nn.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "record.h"
#include "sensors.h"

#define SAMPLE_MS (1000 / SENSORS_MOTION_HZ)
#define BATCH     48
// The sensor's queue holds 2 KB: 3.4 s of readings with the gyroscope. A
// longer wait than this between two visits lost some.
#define GAP_MS 3000
// How often the queue is emptied. In its low power mode the sensor leaves
// that mode for each read (see sensors.c), so there it is read once a second.
#define EVERY_GYRO_MS  40
#define EVERY_MODEL_MS 1000

static const char *TAG = "fridge";
static door_t door;
static door_nn_t nn;
static bool want_gyro = true, gyro, started, sensor;
static volatile bool recording, restart;
static volatile int test_event; // a door_event_t asked for over the network, for tests
static int64_t start_try_ms = -100000, drained_ms, sample_ms;
static int day = -1, lost, same; // day: the year and the day of the year, as 2026364
static int16_t last_accel[3];
// What the card shows, kept here so it survives a change of detector.
static bool open_now, warned;
static bool nn_upright; // what the model said last: on a door, at rest
static int count, last_s, longest_s;
static int64_t opened_ms;
static int rate_n;
static int64_t rate_ms;
static float hz;

// The day's numbers live in NVS too, so a restart (an update, a battery that
// ran out) does not lose them. Written when one of them changes: a few dozen
// times a day.
typedef struct {
    int32_t day, count, last_s, longest_s;
} kept_t;

static void keep(void)
{
    const kept_t k = {day, count, last_s, longest_s};
    nvs_handle_t h;
    if (nvs_open("kitchen", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (nvs_set_blob(h, "door", &k, sizeof(k)) != ESP_OK || nvs_commit(h) != ESP_OK) {
        ESP_LOGW(TAG, "the door's numbers were not saved");
    }
    nvs_close(h);
}

static void bring_back(void)
{
    kept_t k;
    size_t len = sizeof(k);
    nvs_handle_t h;
    if (nvs_open("kitchen", NVS_READONLY, &h) != ESP_OK) {
        return; // nothing was ever saved
    }
    const bool ok = nvs_get_blob(h, "door", &k, &len) == ESP_OK && len == sizeof(k);
    nvs_close(h);
    if (!ok || k.count < 0 || k.count > 100000 || k.last_s < 0 || k.longest_s < 0) {
        return;
    }
    // If the day is over, the first tick with the clock set starts the count again.
    day = k.day;
    count = k.count;
    last_s = k.last_s;
    longest_s = k.longest_s;
    ESP_LOGI(TAG, "from before the restart: the door was opened %d times", count);
}

void fridge_use_gyro(bool on)
{
    want_gyro = on;
}

void fridge_record(bool on)
{
    recording = on;
    restart = true; // a clean start for the recording, and for the detector after it
}

void fridge_test(bool open)
{
    test_event = open ? DOOR_OPENED : DOOR_CLOSED;
}

static void start(int64_t now)
{
    start_try_ms = now;
    restart = false;
    gyro = want_gyro && !recording;
    started = sensors_motion_start(gyro);
    door_init(&door);
    door_nn_init(&nn);
    nn_upright = false;
    open_now = warned = false;
    drained_ms = sample_ms = rate_ms = now;
    rate_n = 0;
    if (started) {
        ESP_LOGI(TAG, "door detector: %s", gyro ? "gyroscope" : "accelerometer and model");
    }
}

// An event from either detector: the card's numbers follow it. An opening
// while the door is open is the open door moving, not a new one.
static door_event_t note(door_event_t e, int64_t ms)
{
    if (e == DOOR_OPENED && !open_now) {
        open_now = true;
        warned = false;
        opened_ms = ms;
        count++;
        keep();
        ESP_LOGI(TAG, "door open (%d today)", count);
        return e;
    }
    if (e == DOOR_CLOSED && open_now) {
        open_now = false;
        last_s = (int)((ms - opened_ms) / 1000);
        longest_s = last_s > longest_s ? last_s : longest_s;
        keep();
        ESP_LOGI(TAG, "door closed after %d s", last_s);
        return e;
    }
    if (e == DOOR_LEFT_OPEN && open_now && !warned) {
        warned = true;
        ESP_LOGW(TAG, "door left open");
        return e;
    }
    return DOOR_NONE;
}

static door_event_t feed(const sensors_motion_t *m, int64_t ms)
{
    if (gyro) {
        float w[3], a[3];
        for (int i = 0; i < 3; i++) {
            w[i] = m->gyro[i] / 16.4f;
            a[i] = m->accel[i] / 4096.0f;
        }
        const door_event_t e = door_update(&door, w, a, ms);
        if (!door.upright) {
            open_now = warned = false; // in a hand: no door to watch
        }
        return note(e, ms);
    }
    const door_nn_event_t n = door_nn_feed(&nn, m->accel);
    // Taken off the door or laid flat: no door to watch, as with the
    // gyroscope. Only when it was upright before: the model also says "not
    // upright" for its first 1.5 s and after lost readings, and an open door
    // must outlive those.
    const bool upright = door_nn_upright(&nn);
    if (nn_upright && !upright) {
        open_now = warned = false;
    }
    nn_upright = upright;
    door_event_t e = n == DOOR_NN_OPENING   ? DOOR_OPENED
                     : n == DOOR_NN_CLOSING ? DOOR_CLOSED
                                            : DOOR_NONE;
    if (n != DOOR_NN_NONE) {
        ESP_LOGI(TAG, "model: %s, %.2f", n == DOOR_NN_OPENING ? "opening" : "closing",
                 (double)door_nn_last_score(&nn));
    }
    // The model reports moves, not where the door is. So the times are kept
    // here: a minute open is a warning, half an hour is a closing it missed.
    if (e == DOOR_NONE && open_now) {
        const int open_s = (int)((ms - opened_ms) / 1000);
        e = open_s >= DOOR_GIVE_UP_S     ? DOOR_CLOSED
            : open_s >= DOOR_LEFT_OPEN_S ? DOOR_LEFT_OPEN
                                         : e;
    }
    return note(e, ms);
}

door_event_t fridge_tick(void)
{
    const int64_t now = esp_timer_get_time() / 1000;
    static bool brought;
    if (!brought) {
        brought = true;
        bring_back();
    }
    if (test_event) {
        const door_event_t e = (door_event_t)test_event;
        test_event = DOOR_NONE;
        return note(e, now);
    }
    if (!started || restart || gyro != (want_gyro && !recording)) {
        if (started || now - start_try_ms >= 10000) {
            start(now);
        }
        sensor = started;
        return DOOR_NONE;
    }
    if (now - drained_ms < (gyro ? EVERY_GYRO_MS : EVERY_MODEL_MS)) {
        return DOOR_NONE;
    }
    // A new day (once the clock is set): the count starts again.
    const time_t tt = time(NULL);
    if (tt > 1700000000) {
        struct tm lt;
        localtime_r(&tt, &lt);
        const int today = (lt.tm_year + 1900) * 1000 + lt.tm_yday;
        if (today != day) {
            // With no day yet (the clock was not set), the numbers are today's.
            if (day >= 0) {
                ESP_LOGI(TAG, "new day: the door was opened %d times", count);
                count = longest_s = 0;
            }
            day = today;
            keep();
        }
    }
    if (now - drained_ms > GAP_MS) {
        // Some readings are gone. The model needs them evenly spaced.
        lost++;
        door_nn_init(&nn);
        nn_upright = false;
        sample_ms = now;
    }
    drained_ms = now;
    static sensors_motion_t batch[BATCH];
    door_event_t out = DOOR_NONE;
    for (int pass = 0; pass < 8; pass++) {
        const int n = sensors_motion_read(batch, BATCH);
        sensor = n >= 0;
        if (n <= 0) {
            break;
        }
        // The last reading is from just now; the ones before it, 20 ms apart.
        int64_t ms = now - (int64_t)(n - 1) * SAMPLE_MS;
        ms = ms > sample_ms ? ms : sample_ms + 1;
        for (int i = 0; i < n; i++, ms += SAMPLE_MS) {
            // The same reading twice in a row is rare with a real sensor's
            // noise: many of them mean the queue gave entries twice.
            const int16_t *a = batch[i].accel;
            same += a[0] == last_accel[0] && a[1] == last_accel[1] && a[2] == last_accel[2];
            last_accel[0] = a[0], last_accel[1] = a[1], last_accel[2] = a[2];
            if (recording) {
                record_sample(a, ms);
                continue;
            }
            const door_event_t e = feed(&batch[i], ms);
            out = e == DOOR_NONE || out == DOOR_LEFT_OPEN ? out : e;
        }
        sample_ms = ms - SAMPLE_MS;
        rate_n += n;
        if (n < BATCH) {
            break;
        }
    }
    if (now - rate_ms >= 10000) {
        hz = rate_n * 1000.0f / (float)(now - rate_ms);
        rate_n = 0;
        rate_ms = now;
    }
    return out;
}

void fridge_get(fridge_t *out)
{
    const int64_t now = esp_timer_get_time() / 1000;
    *out = (fridge_t){
        .sensor = sensor,
        .upright = gyro ? door.upright : door_nn_upright(&nn),
        .open = open_now,
        .open_s = open_now ? (int)((now - opened_ms) / 1000) : 0,
        .count = count,
        .last_s = last_s,
        .longest_s = longest_s,
        .angle = gyro ? door.angle : 0,
        .gyro = gyro,
        .hz = hz,
        .lost = lost,
        .same = same,
        .score = door_nn_last_score(&nn),
    };
}
