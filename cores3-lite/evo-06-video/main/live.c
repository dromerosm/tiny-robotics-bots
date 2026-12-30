// live: see live.h.
//
// The pieces, and where they run:
// - webrtc.c, our own WebRTC: the offer, ICE, DTLS, SRTP and the data channel over one UDP socket.
// Its network
//   task (core 0) reads the socket: their voice goes to audio_rx(), the data channel's text to
//   on_text().
// - "talk" task (core 0, 16 KB of stack in PSRAM for mbedTLS): the session's steps (offer through
// the Worker,
//   connect, the end) and the camera on and off.
// - audio.c's task (core 0): every 20 ms the microphones, the echo canceller and 160 bytes of PCMU
// to send.
// - video.c's task (core 1) gives each H.264 frame to video_out().
//
// No STUN or TURN server: OpenAI's side has a public address, so our host candidates are enough.
#include "live.h"
#include "json_text.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#include "crash.h"
#include "crypto_check.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "tr_ota.h"
#include "tr_board.h"
#include "ui.h"
#include "video.h"
#include "webrtc.h"

static const char *TAG = "live";

#define MAX_TALK_US (5 * 60 * 1000000LL) // a talk ends after 5 minutes
#define CONNECT_US  (20 * 1000000LL)     // tap to session.started, at most
// On standby for this long (the Worker sets OpenAI's idle timeout): the talk was forgotten, so end
// it.
#define STANDBY_END_US (2 * 60 * 1000000LL)

static volatile live_state_t state = LIVE_OFF;
static volatile bool close_asked, restart_asked, cam_on;
static volatile bool held; // Check owns the audio and the camera: no talk
static portMUX_TYPE state_lock =
    portMUX_INITIALIZER_UNLOCKED; // state, restart_asked and held together
static volatile bool talked; // a talk went live since the boot: its numbers are on the Info pages
// The session is on standby (session.paused) since t_standby.
static volatile bool standby;
static volatile int64_t t_standby;
static char voice[24] = "senda"; // gpt-live-1.2's Spanish (Spain) voice
static EXT_RAM_BSS_ATTR char last_error[120];

// The whole talk for the screen, in PSRAM: each turn is a marker byte
// (LOG_YOU or LOG_BOT) and its words. Deltas of the same side go on the
// same turn. When it is full the oldest turns go. Cleared when a talk ends.
#define LOG_SIZE 32768
#define LOG_YOU  '\x01'
#define LOG_BOT  '\x02'
static char *talk_log;
static int log_len;
static char log_who;
static unsigned log_version;
static SemaphoreHandle_t log_lock;

static void log_add(char who, const char *piece)
{
    if (!talk_log) {
        return;
    }
    xSemaphoreTake(log_lock, portMAX_DELAY);
    if (who != log_who) { // a new turn: no leading spaces
        while (*piece == ' ') {
            piece++;
        }
    }
    // A sentence that starts with no space after the last one ends ("visto.La").
    const bool gap = who == log_who && log_len > 0 && strchr(".?!:", talk_log[log_len - 1]) &&
                     *piece && *piece != ' ';
    const int n = (int)strlen(piece), need = n + (who != log_who) + gap + 1;
    if (need < LOG_SIZE / 2 && log_len + need >= LOG_SIZE) {
        // Drop the oldest turns: from the first marker after a quarter.
        int cut = LOG_SIZE / 4;
        while (cut < log_len && talk_log[cut] != LOG_YOU && talk_log[cut] != LOG_BOT) {
            cut++;
        }
        memmove(talk_log, talk_log + cut, log_len - cut);
        log_len -= cut;
        if (log_len == 0) {
            log_who = 0;
        }
    }
    if (log_len + need < LOG_SIZE) {
        if (who != log_who) {
            talk_log[log_len++] = who;
            log_who = who;
        }
        if (gap) {
            talk_log[log_len++] = ' ';
        }
        memcpy(talk_log + log_len, piece, n);
        log_len += n;
        talk_log[log_len] = 0;
        log_version++;
    }
    xSemaphoreGive(log_lock);
}

static void log_clear(void)
{
    if (!talk_log) {
        return;
    }
    xSemaphoreTake(log_lock, portMAX_DELAY);
    log_len = 0;
    talk_log[0] = 0;
    log_who = 0;
    log_version++;
    xSemaphoreGive(log_lock);
}

int live_talk_copy(char *dst, int size, unsigned *version)
{
    if (!talk_log || size < 1) {
        return 0;
    }
    xSemaphoreTake(log_lock, portMAX_DELAY);
    const int n = log_len < size - 1 ? log_len : size - 1;
    memcpy(dst, talk_log + log_len - n, n); // the newest part, if dst is small
    dst[n] = 0;
    *version = log_version;
    xSemaphoreGive(log_lock);
    return n;
}

unsigned live_talk_version(void)
{
    return log_version;
}

static volatile bool connected, session_closed;
static bool audio_mine; // this talk started the audio (Check may own it otherwise)
static TaskHandle_t talk_task_h;

