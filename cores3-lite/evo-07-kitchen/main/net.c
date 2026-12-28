// net: see net.h.
//
// One task does every request, one at a time. The answers are parsed into a
// spare copy and swapped in under a lock, so the screens always read a whole
// answer. Everything big lives in PSRAM: the two copies of each answer, the
// text buffer and the photos: the one coming, and PHOTO_SLOTS of them around
// the one on the screen (pcache.c), so that a swipe finds its photo here.
//
// The Worker is asked over HTTP/2 (h2.c): its zone challenges every HTTP/1.1
// request, which is all esp_http_client speaks. Its connection is kept open
// between requests: a new TLS handshake takes this chip seconds, and the tram
// and bus are asked every 30 s. If the Worker has closed it meanwhile, the
// request is made once more on a new one. The bridge is on the home network
// and is asked over plain HTTP/1.1.
#include "net.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "demo.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "h2.h"
#include "pcache.h"
#include "record.h"
#include "sdkconfig.h"
#include "tr_ota.h"

static const char *TAG = "net";

#define TEXT_MAX 8192 // the longest answer in text: the weather is about 4 KB

// How often each kind is asked while somebody looks, and how soon again
// after a failure, in ms.
static const int period_ms[NET_KINDS] = {15 * 60000, 30000, 10 * 60000, 4000};
static const int retry_ms[NET_KINDS] = {60000, 15000, 30000, 8000};

typedef struct {
    unsigned version;
    bool loading, failed, watched;
    int64_t ok_ms, try_ms; // the last good answer and the last try; 0: never
    char error[20];
} source_t;

// Photos kept in memory: the one on the screen, 4 ahead and 3 back. A swipe
// then shows its photo at once, and a slideshow of up to 8 photos asks the
// Worker for each of them only once. 1.2 MB of the 8 MB of PSRAM.
#define PHOTO_SLOTS 8

typedef struct {
    weather_t weather, weather_new;
    transit_t transit, transit_new;
    photos_t photos, photos_new;
    plugs_t plugs, plugs_new;
    char text[TEXT_MAX];
    uint16_t photo[PHOTO_SLOTS][PHOTO_BYTES / 2], photo_new[PHOTO_BYTES / 2];
} data_t;

typedef struct {
    int dev, sw;
    bool on;
    int64_t at_ms; // when the button was tapped
} plug_cmd_t;
// A tap older than this is not sent: a plug must not switch long after the
// finger left, when the network was slow.
#define PLUG_CMD_MAX_MS 10000

static data_t *d; // NULL: no memory for it, nothing is asked
static source_t src[NET_KINDS];
static SemaphoreHandle_t lock;
static TaskHandle_t task;
static volatile bool awake;
static volatile int photo_want = -1; // the photo the card asks for
static int photo_held[PHOTO_SLOTS];  // the photo in each d->photo, or -1
static int64_t photo_retry_ms;       // after a photo that did not come: not before this
static plug_cmd_t cmds[4];
static volatile int n_cmds;
static unsigned demo_plug_bits = 5, demo_reads;
static h2_t *worker; // the Worker's open connection, or NULL

// The Worker only over HTTPS: its token must not cross the network in clear.
static bool worker_set_up(void)
{
    return !strncmp(CONFIG_KITCHEN_URL, "https://", 8);
}

static bool plugs_set_up(void)
{
    return !strncmp(CONFIG_KITCHEN_PLUGS_URL, "http://", 7) ||
           !strncmp(CONFIG_KITCHEN_PLUGS_URL, "https://", 8);
}

bool net_demo(void)
{
    return CONFIG_KITCHEN_URL[0] == 0;
}

