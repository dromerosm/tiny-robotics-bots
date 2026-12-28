// record: see record.h.
#include "record.h"
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "fridge.h"
#include "net.h"
#include "sensors.h"
#include "tr_ota.h"
#include "ui.h"

#define MAX_SAMPLES (SENSORS_MOTION_HZ * 300) // 5 minutes, 90 KB
#define MAX_EVENTS  64
// Each request comes with a beep, and the speaker shakes the board: on a desk
// the 990 Hz beep we first used showed as a move of 0.05 g, 0.2 s after the
// request (2026-12-28). So a request is written down this long after its
// beep began, when the beep is over, and nobody moves a door sooner.
#define AFTER_BEEP_MS 400

typedef struct {
    uint8_t kind, seconds;
    const char *text, *hint;
} step_t;

// One session, a little under 4 minutes. Each request has 7 s, as the
// sessions that tools/door-nn makes up for its own tests.
static const step_t script[] = {
    {REC_NOTHING, 8, "Stand still", "Hands off the door"},
    {REC_OPEN, 7, "Open the door", "as you always do"},
    {REC_CLOSE, 7, "Close it", "as you always do"},
    {REC_OPEN, 7, "Open the door", "as you always do"},
    {REC_CLOSE, 7, "Close it", "as you always do"},
    {REC_OPEN, 7, "Open slowly", ""},
    {REC_CLOSE, 7, "Close slowly", ""},
    {REC_OPEN, 7, "Open fast", ""},
    {REC_CLOSE, 7, "Close hard", ""},
    {REC_OPEN, 7, "Open a little", ""},
    {REC_CLOSE, 7, "Close gently", ""},
    {REC_OPEN, 7, "Open wide", ""},
    {REC_CLOSE, 7, "Close it", "let it fall shut"},
    {REC_KNOCK, 7, "Knock", "on the door, near me"},
    {REC_OPEN, 7, "Open the door", "as you always do"},
    {REC_NOTHING, 7, "Hold it open", "and do nothing"},
    {REC_CLOSE, 7, "Close it", "as you always do"},
    {REC_OTHER, 7, "Other door", "open and shut the freezer"},
    {REC_OPEN, 7, "Open the door", "with the other hand"},
    {REC_CLOSE, 7, "Close it", "with a push"},
    {REC_KNOCK, 7, "Knock", "on the side of the fridge"},
    {REC_OTHER, 7, "Shut a drawer", "or a cupboard near me"},
    {REC_OPEN, 7, "Open the door", "as you always do"},
    {REC_CLOSE, 7, "Close it", "as you always do"},
    {REC_NOTHING, 7, "Do nothing", ""},
    {REC_KNOCK, 7, "Knock", "on the door, far from me"},
    {REC_OTHER, 7, "Other door", "open and shut the freezer"},
    {REC_OPEN, 7, "Open the door", "as you always do"},
    {REC_CLOSE, 7, "Close it", "as you always do"},
    {REC_TAKE_OFF, 10, "Take me off", "and put me back"},
    {REC_NOTHING, 7, "Do nothing", ""},
};
#define STEPS ((int)(sizeof(script) / sizeof(script[0])))

static const char *TAG = "record";
// The recording is built in memory as the file itself: the header, the
// readings and, once it ends, the requests right after the last reading. So
// it can go out as it is, to the Worker and to GET /record.
#define HEADER    16
#define FILE_MAX  (HEADER + MAX_SAMPLES * 6 + MAX_EVENTS * 8)
#define RETRY_MS  60000
#define MAX_TRIES 10
static uint8_t *file;         // in the external RAM, taken once and kept
static int16_t (*samples)[3]; // inside file, after the header
static struct {
    uint32_t sample;
    uint8_t kind;
} events[MAX_EVENTS];
static volatile bool on;
static volatile int n_samples, n_events;
static volatile int file_len; // 0: no whole file
static volatile record_upload_t upload;
static char id[17], why[16];
static int tries;
static int64_t retry_ms;
// The ui task starts recordings and the net task sends them: `upload` says
// who may touch the file, and it changes under this lock.
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static int step;
static int64_t step_ms, last_ms; // when this request began; the last reading's time

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// A request, or the end, at this moment: the reading it falls on is the last
// one plus the time since then (the queue is read once a second).
static void mark(int kind, int64_t ms)
{
    if (n_events >= MAX_EVENTS) {
        return;
    }
    const int64_t ahead = last_ms ? (ms + AFTER_BEEP_MS - last_ms) * SENSORS_MOTION_HZ / 1000 : 0;
    events[n_events].sample = (uint32_t)(n_samples + (ahead > 0 ? ahead : 0));
    events[n_events].kind = (uint8_t)kind;
    n_events = n_events + 1;
}