// Numbers for the screen and GET /video.
static volatile int audio_tx, audio_rx_n, tx_count, rx_count, dc_msgs, delegations;
static volatile int64_t t_tap, t_connected, t_live;
static volatile int64_t window;
static EXT_RAM_BSS_ATTR char connect_why[160];
static int connect_rc;
static int cert_fails;      // the Worker's certificate check failed, in a row
static bool restart_wanted; // twice: restart once the talk is over

static EXT_RAM_BSS_ATTR char boot_marks[400];

void live_mark(const char *step)
{
    const size_t n = strlen(boot_marks);
    snprintf(boot_marks + n, sizeof(boot_marks) - n, "%s %u, ", step,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
}

static volatile uint32_t
    error_seq; // one more for each error: the screen dismisses one by its number

uint32_t live_error_seq(void)
{
    return error_seq;
}

static void set_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_error, sizeof(last_error), fmt, ap);
    va_end(ap);
    error_seq++;
    ESP_LOGW(TAG, "%s", last_error);
}

// ---------------------------------------------------------------------------
// The session's events, on the data channel

// The types of the events received, in order, a repeat written once: to see what the API sends (GET
// /video).
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
static void cpu_mark(void);
#endif
static EXT_RAM_BSS_ATTR char event_types[600];
#if CONFIG_EVO06_DEBUG
static char last_event[700];       // the last event that is not a transcript delta, cut
static char last_heard_event[300]; // the last input transcript event, cut
#endif
static char last_type[56];

static void note_type(const char *type)
{
    if (strcmp(type, last_type) == 0) {
        return;
    }
    snprintf(last_type, sizeof(last_type), "%s", type);
    const size_t n = strlen(event_types);
    if (n + strlen(type) + 2 < sizeof(event_types)) {
        snprintf(event_types + n, sizeof(event_types) - n, "%s ", type);
    }
}

static void on_event(const char *msg)
{
    char type[56];
    if (!json_str(msg, "type", type, sizeof(type))) {
        return;
    }
    dc_msgs++;
    note_type(type);
#if CONFIG_EVO06_DEBUG
    if (!strstr(type, "transcript.delta")) {
        snprintf(last_event, sizeof(last_event), "%s", msg);
    }
#endif
    char t[160] = "";
    // The words go to the talk log only (the screen and GET /video), never
    // to ESP_LOG: the log ring outlives the talk.
    if (strcmp(type, "session.output_transcript.delta") == 0) {
        if (json_str(msg, "delta", t, sizeof(t))) {
            log_add(LOG_BOT, t);
        }
    } else if (strcmp(type, "session.input_transcript.delta") == 0) {
#if CONFIG_EVO06_DEBUG
        snprintf(last_heard_event, sizeof(last_heard_event), "%s", msg);
#endif
        if (json_str(msg, "delta", t, sizeof(t))) {
            log_add(LOG_YOU, t);
        }
    } else if (strcmp(type, "session.started") == 0) {
        t_live = esp_timer_get_time();
        talked = true;
        state = LIVE_TALKING;
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
        cpu_mark();
#endif
        ESP_LOGI(TAG, "live %lld ms after the tap", (t_live - t_tap) / 1000);
    } else if (strcmp(type, "session.paused") == 0) {
        t_standby = esp_timer_get_time();
        standby = true;
        ESP_LOGI(TAG, "standby");
    } else if (strcmp(type, "session.resumed") == 0) {
        standby = false;
    } else if (strcmp(type, "session.delegation.created") == 0) {
        delegations++;
    } else if (strcmp(type, "session.closed") == 0) {
        session_closed = true;
        close_asked = true;
    } else if (strcmp(type, "error") == 0) {
        json_str(msg, "message", t, sizeof(t));
        set_error("API: %s", t);
    }
}

static bool send_event(const char *json)
{
    return connected && webrtc_channel_open() && webrtc_send_text(json) == 0;
}

// ---------------------------------------------------------------------------
// webrtc.c's sinks, on its network task

// A data channel message: JSON text, ended by a zero in sctp.c's buffer (no copy).
static void on_text(char *s, int n)
{
    if (n > 0) {
        on_event(s);
    }
}

static void on_audio(const uint8_t *p, int n, bool opus)
{
    if (!p) { // n packets lost: only Opus can conceal them
        if (opus) {
            audio_rx_opus(NULL, n);
        }
        return;
    }
    if (opus) {
        audio_rx_opus(p, n);
    } else {
        audio_rx(p, n);
    }
    rx_count++;
}

// ---------------------------------------------------------------------------
// Sending: the microphones (audio task) and the camera (video task)

static void count_second(void)
{
    const int64_t now = esp_timer_get_time();
    if (now - window >= 1000000) {
        audio_tx = tx_count;
        audio_rx_n = rx_count;
        tx_count = rx_count = 0;
        window = now;
    }
}