static bool set_up(net_kind_t kind)
{
    if (!d) {
        return false;
    }
    return kind == NET_PLUGS ? plugs_set_up() || (net_demo() && !CONFIG_KITCHEN_PLUGS_URL[0])
                             : worker_set_up() || net_demo();
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// ---- what the screens call ----

void net_info(net_kind_t kind, net_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->age_s = -1;
    if (!lock || kind >= NET_KINDS) {
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    const source_t *s = &src[kind];
    out->version = s->version;
    out->set_up = set_up(kind);
    out->loading = s->loading;
    out->failed = s->failed;
    out->age_s = s->ok_ms ? (int)((now_ms() - s->ok_ms) / 1000) : -1;
    strlcpy(out->error, s->error, sizeof(out->error));
    xSemaphoreGive(lock);
}

void net_awake(bool on)
{
    awake = on;
    if (on && task) {
        xTaskNotifyGive(task);
    }
}

void net_watch(net_kind_t kind, bool on)
{
    if (!lock || kind >= NET_KINDS) {
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    src[kind].watched = on;
    xSemaphoreGive(lock);
    if (on && task) {
        xTaskNotifyGive(task);
    }
}

void net_weather(weather_t *out)
{
    memset(out, 0, sizeof(*out));
    if (d) {
        xSemaphoreTake(lock, portMAX_DELAY);
        *out = d->weather;
        xSemaphoreGive(lock);
    }
}

void net_transit(transit_t *out)
{
    memset(out, 0, sizeof(*out));
    if (d) {
        xSemaphoreTake(lock, portMAX_DELAY);
        *out = d->transit;
        xSemaphoreGive(lock);
    }
}

void net_plugs(plugs_t *out)
{
    memset(out, 0, sizeof(*out));
    if (d) {
        xSemaphoreTake(lock, portMAX_DELAY);
        *out = d->plugs;
        xSemaphoreGive(lock);
    }
}

bool net_weather_now(int *temp, wx_icon_t *icon, int *warn_level)
{
    if (!d) {
        return false;
    }
    bool ok = false;
    xSemaphoreTake(lock, portMAX_DELAY);
    const weather_t *w = &d->weather;
    // A reading with no temperature and no forecast: nothing to show, not 0 degrees.
    const bool station = w->has_now && w->temp10 != KD_NONE;
    if (src[NET_WEATHER].version && (w->n_hours || station)) {
        *temp = station ? (w->temp10 + (w->temp10 < 0 ? -5 : 5)) / 10 : w->hours[0].temp;
        *icon = w->n_hours ? w->hours[0].icon : (wx_icon_t){WX_UNKNOWN, false};
        *warn_level = 0;
        for (int i = 0; i < w->n_warns; i++) {
            if (w->warns[i].level > *warn_level) {
                *warn_level = w->warns[i].level;
            }
        }
        ok = *temp != KD_NONE;
    }
    xSemaphoreGive(lock);
    return ok;
}

int net_photo_count(void)
{
    if (!d) {
        return 0;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    const int n = d->photos.n;
    xSemaphoreGive(lock);
    return n;
}

void net_photo_want(int index)
{
    if (task && photo_want != index) {
        photo_want = index;
        xTaskNotifyGive(task);
    }
}

bool net_photo_get(int index, uint16_t *canvas)
{
    if (!d) {
        return false;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    int slot = -1;
    for (int i = 0; i < PHOTO_SLOTS && index >= 0; i++) {
        if (photo_held[i] == index) {
            slot = i;
        }
    }
    if (slot >= 0) {
        memcpy(canvas, d->photo[slot], PHOTO_BYTES);
    }
    xSemaphoreGive(lock);
    return slot >= 0;
}

void net_plug_set(int dev, int sw, bool on)
{
    if (!lock) {
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    if (n_cmds < (int)(sizeof(cmds) / sizeof(cmds[0]))) {
        cmds[n_cmds++] = (plug_cmd_t){dev, sw, on, now_ms()};
    }
    xSemaphoreGive(lock);
    if (task) {
        xTaskNotifyGive(task);
    }
}

// ---- the task's side ----

static void begin(net_kind_t kind)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    src[kind].loading = true;
    src[kind].try_ms = now_ms();
    xSemaphoreGive(lock);
}

static void fail(net_kind_t kind, const char *error)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    source_t *s = &src[kind];
    if (!s->failed || strcmp(s->error, error)) {
        ESP_LOGW(TAG, "%d: %s", kind, error);
    }
    s->loading = false;
    s->failed = true;
    strlcpy(s->error, error, sizeof(s->error));
    xSemaphoreGive(lock);
}

static void photos_forget(void)
{
    for (int i = 0; i < PHOTO_SLOTS; i++) {
        photo_held[i] = -1;
    }
}

// The new answer is in its spare copy: swap it in.
static void publish(net_kind_t kind)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    if (kind == NET_WEATHER) {
        d->weather = d->weather_new;
    } else if (kind == NET_TRANSIT) {
        d->transit = d->transit_new;
    } else if (kind == NET_PHOTOS) {
        // A new list: the photos in memory may not be the same ones any more.
        if (memcmp(&d->photos, &d->photos_new, sizeof(d->photos))) {
            d->photos = d->photos_new;
            photos_forget();
        }
    } else {
        d->plugs = d->plugs_new;
    }
    source_t *s = &src[kind];
    s->version++;
    s->loading = s->failed = false;
    s->error[0] = 0;
    s->ok_ms = now_ms();
    xSemaphoreGive(lock);
}

static bool due(net_kind_t kind)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    const source_t *s = &src[kind];
    const bool wanted = s->watched || (kind == NET_WEATHER && awake);
    const bool is_due =
        wanted && set_up(kind) &&
        (!s->try_ms || now_ms() - s->try_ms >= (s->failed ? retry_ms[kind] : period_ms[kind]));
    xSemaphoreGive(lock);
    return is_due;
}

// One GET to the Worker, over HTTP/2 on the kept connection. The body goes to
// out (at most cap bytes). Returns the HTTP status, -1 with no answer, -2
// when the body is longer than cap.
// With a body, it is a POST of that body. A POST may be sent twice, when the
// kept connection turns out to be closed: the only one there is, a recording,
// goes to the same name both times.
static int worker_ask(const char *path, const uint8_t *body, int body_len, char *out, int cap,
                      int timeout_ms, int *len)
{
    *len = 0;
    char host[64];
    strlcpy(host, CONFIG_KITCHEN_URL + 8, sizeof(host)); // after "https://"
    host[strcspn(host, "/:")] = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        const bool reused = worker != NULL;
        if (!worker) {
            worker = h2_open(host, timeout_ms);
            if (!worker) {
                return -1;
            }
        }
        const int status =
            body ? h2_post(worker, path, "x-robot-token", CONFIG_KITCHEN_TOKEN,
                           "application/octet-stream", body, body_len, out, cap, timeout_ms, len)
                 : h2_get(worker, path, "x-robot-token", CONFIG_KITCHEN_TOKEN, out, cap, timeout_ms,
                          len);
        if (status != -1) {
            return status;
        }
        h2_close(worker);
        worker = NULL;
        if (!reused) {
            return -1;
        }
        ESP_LOGI(TAG, "the kept connection was closed: once more on a new one");
    }
    return -1;
}

static int worker_get(const char *path, char *out, int cap, int timeout_ms, int *len)
{
    return worker_ask(path, NULL, 0, out, cap, timeout_ms, len);
}

// A finished recording goes to the Worker's bucket (record.c says when).
static void send_recording(void)
{
    const uint8_t *file;
    int size, len = 0;
    char id[17], path[40], answer[96];
    if (!record_upload_take(&file, &size, id)) {
        return;
    }
    snprintf(path, sizeof(path), "/recordings/%s", id);
    const int64_t t0 = now_ms();
    const int status = worker_ask(path, file, size, answer, sizeof(answer), 30000, &len);
    ESP_LOGI(TAG, "recording, %d bytes: %d in %d ms", size, status, (int)(now_ms() - t0));
    record_upload_done(status);
}

// One request to the bridge, over HTTP/1.1 on a new connection. The body
// goes to out (at most cap bytes). Returns as worker_get.
static int bridge_request(bool post, const char *url, char *out, int cap, int timeout_ms, int *len)
{
    *len = 0;
    const esp_http_client_config_t c = {.url = url,
                                        .timeout_ms = timeout_ms,
                                        .crt_bundle_attach = esp_crt_bundle_attach,
                                        .disable_auto_redirect = true,
                                        .buffer_size = 2048,
                                        .buffer_size_tx = 1024};
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) {
        return -1;
    }
    esp_http_client_set_method(h, post ? HTTP_METHOD_POST : HTTP_METHOD_GET);
    if (CONFIG_KITCHEN_PLUGS_TOKEN[0]) {
        esp_http_client_set_header(h, "X-Token", CONFIG_KITCHEN_PLUGS_TOKEN);
    }
    int status = -1, n = 0;
    // timeout_ms is for each read, so a bridge that sends a byte now and then
    // could keep the task for hours. This is the limit for the whole body.
    const int64_t until = now_ms() + 2 * timeout_ms;
    if (esp_http_client_open(h, 0) == ESP_OK && esp_http_client_fetch_headers(h) >= 0) {
        status = esp_http_client_get_status_code(h);
        int r;
        while (n < cap && now_ms() < until && (r = esp_http_client_read(h, out + n, cap - n)) > 0) {
            n += r;
        }
        bool whole = now_ms() < until && esp_http_client_is_complete_data_received(h);
        if (!whole && n == cap) {
            char more;
            // Full: more to come means it does not fit. No more (a chunked
            // body ends with an empty read) means it is whole.
            if (now_ms() >= until) {
                status = -1;
            } else if (esp_http_client_read(h, &more, 1) > 0) {
                status = -2;
            } else {
                whole = esp_http_client_is_complete_data_received(h);
            }
        }
        if (status > 0 && !whole) {
            status = -1; // cut on the way
        }
    }
    if (status <= 0 && status != -2) {
        status = -1;
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    *len = n;
    return status;
}

// GET a text answer of the Worker (url is its path) or the bridge into
// d->text. Returns NULL when it is there, or why not.
static const char *get_text(bool from_worker, const char *url, int timeout_ms)
{
    static char error[20];
    int len;
    const int status = from_worker
                           ? worker_get(url, d->text, TEXT_MAX - 1, timeout_ms, &len)
                           : bridge_request(false, url, d->text, TEXT_MAX - 1, timeout_ms, &len);
    d->text[len] = 0;
    if (status == 200) {
        return NULL;
    }
    if (status == -1) {
        return "no answer";
    }
    if (status == -2) {
        return "answer too long";
    }
    snprintf(error, sizeof(error), "HTTP %d", status);
    return error;
}

static void fetch(net_kind_t kind)
{
    static const char *const paths[NET_KINDS] = {"/weather", "/transit", "/photos", "/api/plugs"};
    char url[160];
    const bool from_worker = kind != NET_PLUGS;
    snprintf(url, sizeof(url), "%s%s", from_worker ? "" : CONFIG_KITCHEN_PLUGS_URL, paths[kind]);
    begin(kind);
    const int64_t t0 = now_ms();
    // The Worker may have to ask AEMET twice for each of four things first.
    const char *error = get_text(from_worker, url,
                                 kind == NET_WEATHER ? 30000
                                 : kind == NET_PLUGS ? 5000
                                                     : 15000);
    if (!error) {
        const bool ok = kind == NET_WEATHER   ? weather_parse(d->text, &d->weather_new)
                        : kind == NET_TRANSIT ? transit_parse(d->text, &d->transit_new)
                        : kind == NET_PHOTOS  ? photos_parse(d->text, &d->photos_new)
                                              : plugs_parse(d->text, &d->plugs_new);
        error = ok ? NULL : "bad answer";
    }
    if (error) {
        fail(kind, error);
        return;
    }
    publish(kind);
    if (kind != NET_PLUGS) { // the plugs are asked every 4 s: too many lines
        ESP_LOGI(TAG, "%s: ok in %d ms", paths[kind], (int)(now_ms() - t0));
    }
}

// The photo to bring to memory now: the one the card asked for, and then
// those around it. -1: none. `name` gets its name, `wanted` whether it is
// the one the card waits for.
static int photo_pick(char name[PHOTO_NAME], bool *wanted)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    const int want = photo_want;
    int index = -1;
    if (src[NET_PHOTOS].watched && now_ms() >= photo_retry_ms) {
        index = pcache_next(photo_held, PHOTO_SLOTS, d->photos.n, want);
    }
    if (index >= 0) {
        strlcpy(name, d->photos.names[index], PHOTO_NAME);
        *wanted = index == want;
    }
    xSemaphoreGive(lock);
    return index;
}