bool record_start(void)
{
    if (!file) {
        file = heap_caps_malloc(FILE_MAX, MALLOC_CAP_SPIRAM);
    }
    if (!file) {
        file = heap_caps_malloc(FILE_MAX, MALLOC_CAP_DEFAULT);
    }
    if (!file) {
        ESP_LOGW(TAG, "no memory for a recording");
        return false;
    }
    taskENTER_CRITICAL(&mux);
    const bool busy = upload == REC_UP_SENDING; // net.c reads the file right now
    if (!busy) {
        upload = REC_UP_NONE;
    }
    taskEXIT_CRITICAL(&mux);
    if (busy) {
        return false;
    }
    samples = (int16_t(*)[3])(file + HEADER); // malloc gives 4-byte alignment or better
    on = false;
    file_len = 0;
    n_samples = n_events = 0;
    step = 0;
    last_ms = 0;
    step_ms = now_ms();
    fridge_record(true); // the accelerometer alone, as on battery
    mark(script[0].kind, step_ms);
    on = true;
    ESP_LOGI(TAG, "recording: %d requests", STEPS);
    return true;
}

void record_stop(void)
{
    if (!on) {
        return;
    }
    on = false;
    mark(REC_END, now_ms());
    fridge_record(false);
    const int ns = n_samples, ne = n_events;
    ESP_LOGI(TAG, "recorded %d readings, %d requests", ns, ne);
    if (ns < SENSORS_MOTION_HZ || ns > MAX_SAMPLES || ne < 1 || ne > MAX_EVENTS) {
        return; // under a second: nothing worth keeping
    }
    // The file: the header, the readings that are already in place, and the
    // requests. The ESP32-S3 is little-endian, as the file.
    memcpy(file, "KDR1", 4);
    memcpy(file + 4, &(uint16_t){SENSORS_MOTION_HZ}, 2);
    memcpy(file + 6, &(uint16_t){(uint16_t)ne}, 2);
    memcpy(file + 8, &(uint32_t){(uint32_t)ns}, 4);
    memset(file + 12, 0, 4);
    uint8_t *e = file + HEADER + ns * 6;
    for (int i = 0; i < ne; i++, e += 8) {
        // No request may point past the last reading.
        const uint32_t at = events[i].sample > (uint32_t)ns ? (uint32_t)ns : events[i].sample;
        memcpy(e, &at, 4);
        e[4] = events[i].kind;
        memset(e + 5, 0, 3);
    }
    file_len = HEADER + ns * 6 + ne * 8;
    // Its name at the Worker: 64 random bits. The same recording keeps it
    // across tries, so a second try never makes a second copy.
    snprintf(id, sizeof(id), "%08lx%08lx", (unsigned long)esp_random(),
             (unsigned long)esp_random());
    tries = 0;
    retry_ms = 0;
    why[0] = 0;
    upload = net_demo() ? REC_UP_NONE : REC_UP_WAITING;
}

bool record_upload_take(const uint8_t **out, int *len, char out_id[17])
{
    if (now_ms() < retry_ms) {
        return false;
    }
    taskENTER_CRITICAL(&mux);
    const bool mine = upload == REC_UP_WAITING && !on && file_len > 0;
    if (mine) {
        upload = REC_UP_SENDING;
    }
    taskEXIT_CRITICAL(&mux);
    if (!mine) {
        return false;
    }
    *out = file;
    *len = file_len;
    memcpy(out_id, id, sizeof(id));
    return true;
}