static void audio_out(const uint8_t *ulaw, int n)
{
    webrtc_audio(ulaw, n);
    tx_count++;
    count_second();
    tr_sleep_activity(); // a talk keeps the board awake
}

static void video_out(const uint8_t *h264, int len, int64_t ts_us)
{
    webrtc_video(ts_us - t_tap, h264, len);
}

#if CONFIG_EVO06_DEBUG
// POST /video?test=encode: encode, send nothing.
static void video_discard(const uint8_t *h264, int len, int64_t ts_us)
{
}
#endif

// ---------------------------------------------------------------------------
// The session

// The Worker's address: TALK_URL is 04-talk's wss://.../live; ours is https://.../rtc on the same
// Worker.
static void live_url(char *url, size_t size)
{
    const char *u = CONFIG_TALK_URL;
    const char *host = strstr(u, "://");
    host = host ? host + 3 : u;
    const char *path = strchr(host, '/');
    const int host_len = path ? (int)(path - host) : (int)strlen(host);
    snprintf(url, size, "https://%.*s/rtc?voice=%s", host_len, host, voice);
}

#if CONFIG_EVO06_DEBUG
// TLS alone, for tests: n HTTPS GETs of the Worker's / (no /rtc: nothing reaches OpenAI), from a
// task with its stack in PSRAM as the talk's. Counts the handshakes that passed the certificate
// check.
static volatile int tls_ok, tls_fail, tls_left, tls_ms, tls_warm, tls_st, tls_len;
static volatile bool tls_whole;
static char crypto_text[96];

static void no_audio_out(const uint8_t *ulaw, int n)
{
}

static void crypto_task(void *arg)
{
    char text[96];
    crypto_check(text, sizeof(text));
    memcpy(crypto_text, text, sizeof(text));
    vTaskDeleteWithCaps(NULL);
}

static void tls_task(void *arg)
{
    char url[160];
    live_url(url, sizeof(url));
    *strstr(url, "/rtc") = 0;
    strcat(url, "/");
    static EXT_RAM_BSS_ATTR char body[1500];
    memset(body, 'v', sizeof(body) - 1);
    for (;;) {
        // webrtc.c's https_post(), to / with no token. It takes a
        // prewarmed connection (POST /video?warm=1) as a talk would.
        bool warm = false;
        const int64_t t0 = esp_timer_get_time();
        bool whole = false;
        int len = 0;
        tls_st = webrtc_https_test(url, body, &warm, &whole, &len);
        tls_whole = whole;
        tls_len = len;
        const bool ok = tls_st > 0; // any answer: Cloudflare says 403, no token
        tls_ms = (int)((esp_timer_get_time() - t0) / 1000);
        tls_warm += warm;
        if (ok) {
            tls_ok++;
        } else {
            tls_fail++;
        }
        tr_sleep_activity();
        // Ends when its own count runs out, without reading tls_left again: a new test may have
        // set it meanwhile, and that one has its own task.
        if (__atomic_sub_fetch(&tls_left, 1, __ATOMIC_ACQ_REL) <= 0) {
            break;
        }
    }
    vTaskDeleteWithCaps(NULL);
}
#endif