// The photo in d->photo_new is photo `index`, called `name`: keep it, unless
// the list changed while it came.
static bool photo_keep(int index, const char *name)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    const int n = d->photos.n;
    const bool same = index < n && !strcmp(d->photos.names[index], name);
    const int slot = same ? pcache_slot(photo_held, PHOTO_SLOTS, n, photo_want) : -1;
    if (slot >= 0) {
        memcpy(d->photo[slot], d->photo_new, PHOTO_BYTES);
        photo_held[slot] = index;
        src[NET_PHOTOS].failed = false;
        src[NET_PHOTOS].error[0] = 0;
    }
    xSemaphoreGive(lock);
    return slot >= 0;
}

// One photo for each pass: the others wait their turn.
static void fetch_photo(void)
{
    char url[160], name[PHOTO_NAME];
    bool wanted = false;
    const int index = photo_pick(name, &wanted);
    if (index < 0) {
        return;
    }
    snprintf(url, sizeof(url), "/photos/%s", name);
    const int64_t t0 = now_ms();
    int len;
    const int status = worker_get(url, (char *)d->photo_new, PHOTO_BYTES, 20000, &len);
    if (status != 200 || len != PHOTO_BYTES) {
        ESP_LOGW(TAG, "photo %s: status %d, %d bytes", name, status, len);
        if (wanted) { // one that only came ahead of time is not missed yet
            fail(NET_PHOTOS, status == 200 ? "bad photo" : "no photo");
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        photo_retry_ms = now_ms() + 10000; // not at once again
        // It is in the list and not in the bucket: the list is old. Ask for a
        // new one now, but not over and over.
        if (status == 404 && now_ms() - src[NET_PHOTOS].ok_ms > 30000) {
            src[NET_PHOTOS].try_ms = 0;
        }
        xSemaphoreGive(lock);
        return;
    }
    if (photo_keep(index, name)) {
        ESP_LOGI(TAG, "photo %d of %d in %d ms%s", index + 1, net_photo_count(),
                 (int)(now_ms() - t0), wanted ? "" : ", ahead of time");
        xTaskNotifyGive(task); // the next one at once
    }
}

// The next switch the Home card asked for. True if there was one.
static bool next_cmd(plug_cmd_t *cmd)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool have = n_cmds > 0;
    if (have) {
        *cmd = cmds[0];
        n_cmds--;
        memmove(cmds, cmds + 1, (size_t)n_cmds * sizeof(cmds[0]));
    }
    xSemaphoreGive(lock);
    return have;
}