void record_upload_done(int status)
{
    if (upload != REC_UP_SENDING) {
        return;
    }
    if (status == 200) {
        ESP_LOGI(TAG, "recording %s is at the Worker", id);
        upload = REC_UP_SAVED;
        return;
    }
    if (status < 0) {
        strlcpy(why, "no answer", sizeof(why));
    } else {
        snprintf(why, sizeof(why), "HTTP %d", status);
    }
    // No answer, or the Worker is in trouble: again in a minute, a few times.
    // Anything else is a no (too big, full, wrong token): it stays here.
    const bool again = (status < 0 || (status >= 500 && status != 507)) && ++tries < MAX_TRIES;
    ESP_LOGW(TAG, "recording %s not sent (%s)%s", id, why, again ? ": again in a minute" : "");
    retry_ms = now_ms() + RETRY_MS;
    upload = again ? REC_UP_WAITING : REC_UP_FAILED;
}

void record_sample(const int16_t xyz[3], int64_t ms)
{
    if (!on || n_samples >= MAX_SAMPLES) {
        return;
    }
    memcpy(samples[n_samples], xyz, sizeof(samples[0]));
    last_ms = ms;
    n_samples = n_samples + 1;
}

void record_get(record_state_t *out)
{
    const int at = step < STEPS ? step : STEPS - 1;
    const int left = (int)((step_ms + script[at].seconds * 1000 - now_ms() + 999) / 1000);
    *out = (record_state_t){
        .on = on,
        .step = at + 1,
        .steps = STEPS,
        .kind = script[at].kind,
        .text = script[at].text,
        .hint = script[at].hint,
        .left_s = on && left > 0 ? left : 0,
        .samples = n_samples,
        .upload = upload,
    };
    strlcpy(out->why, why, sizeof(out->why));
}

bool record_tick(record_state_t *out)
{
    bool changed = false;
    const int64_t now = now_ms();
    if (on && now - step_ms >= script[step].seconds * 1000) {
        step++;
        step_ms = now;
        changed = true;
        if (step >= STEPS || n_samples >= MAX_SAMPLES) {
            record_stop();
        } else {
            mark(script[step].kind, now);
        }
    }
    record_get(out);
    return changed;
}

// ---- over the network ----

static esp_err_t record_get_file(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    if (on) {
        tr_ota_send_error(req, "409 Conflict", "a recording runs\n");
        return ESP_OK;
    }
    const int len = file_len;
    if (!file || len <= 0 || len > FILE_MAX) {
        tr_ota_send_error(req, "404 Not Found", "no recording yet\n");
        return ESP_OK;
    }
    // A session that starts meanwhile gives a wrong file, never a read
    // outside the buffer: len is taken once and is never above its size.
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = ESP_OK;
    const char *p = (const char *)file;
    for (int left = len; err == ESP_OK && left > 0;) {
        const int part = left < 4096 ? left : 4096;
        err = httpd_resp_send_chunk(req, p, part);
        p += part;
        left -= part;
    }
    return err == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : err;
}

static esp_err_t record_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char q[24], v[4];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) {
        q[0] = 0;
    }
    // The app does both, on the ui task: opening it starts a session, and
    // going back to the rest screen ends it.
    if (httpd_query_key_value(q, "start", v, sizeof(v)) == ESP_OK && v[0] == '1') {
        app_record_now();
    } else if (httpd_query_key_value(q, "stop", v, sizeof(v)) == ESP_OK && v[0] == '1') {
        ui_home();
    } else {
        tr_ota_send_error(req, "400 Bad Request", "start=1 or stop=1\n");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "ok\n");
}

esp_err_t record_http_start(void)
{
    static const httpd_uri_t get = {
        .uri = "/record", .method = HTTP_GET, .handler = record_get_file};
    static const httpd_uri_t post = {.uri = "/record", .method = HTTP_POST, .handler = record_post};
    const esp_err_t err = tr_ota_add_uri(&get);
    return err == ESP_OK ? tr_ota_add_uri(&post) : err;
}