// In this order: nothing sends (the camera, then the microphones), then the network task goes
// (nothing calls our sinks), then their voice stops.
static void session_end(void)
{
    state = LIVE_CLOSING;
    video_off(); // the microphones and the camera stop first: the talk is over for the user now,
    if (audio_mine) { // not once the server has answered
        audio_send_stop();
    }
    if (connected && webrtc_channel_open() && !session_closed &&
        send_event("{\"type\":\"session.close\"}")) {
        for (int i = 0; i < 20 && !session_closed; i++) { // 1 s at most
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    connected = false;
    webrtc_close();
    webrtc_sinks(NULL, NULL);
    if (audio_mine) {
        audio_talk_stop();
        audio_mine = false;
    }
#if CONFIG_EVO06_DEBUG
    last_event[0] = last_heard_event[0] = 0;
#endif
    log_clear();
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    ESP_LOGI(TAG, "talk ended after %lld s; internal RAM lowest %u KB",
             (esp_timer_get_time() - t_tap) / 1000000,
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024);
}

static bool session_open(void)
{
    char url[160];
    live_url(url, sizeof(url));
    webrtc_sinks(on_audio, on_text); // before connecting: the channel can open and talk at once
    connect_rc = webrtc_connect(url, CONFIG_TALK_TOKEN, connect_why, sizeof(connect_why));
    if (connect_rc) {
        static const char *steps[] = {"",     "network", "the Worker", "the answer", "ICE",
                                      "DTLS", "SRTP",    "cancelled",  "this board"};
        if (close_asked) { // Cancel: not an error
            return false;
        }
        if (webrtc_cert_failed()) {
            // A valid chain failed this check until a restart when the crypto DMA was bad
            // (esp-idf#18640; fixed by v6.1.1 and crypto_claim_dma). If it comes back: test the
            // crypto units and, after the second failure in a row, restart.
            char check[96];
            crypto_check(check, sizeof(check));
            cert_fails++;
            ESP_LOGW(TAG, "the Worker's certificate check failed (%d in a row); self-test: %s",
                     cert_fails, check);
            set_error("certificate check failed; self-test: %s%s", check,
                      cert_fails >= 2 ? "; restarting" : "");
            if (cert_fails >= 2) {
                restart_wanted = true;
                char note[160];
                snprintf(note, sizeof(note), "certificate check failed twice; self-test: %s",
                         check);
                crash_note(note);
            }
            return false;
        }
        cert_fails = 0;
        set_error("%s: %s", -connect_rc < 9 ? steps[-connect_rc] : "connect", connect_why);
        return false;
    }
    cert_fails = 0;
    t_connected = esp_timer_get_time();
    connected = true;
    ESP_LOGI(TAG, "connected %lld ms after the tap", (t_connected - t_tap) / 1000);
    const esp_err_t err = audio_talk_start(audio_out);
    if (err != ESP_OK) {
        set_error("audio: %s", esp_err_to_name(err));
        return false;
    }
    audio_mine = true;
    return true;
}

static void talk_loop(void);

static void talk_task(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (state != LIVE_CONNECTING) {
            continue;
        }
        last_error[0] = event_types[0] = last_type[0] = connect_why[0] = 0;
#if CONFIG_EVO06_DEBUG
        last_event[0] = last_heard_event[0] = 0;
#endif
        log_clear();
        session_closed = connected =
            false; // close_asked: cleared by live_start(), so an early Cancel counts
        t_connected = t_live = 0;
        delegations = dc_msgs = 0;
        tx_count = rx_count = 0;
        window = esp_timer_get_time();
        esp_wifi_set_ps(WIFI_PS_NONE); // no modem sleep in a talk: less delay
        if (!CONFIG_TALK_URL[0] || !CONFIG_TALK_TOKEN[0]) {
            set_error("no Worker set (TALK_URL, TALK_TOKEN)");
        } else if (session_open()) {
            talk_loop();
        }
        session_end();
        // Off, and a tap on Home while it was closing starts the next talk: both under the lock, so
        // that tap is either seen here or finds the state off.
        taskENTER_CRITICAL(&state_lock);
        state = LIVE_OFF;
        const bool again = restart_asked;
        restart_asked = false;
        taskEXIT_CRITICAL(&state_lock);
        if (restart_wanted) {
            vTaskDelay(pdMS_TO_TICKS(4000)); // the error on the screen for a moment
            esp_restart();
        }
        if (again) {
            live_start();
        }
    }
}

// The talk, from connected until it ends (Cancel, End, an error or the time limit).
static void talk_loop(void)
{
    bool video_sending = false;
    while (!close_asked && esp_timer_get_time() - t_tap < MAX_TALK_US) {
        // The video runs only while it is wanted: CAM on, the session started and not on standby.
        // OpenAI bills video by the minute, so off means off: the camera and the encoder stop. On
        // again starts with a key frame.
        const bool want_video = state == LIVE_TALKING && cam_on && !standby;
        if (want_video != video_sending) {
            if (want_video) {
                video_on(video_out);
            } else {
                video_off();
            }
            video_sending = want_video;
        }
        if (webrtc_want_key()) {
            video_key_frame();
        }
        if (standby && esp_timer_get_time() - t_standby > STANDBY_END_US) {
            ESP_LOGI(TAG, "standby for 2 min: the talk ends");
            break;
        }
        if (state == LIVE_CONNECTING && esp_timer_get_time() - t_tap > CONNECT_US) {
            set_error("no session.started");
            break;
        }
        if (!webrtc_alive()) { // no answer to our consent checks for 30 s
            set_error("connection lost");
            break;
        }
        count_second(); // also when the microphones stop
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

// ---------------------------------------------------------------------------

esp_err_t live_init(void)
{
    log_lock = xSemaphoreCreateMutex();
    talk_log = heap_caps_calloc(1, LOG_SIZE, MALLOC_CAP_SPIRAM);
    if (!log_lock || !talk_log) {
        return ESP_ERR_NO_MEM;
    }
    // The DTLS key and certificate (ECDSA P-256): made now, kept until a restart.
    if (webrtc_init()) {
        ESP_LOGE(TAG, "no DTLS identity");
    }
    live_mark("cert");
    // Without it a talk cannot work: live_start() then refuses (an error here would stop the boot,
    // and with it the updates over Wi-Fi). Its stack in PSRAM: mbedTLS needs a lot of it, internal
    // RAM is what runs out.
    if (xTaskCreatePinnedToCoreWithCaps(talk_task, "talk", 16384, NULL, 4, &talk_task_h, 0,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        talk_task_h = NULL;
        ESP_LOGE(TAG, "no memory for the talk task");
    }
    return ESP_OK;
}

void live_start(void)
{
    taskENTER_CRITICAL(&state_lock);
    const bool busy = state != LIVE_OFF || held;
    if (state != LIVE_OFF && (close_asked || state == LIVE_CLOSING)) {
        restart_asked = true; // still closing: start again once it is done
    }
    taskEXIT_CRITICAL(&state_lock);
    if (busy) {
        if (held) {
            ESP_LOGW(TAG, "no talk while the check screen is open");
        }
        return;
    }
    tr_sleep_wake(); // a talk started over Wi-Fi while the robot slept
    if (!audio_ready()) {
        set_error("no audio: see the log of the boot");
        return;
    }
    if (!talk_task_h) {
        set_error("no talk task: no memory at boot");
        return;
    }
    // TLS for the Worker and DTLS need some internal RAM (their big buffers are in PSRAM).
    const size_t free_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (free_int < 40 * 1024) {
        set_error("not enough memory (%u KB internal)", (unsigned)(free_int / 1024));
        return;
    }
    t_tap = esp_timer_get_time();
    standby = false;
    close_asked = restart_asked = false;
    webrtc_cancel(0);
    taskENTER_CRITICAL(&state_lock);
    const bool ok = state == LIVE_OFF && !held; // nothing else started meanwhile
    if (ok) {
        state = LIVE_CONNECTING;
    }
    taskEXIT_CRITICAL(&state_lock);
    if (!ok) {
        return;
    }
    xTaskNotifyGive(talk_task_h);
}

void live_prewarm(void)
{
    // Not in a talk, and only with room to spare: it holds a few KB of internal RAM until the tap.
    if (state != LIVE_OFF || !CONFIG_TALK_URL[0] || !CONFIG_TALK_TOKEN[0] ||
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < 50 * 1024) {
        return;
    }
    char url[160];
    live_url(url, sizeof(url));
    webrtc_prewarm(url, CONFIG_TALK_TOKEN);
}

void live_stop(void)
{
    if (state == LIVE_CONNECTING || state == LIVE_TALKING) {
        close_asked = true;
        webrtc_cancel(1); // a connect going on gives up at once
    }
}

// Once Cancel or End is asked the talk is over for the screen: LIVE_CLOSING (shown as Home) while
// it winds down.
live_state_t live_state(void)
{
    return close_asked && state != LIVE_OFF ? LIVE_CLOSING : state;
}

bool live_hold(bool on)
{
    taskENTER_CRITICAL(&state_lock);
    const bool ok = !on || state == LIVE_OFF;
    if (ok) {
        held = on;
    }
    taskEXIT_CRITICAL(&state_lock);
    return ok;
}

void live_camera(bool on)
{
    cam_on = on;
}

bool live_camera_on(void)
{
    return cam_on;
}

bool live_standby(void)
{
    return standby && state == LIVE_TALKING;
}

int live_seconds(void)
{
    const int64_t t = t_live;
    return state == LIVE_TALKING && t ? (int)((esp_timer_get_time() - t) / 1000000) : 0;
}

int live_standby_left(void)
{
    if (!live_standby()) {
        return 0;
    }
    const int left = (int)((STANDBY_END_US - (esp_timer_get_time() - t_standby)) / 1000000);
    return left < 0 ? 0 : left;
}

int live_step(void)
{
    return state == LIVE_TALKING ? 4 : state == LIVE_CONNECTING ? webrtc_step() : 0;
}

bool live_last_turn(char *dst, int size, bool *bot)
{
    dst[0] = 0;
    if (!talk_log || size < 2) {
        return false;
    }
    xSemaphoreTake(log_lock, portMAX_DELAY);
    int start = log_len;
    while (start > 0 && talk_log[start - 1] != LOG_YOU && talk_log[start - 1] != LOG_BOT) {
        start--;
    }
    const bool found = start > 0;
    if (found) {
        *bot = talk_log[start - 1] == LOG_BOT;
        int n = log_len - start;
        int from = start;
        if (n > size - 1) { // the end of a long turn, from a character's first byte
            from = log_len - (size - 1);
            while (from < log_len && (talk_log[from] & 0xC0) == 0x80) {
                from++;
            }
            n = log_len - from;
        }
        memcpy(dst, talk_log + from, n);
        dst[n] = 0;
    }
    xSemaphoreGive(log_lock);
    return found;
}

// The name goes into the Worker's URL: lowercase letters only.
void live_set_voice(const char *name)
{
    if (!voice_name_ok(name, sizeof(voice))) {
        return;
    }
    snprintf(voice, sizeof(voice), "%s", name);
}

const char *live_error(void)
{
    return last_error[0] ? last_error : video_error();
}

bool live_talked(void)
{
    return talked;
}

int live_audio_tx(void)
{
    return audio_tx;
}

int live_audio_rx(void)
{
    return audio_rx_n;
}

static int ms_since(int64_t t)
{
    return t && t_tap ? (int)((t - t_tap) / 1000) : -1;
}

// One piece of a chunked reply. An empty chunk would end the reply (HTTP chunked encoding), so an
// empty string sends nothing.
static void send_text(httpd_req_t *req, const char *s)
{
    if (s && s[0]) {
        httpd_resp_sendstr_chunk(req, s);
    }
}

#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
// The CPU per task since the talk went live (debug build): a snapshot of the
// run-time counters at session.started, and the difference at GET /video.
// Both arrays in PSRAM: internal RAM is short in a talk.
#define CPU_TASKS 40
static TaskStatus_t *cpu_then;
static UBaseType_t cpu_then_n;
static configRUN_TIME_COUNTER_TYPE cpu_then_total;

static void cpu_mark(void)
{
    if (!cpu_then) {
        cpu_then = heap_caps_calloc(CPU_TASKS, sizeof(TaskStatus_t), MALLOC_CAP_SPIRAM);
    }
    if (cpu_then) {
        cpu_then_n = uxTaskGetSystemState(cpu_then, CPU_TASKS, &cpu_then_total);
    }
}

static void cpu_text(httpd_req_t *req)
{
    TaskStatus_t *now = heap_caps_calloc(CPU_TASKS, sizeof(TaskStatus_t), MALLOC_CAP_SPIRAM);
    if (!now || !cpu_then || !cpu_then_n) {
        free(now);
        send_text(req, "CPU per task: no talk yet\n");
        return;
    }
    configRUN_TIME_COUNTER_TYPE total;
    const UBaseType_t n = uxTaskGetSystemState(now, CPU_TASKS, &total);
    const uint64_t span = total - cpu_then_total; // the time of one core
    char line[80];
    snprintf(line, sizeof(line), "CPU per task (%% of one core) in the last %llu s:\n",
             (unsigned long long)(span / 1000000));
    send_text(req, line);
    for (UBaseType_t i = 0; i < n && span; i++) {
        uint64_t before = 0;
        for (UBaseType_t k = 0; k < cpu_then_n; k++) {
            if (cpu_then[k].xHandle == now[i].xHandle) {
                before = cpu_then[k].ulRunTimeCounter;
                break;
            }
        }
        const uint64_t used = now[i].ulRunTimeCounter - before;
        snprintf(line, sizeof(line), "  %-12s %5.1f %% (core %d)\n", now[i].pcTaskName,
                 100.0 * (double)used / (double)span,
                 now[i].xCoreID == tskNO_AFFINITY ? -1 : (int)now[i].xCoreID);
        send_text(req, line);
    }
    free(now);
}
#endif

esp_err_t live_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) { // the talk and the room's light: not for anyone
        return ESP_OK;
    }
    static const char *names[] = {"off", "connecting", "live", "closing"};
    static EXT_RAM_BSS_ATTR char text[1700];
    snprintf(text, sizeof(text),
             "talk: %s%s%s%s, voice %s, camera %s\n"
             "steps (ms after the tap): connected %d, live %d; connect %d (%s)\n"
             "audio packets per second: sent %d, received %d\n"
             "data channel: %s, %d messages, %d handed to gpt-6-luna\n"
             "event types: %s\n",
             names[state], live_standby() ? " (standby)" : "",
             last_error[0] ? ", last error: " : "", last_error, voice, cam_on ? "on" : "off",
             ms_since(t_connected), ms_since(t_live), connect_rc, connect_why, audio_tx, audio_rx_n,
             webrtc_channel_open() ? "open" : "closed", dc_msgs, delegations, event_types);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    send_text(req, text);
    if (connected) {
        send_text(req, "webrtc: ");
        webrtc_stats(text, sizeof(text));
        send_text(req, text);
        send_text(req, "\n");
    }
#if CONFIG_EVO06_DEBUG
    send_text(req, "voice waits over 60 ms and gaps:\n");
    for (int i = 0; webrtc_holds(i, text, sizeof(text)) == 0; i++) {
        send_text(req, text);
    }
#endif
    audio_stats(text, sizeof(text));
    send_text(req, text);
    video_stats(text, sizeof(text));
    send_text(req, text);
    {
        char sl[80];
        tr_sleep_status(sl, sizeof(sl));
        send_text(req, sl);
    }
    int light, near;
    if (tr_light_read(&light, &near) == ESP_OK) {
        char l[64];
        snprintf(l, sizeof(l), "light: %d (raw), proximity %d\n", light, near);
        send_text(req, l);
    }
    { // the talk so far, its last 600 bytes, as "you:" and "bot:" lines
        static EXT_RAM_BSS_ATTR char t[601];
        unsigned v;
        live_talk_copy(t, sizeof(t), &v);
        send_text(req, "talk:");
        for (char *p = t; *p; p++) {
            if (*p == '\x01' || *p == '\x02') {
                send_text(req, *p == '\x01' ? "\n  you: " : "\n  bot: ");
            } else {
                httpd_resp_send_chunk(req, p, 1);
            }
        }
        send_text(req, "\n");
    }
#if CONFIG_EVO06_DEBUG
    {
        char tls_line[160];
        snprintf(tls_line, sizeof(tls_line),
                 "tls test: %d ok, %d failed, %d to go, last %d ms (HTTP %d, %d B, %s), %d "
                 "prewarmed\n",
                 tls_ok, tls_fail, tls_left, tls_ms, tls_st, tls_len, tls_whole ? "whole" : "cut",
                 tls_warm);
        send_text(req, tls_line);
    }
    send_text(req, "last input transcript event: ");
    send_text(req, last_heard_event);
    send_text(req, "\n");
    send_text(req, "last event: ");
    send_text(req, last_event);
    send_text(req, "\n");
#endif
    snprintf(text, sizeof(text),
             "internal RAM: free %u KB, lowest %u KB, biggest block %u KB; PSRAM free %u KB\n",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024,
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024,
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
    send_text(req, text);
    snprintf(text, sizeof(text), "stack left (bytes): talk %u, network %d\n",
             talk_task_h ? (unsigned)uxTaskGetStackHighWaterMark(talk_task_h) : 0u,
             webrtc_stack_free());
    send_text(req, text);
    crash_text(text, sizeof(text));
    if (text[0]) {
        send_text(req, text);
        send_text(req, "\n");
    }
    send_text(req, "internal RAM free after each boot step (KB): ");
    send_text(req, boot_marks);
    send_text(req, "\n");
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    cpu_text(req);
#endif
    return httpd_resp_sendstr_chunk(req, NULL);
}

esp_err_t live_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char query[128], value[24];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        if (httpd_query_key_value(query, "voice", value, sizeof(value)) == ESP_OK) {
            live_set_voice(value);
        }
        if (httpd_query_key_value(query, "fps", value, sizeof(value)) == ESP_OK) {
            video_set_fps(atoi(value));
        }
        if (httpd_query_key_value(query, "qp", value, sizeof(value)) == ESP_OK) {
            video_set_qp(atoi(value));
        }
        if (httpd_query_key_value(query, "aec", value, sizeof(value)) == ESP_OK) {
            audio_aec(atoi(value));
        }
        if (httpd_query_key_value(query, "volume", value, sizeof(value)) == ESP_OK) {
            audio_volume(atoi(value));
        }
        if (httpd_query_key_value(query, "cam", value, sizeof(value)) == ESP_OK) {
            live_camera(value[0] != '0');
        }
#if CONFIG_EVO06_DEBUG
        // Tests with no talk, with the audio running: the camera alone
        // (test=cam), the camera and the encoder (test=encode), or off.
        if (httpd_query_key_value(query, "test", value, sizeof(value)) == ESP_OK &&
            state == LIVE_OFF) {
            if (strcmp(value, "cam") == 0) {
                video_on(NULL);
            } else if (strcmp(value, "encode") == 0) {
                video_on(video_discard);
            } else {
                video_off();
            }
        }
        // ask=1: in a talk, asks the model by text what the camera shows, to
        // check the video without speaking to the robot.
        if (httpd_query_key_value(query, "crypto", value, sizeof(value)) == ESP_OK) {
            char text[96];
            if (atoi(value) == 2) { // from a task with its stack in PSRAM, as the talk's
                crypto_text[0] = 0;
                if (xTaskCreatePinnedToCoreWithCaps(crypto_task, "crypto", 8192, NULL, 4, NULL, 0,
                                                    MALLOC_CAP_SPIRAM) == pdPASS) {
                    for (int i = 0; i < 40 && !crypto_text[0]; i++) {
                        vTaskDelay(pdMS_TO_TICKS(100));
                    }
                }
                snprintf(text, sizeof(text), "%s", crypto_text);
            } else {
                crypto_check(text, sizeof(text));
            }
            httpd_resp_set_type(req, "text/plain");
            strcat(text, "\n");
            return httpd_resp_sendstr(req, text);
        }
        if (httpd_query_key_value(query, "warm", value, sizeof(value)) == ESP_OK) {
            webrtc_warm_dead = atoi(value) == 2; // a connection Cloudflare has closed
            live_prewarm();                      // as when the screen wakes on Home
        }
        if (httpd_query_key_value(query, "tls", value, sizeof(value)) == ESP_OK && tls_left <= 0) {
            tls_ok = tls_fail = 0;
            tls_left = atoi(value) > 0 ? atoi(value) : 1;
            tls_warm = 0;
            if (xTaskCreatePinnedToCoreWithCaps(tls_task, "tls", 16384, NULL, 4, NULL, 0,
                                                MALLOC_CAP_SPIRAM) != pdPASS) {
                tls_left = 0;
            }
        }
        if (httpd_query_key_value(query, "droprx", value, sizeof(value)) == ESP_OK) {
            webrtc_drop_audio = atoi(value);
        }
        // ask=2: asks for a story of a minute, to check that a long answer plays with no gaps.
        // ask=3: asks for something from the owner's notes, to check the Second Brain.
        if (httpd_query_key_value(query, "ask", value, sizeof(value)) == ESP_OK &&
            state == LIVE_TALKING) {
            static const char *const asks[] = {
                "Describe en una frase lo que ves ahora mismo por la camara.",
                "Cuenta un cuento que dure un minuto entero, de un tiron, sin hacer preguntas.",
                "Mira en mis notas cuantas tareas tengo pendientes y dime el titulo de una.",
            };
            const int k = atoi(value);
            char ev[320];
            snprintf(ev, sizeof(ev),
                     "{\"type\":\"response.item.create\",\"item\":{\"type\":\"message\","
                     "\"role\":\"user\",\"content\":[{\"type\":\"input_text\",\"text\":\"%s\"}]}}",
                     asks[k >= 2 && k <= 3 ? k - 1 : 0]);
            send_event(ev);
            send_event("{\"type\":\"response.create\"}");
        }
#endif
        // sleep=1: sleep now (not in a talk); wake=1: wake now.
        if (httpd_query_key_value(query, "sleep", value, sizeof(value)) == ESP_OK) {
            httpd_resp_set_type(req, "text/plain");
            if (state != LIVE_OFF) {
                return httpd_resp_sendstr(req, "not in a talk\n");
            }
            tr_sleep_now(TR_SLEEP_ALL);
            return httpd_resp_sendstr(req, "going to sleep\n");
        }
        if (httpd_query_key_value(query, "wake", value, sizeof(value)) == ESP_OK) {
            httpd_resp_set_type(req, "text/plain");
            return httpd_resp_sendstr(req, tr_sleep_wake() == ESP_OK ? "awake\n" : "no answer\n");
        }
#if CONFIG_EVO06_DEBUG
        // page=-1: the talk screen; page=0..4: an info page (without reg=).
        if (httpd_query_key_value(query, "noclaim", value, sizeof(value)) == ESP_OK) {
            crypto_skip_claim_once();
            httpd_resp_sendstr(req, "restarting without the crypto DMA claim\n");
            vTaskDelay(pdMS_TO_TICKS(500));
            esp_restart();
        }
        if (httpd_query_key_value(query, "gdma", value, sizeof(value)) == ESP_OK) {
            static EXT_RAM_BSS_ATTR char dump[4096];
            if (atoi(value) == 2) {
                crypto_gdma_raw(dump, sizeof(dump));
            } else {
                crypto_gdma_dump(dump, sizeof(dump));
            }
            httpd_resp_set_type(req, "text/plain");
            return httpd_resp_sendstr(req, dump);
        }
        if (httpd_query_key_value(query, "txrst", value, sizeof(value)) == ESP_OK) {
            char t[24];
            snprintf(t, sizeof(t), "reset ch%d\n", crypto_tx_reset());
            httpd_resp_set_type(req, "text/plain");
            return httpd_resp_sendstr(req, t);
        }
        if (httpd_query_key_value(query, "release", value, sizeof(value)) == ESP_OK) {
            crypto_dma_release();
            httpd_resp_set_type(req, "text/plain");
            return httpd_resp_sendstr(req, "ok");
        }
        if (httpd_query_key_value(query, "audio", value, sizeof(value)) == ESP_OK &&
            state == LIVE_OFF) {
            if (atoi(value)) {
                audio_talk_start(no_audio_out); // as Check: the audio on, sent nowhere
            } else {
                audio_talk_stop();
            }
            httpd_resp_set_type(req, "text/plain");
            return httpd_resp_sendstr(req, "ok");
        }
        if (httpd_query_key_value(query, "check", value, sizeof(value)) == ESP_OK) {
            ui_check(atoi(value));
            httpd_resp_set_type(req, "text/plain");
            return httpd_resp_sendstr(req, "ok");
        }
        if (httpd_query_key_value(query, "reg", value, sizeof(value)) != ESP_OK &&
            httpd_query_key_value(query, "page", value, sizeof(value)) == ESP_OK) {
            ui_show(atoi(value));
            httpd_resp_set_type(req, "text/plain");
            return httpd_resp_sendstr(req, "ok");
        }
        // reg=d3[&val=80][&page=1]: a camera register, in hex.
        if (httpd_query_key_value(query, "reg", value, sizeof(value)) == ESP_OK) {
            const int reg = (int)strtol(value, NULL, 16);
            int val = -1, page = 0;
            if (httpd_query_key_value(query, "val", value, sizeof(value)) == ESP_OK) {
                val = (int)strtol(value, NULL, 16);
            }
            if (httpd_query_key_value(query, "page", value, sizeof(value)) == ESP_OK) {
                page = atoi(value);
            }
            video_reg(page, reg, val);
            httpd_resp_set_type(req, "text/plain");
            return httpd_resp_sendstr(req, video_reg_text());
        }
#endif
        if (httpd_query_key_value(query, "start", value, sizeof(value)) == ESP_OK) {
            live_start();
        }
        if (httpd_query_key_value(query, "stop", value, sizeof(value)) == ESP_OK) {
            live_stop();
        }
    }
    return live_get(req);
}