// The plugs are read again 1.5 s from now: the bridge needs a moment.
static void plugs_soon(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    src[NET_PLUGS].try_ms = now_ms() - period_ms[NET_PLUGS] + 1500;
    src[NET_PLUGS].failed = false;
    xSemaphoreGive(lock);
}

static void send_cmds(bool wifi)
{
    plug_cmd_t cmd;
    while (next_cmd(&cmd)) {
        if (!plugs_set_up()) { // the demo: it just switches
            demo_plug_bits ^= 1u << (cmd.dev & 31);
            plugs_soon();
            continue;
        }
        if (!wifi) {
            continue;
        }
        if (now_ms() - cmd.at_ms > PLUG_CMD_MAX_MS) {
            ESP_LOGW(TAG, "plug %d.%d: the tap is too old, not sent", cmd.dev, cmd.sw);
            plugs_soon();
            continue;
        }
        char url[200], answer[64];
        int len;
        snprintf(url, sizeof(url), "%s/api/plugs?dev=%d&sw=%d&on=%d", CONFIG_KITCHEN_PLUGS_URL,
                 cmd.dev, cmd.sw, cmd.on);
        const int status = bridge_request(true, url, answer, sizeof(answer), 5000, &len);
        ESP_LOGI(TAG, "plug %d.%d %s: HTTP %d", cmd.dev, cmd.sw, cmd.on ? "on" : "off", status);
        plugs_soon();
    }
}

// Made-up answers, through the same parsers.
static void demo_fetch(net_kind_t kind)
{
    const time_t tt = time(NULL);
    struct tm lt;
    localtime_r(&tt, &lt);
    const bool clock_set = tt > 1700000000;
    char date[24] = "2026-12-28";
    if (clock_set) {
        strftime(date, sizeof(date), "%Y-%m-%d", &lt);
    }
    begin(kind);
    bool ok = true;
    if (kind == NET_WEATHER) {
        demo_weather_text(d->text, TEXT_MAX, date, clock_set ? lt.tm_hour : 18);
        ok = weather_parse(d->text, &d->weather_new);
    } else if (kind == NET_TRANSIT) {
        demo_transit_text(d->text, TEXT_MAX, clock_set ? lt.tm_hour : 18,
                          clock_set ? lt.tm_min : 42);
        ok = transit_parse(d->text, &d->transit_new);
    } else if (kind == NET_PHOTOS) {
        int at = snprintf(d->text, TEXT_MAX, "kitchen 1 photos\n");
        for (int i = 0; i < DEMO_PHOTOS && at < TEXT_MAX; i++) {
            at += snprintf(d->text + at, TEXT_MAX - at, "p demo-%d.565 %d\n", i + 1, PHOTO_BYTES);
        }
        if (at < TEXT_MAX) {
            snprintf(d->text + at, TEXT_MAX - at, "end\n");
        }
        ok = photos_parse(d->text, &d->photos_new);
    } else {
        demo_plugs_json(d->text, TEXT_MAX, demo_plug_bits, ++demo_reads);
        ok = plugs_parse(d->text, &d->plugs_new);
    }
    if (ok) {
        publish(kind);
    } else {
        fail(kind, "bad demo");
    }
}

static void demo_photo_step(void)
{
    char name[PHOTO_NAME];
    bool wanted = false;
    const int index = photo_pick(name, &wanted);
    if (index < 0 || index >= DEMO_PHOTOS) {
        return;
    }
    demo_photo(index, d->photo_new);
    if (photo_keep(index, name)) {
        xTaskNotifyGive(task);
    }
}

static void net_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "%s",
             net_demo()        ? "no Worker in this build: made-up data"
             : worker_set_up() ? "the kitchen Worker is set"
                               : "the Worker's address must start with https://");
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
        const bool wifi = tr_ota_wifi_wait(0);
        send_cmds(wifi);
        for (int k = 0; k < NET_KINDS; k++) {
            const net_kind_t kind = (net_kind_t)k;
            if (!due(kind)) {
                continue;
            }
            const bool made_up = kind == NET_PLUGS ? !plugs_set_up() : net_demo();
            if (made_up) {
                demo_fetch(kind);
            } else if (!wifi) {
                fail(kind, "no Wi-Fi"); // and again at the next pass: no wait
            } else {
                fetch(kind);
            }
        }
        if (net_demo()) {
            demo_photo_step();
        } else if (wifi && worker_set_up()) {
            fetch_photo();
            send_recording();
        }
    }
}

void net_start(void)
{
    photos_forget();
    lock = xSemaphoreCreateMutex();
    d = heap_caps_calloc(1, sizeof(*d), MALLOC_CAP_SPIRAM);
    if (!lock || !d) {
        ESP_LOGE(TAG, "no memory for the network data (%u bytes of PSRAM)", (unsigned)sizeof(*d));
        d = NULL;
        return;
    }
    // Its stack in PSRAM too: a TLS handshake needs a deep one, and this
    // task never writes to the flash.
    if (xTaskCreateWithCaps(net_task, "net", 16384, NULL, 3, &task, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "no net task");
        task = NULL;
    }
}
