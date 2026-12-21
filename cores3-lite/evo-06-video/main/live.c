// live: see live.h.
//
// The pieces, and where they run:
// - esp_peer (Espressif's WebRTC connection: ICE, DTLS-SRTP, RTP and SCTP
//   for the data channel). Without esp-webrtc-solution's media_lib it starts
//   no tasks of its own: everything runs in esp_peer_main_loop(), which the
//   "peer" task calls every few ms (core 0, with Wi-Fi). The received voice
//   arrives in that task too (on_audio_data), and is decoded there.
// - "talk" task: the session's steps (offer, the Worker, answer, the data
//   channel, the end), and the session's events from the data channel.
// - "opus" task (core 1): the cleaned microphone sound (audio.c), 20 ms at
//   a time, to Opus and to the connection.
// - the video task (video.c, core 1) gives each H.264 frame to video_out().
//
// No STUN or TURN server: OpenAI's side has a public address, so our host
// candidate is enough and the NAT's address shows up in the checks, as in
// esp-webrtc-solution's openai_demo.
#include "live.h"
#include "json_text.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include "audio.h"
#include "crash.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_opus_dec.h"
#include "esp_opus_enc.h"
#include "esp_peer.h"
#include "esp_peer_default.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/ringbuf.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "tr_ota.h"
#include "tr_board.h"
#include "ui.h"
#include "video.h"

static const char *TAG = "live";

#define OPUS_MS 20
#if CONFIG_EVO06_OPUS_8K
#define OPUS_RATE 8000 // resampled from and to AUDIO_RATE (see down2, up2)
#define OPUS_KBPS 16
#define OPUS_KHZ  "8 kHz"
#else
#define OPUS_RATE AUDIO_RATE
#define OPUS_KBPS 24
#define OPUS_KHZ  "16 kHz"
#endif
#define OPUS_SAMPLES (OPUS_RATE * OPUS_MS / 1000)  // one frame for the encoder
#define MIC_SAMPLES  (AUDIO_RATE * OPUS_MS / 1000) // the same 20 ms of microphone
#define MAX_TALK_US  (5 * 60 * 1000000LL)          // a talk ends after 5 minutes
#define CONNECT_US   (20 * 1000000LL)              // tap to session.started, at most
// On standby for this long (the Worker sets OpenAI's idle timeout): the talk
// was forgotten, so end it.
#define STANDBY_END_US (2 * 60 * 1000000LL)
#define MAX_SDP        (16 * 1024)
#define MAX_EVENT      (64 * 1024)               // the biggest data channel message we read
#define PCM_MAX        (AUDIO_RATE * 120 / 1000) // one Opus packet, 120 ms at most
#define DC_LABEL       "oai-events"

static volatile live_state_t state = LIVE_OFF;
static volatile bool close_asked, cam_on;
// The session is on standby (session.paused) since t_standby.
static volatile bool standby;
static volatile int64_t t_standby;
static char voice[24] = "senda"; // gpt-live-1.2's Spanish (Spain) voice
static char last_error[120];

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

static esp_peer_handle_t peer;
static volatile bool peer_running, connected, dc_wanted, dc_open, session_closed;
static volatile uint16_t dc_stream;
static SemaphoreHandle_t peer_done;
// esp_peer is not safe to call from two tasks at once: its SRTP context is
// shared. Audio (opus task), video (video task), events (talk task) and the
// main loop (peer task) take this lock first. Without it the board crashed
// in srtp_protect_rtcp() as soon as the video started.
static SemaphoreHandle_t peer_lock;
// Opus frames made, and the sends that failed (with the last error code).
static volatile int frames_in, tx_errors, tx_last_error;
static uint32_t audio_pts; // ms of microphone sound sent in this talk
// A call on a talk that has ended (peer is NULL) does nothing and fails.
#define PEER_CALL(call)                                                                            \
    ({                                                                                             \
        xSemaphoreTake(peer_lock, portMAX_DELAY);                                                  \
        const int peer_ret_ = peer ? (call) : ESP_PEER_ERR_WRONG_STATE;                            \
        xSemaphoreGive(peer_lock);                                                                 \
        peer_ret_;                                                                                 \
    })
static TaskHandle_t talk_task_h, peer_task_h, opus_task_h;
static char *offer, *answer, *event_buf;
static volatile int offer_len;

static void *opus_enc, *opus_dec;
static int16_t *pcm;
// Their Opus packets, from the peer task to the decode task: decoding takes
// 8-15 ms a packet, and inside the peer lock it held up our own sends (34 of
// 50 packets a second went out).
static RingbufHandle_t rx_ring;
// Our Opus packets, from the Opus task to the peer task, which sends them
// with the peer lock it holds anyway: the Opus task waited for that lock,
// and its core sat idle (19 %) while only 38 of 50 packets a second went
// out. Each item: the packet's time (uint32_t, ms), then the packet.
static RingbufHandle_t tx_ring;
static TaskHandle_t dec_task_h;
static volatile int rx_dropped;

// Numbers for the screen and GET /video.
static volatile int audio_tx, audio_rx, tx_count, rx_count, enc_us, dec_us, dc_msgs, delegations;
static volatile int64_t t_tap, t_offer, t_answer, t_connected, t_live;
static volatile int peer_state = -1;
static volatile unsigned peer_stack_left;
static volatile int64_t window;

static char boot_marks[400];

void live_mark(const char *step)
{
    const size_t n = strlen(boot_marks);
    snprintf(boot_marks + n, sizeof(boot_marks) - n, "%s %u, ", step,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
}

static void set_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_error, sizeof(last_error), fmt, ap);
    va_end(ap);
    ESP_LOGW(TAG, "%s", last_error);
}

// ---------------------------------------------------------------------------
// The session's events, on the data channel

// The types of the events received, in order, a repeat written once: to
// see what the API sends (GET /video).
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
static void cpu_mark(void);
#endif
static char event_types[600];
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
    if (!peer || !dc_open) {
        return false;
    }
    esp_peer_data_frame_t f = {
        .type = ESP_PEER_DATA_CHANNEL_STRING,
        .stream_id = dc_stream,
        .data = (uint8_t *)json,
        .size = strlen(json),
    };
    return PEER_CALL(esp_peer_send_data(peer, &f)) == ESP_PEER_ERR_NONE;
}

// ---------------------------------------------------------------------------
// esp_peer's callbacks (in the peer task)

// The states esp_peer went through in the last talk, for GET /video.
static char state_log[160];

static int on_state(esp_peer_state_t s, void *ctx)
{
    peer_state = s;
    const size_t n = strlen(state_log);
    snprintf(state_log + n, sizeof(state_log) - n, "%d@%lld ", s,
             (esp_timer_get_time() - t_tap) / 1000);
    switch (s) {
        case ESP_PEER_STATE_CONNECTED:
            connected = true;
            t_connected = esp_timer_get_time();
            ESP_LOGI(TAG, "connected %lld ms after the tap", (t_connected - t_tap) / 1000);
            break;
        case ESP_PEER_STATE_DATA_CHANNEL_CONNECTED:
            // SCTP is up: open our channel (as openai_demo does, by hand).
            dc_wanted = true;
            break;
        case ESP_PEER_STATE_DISCONNECTED:
        case ESP_PEER_STATE_CONNECT_FAILED:
            if (state != LIVE_CLOSING && state != LIVE_OFF) {
                set_error(s == ESP_PEER_STATE_CONNECT_FAILED ? "connection failed"
                                                             : "connection lost");
                close_asked = true;
            }
            connected = false;
            break;
        case ESP_PEER_STATE_VIDEO_PLI_RECEIVED:
            video_key_frame();
            break;
        default:
            break;
    }
    return 0;
}

static int on_msg(esp_peer_msg_t *m, void *ctx)
{
    if (m->type == ESP_PEER_MSG_TYPE_SDP && m->size > 0 && m->size < MAX_SDP) {
        memcpy(offer, m->data, m->size);
        offer[m->size] = 0;
        offer_len = m->size;
        xTaskNotifyGive(talk_task_h);
    }
    return 0;
}

static int on_audio_info(esp_peer_audio_stream_info_t *info, void *ctx)
{
    ESP_LOGI(TAG, "their audio: codec %d, %lu Hz, %d channels", info->codec,
             (unsigned long)info->sample_rate, info->channel);
    return 0;
}

// In the peer task, with the peer lock held: only a copy.
static int on_audio_data(esp_peer_audio_frame_t *f, void *ctx)
{
    if (f->size <= 0 || xRingbufferSend(rx_ring, f->data, f->size, 0) != pdTRUE) {
        rx_dropped++;
    }
    rx_count++;
    return 0;
}

static void ring_drain(RingbufHandle_t ring)
{
    size_t n;
    void *item;
    while ((item = xRingbufferReceive(ring, &n, 0))) {
        vRingbufferReturnItem(ring, item);
    }
}

#if CONFIG_EVO06_OPUS_8K
// 8 to 16 kHz in place, by linear interpolation: n samples become 2n. pcm
// holds PCM_MAX samples at 16 kHz, so twice any 8 kHz packet fits.
static int up2(int16_t *x, int n)
{
    static int16_t prev;
    const int16_t last = n > 0 ? x[n - 1] : prev;
    for (int i = n - 1; i >= 0; i--) {
        const int16_t before = i > 0 ? x[i - 1] : prev;
        x[2 * i + 1] = x[i];
        x[2 * i] = (int16_t)(((int32_t)before + x[i]) / 2);
    }
    prev = last;
    return 2 * n;
}

// 16 to 8 kHz in place: a half-band low-pass (-1 0 9 16 9 0 -1)/32, then
// every second sample. n must be even.
static void down2(int16_t *x, int n)
{
    static int16_t hist[6];
    int16_t e[6 + MIC_SAMPLES];
    memcpy(e, hist, sizeof(hist));
    memcpy(e + 6, x, n * 2);
    for (int j = 0; j < n / 2; j++) {
        const int16_t *c = e + 2 * j;
        int32_t y = (-c[0] + 9 * c[2] + 16 * c[3] + 9 * c[4] - c[6]) / 32;
        x[j] = (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
    }
    memcpy(hist, e + n, sizeof(hist));
}
#endif

static void dec_task(void *arg)
{
    for (;;) {
        size_t n;
        uint8_t *item = xRingbufferReceive(rx_ring, &n, portMAX_DELAY);
        if (!item) {
            continue;
        }
        esp_audio_dec_in_raw_t raw = {.buffer = item, .len = n};
        esp_audio_dec_out_frame_t out = {.buffer = (uint8_t *)pcm, .len = PCM_MAX * 2};
        esp_audio_dec_info_t info;
        const int64_t t0 = esp_timer_get_time();
        const bool ok = esp_opus_dec_decode(opus_dec, &raw, &out, &info) == ESP_AUDIO_ERR_OK;
        vRingbufferReturnItem(rx_ring, item);
        if (ok) {
#if CONFIG_EVO06_OPUS_8K
            audio_play(pcm, up2(pcm, out.decoded_size / 2));
#else
            audio_play(pcm, out.decoded_size / 2);
#endif
        }
        dec_us = (int)(esp_timer_get_time() - t0);
    }
}

static int on_channel_open(esp_peer_data_channel_info_t *ch, void *ctx)
{
    ESP_LOGI(TAG, "data channel %s open (stream %d)", ch->label ? ch->label : "?", ch->stream_id);
    dc_stream = ch->stream_id;
    dc_open = true;
    return 0;
}

static int on_channel_close(esp_peer_data_channel_info_t *ch, void *ctx)
{
    dc_open = false;
    return 0;
}

static int on_data(esp_peer_data_frame_t *f, void *ctx)
{
    if (f->size <= 0 || f->size >= MAX_EVENT) {
        return 0; // empty, or too big for us (a delegated model's events)
    }
    memcpy(event_buf, f->data, f->size);
    event_buf[f->size] = 0;
    on_event(event_buf);
    return 0;
}

static int on_video_info(esp_peer_video_stream_info_t *info, void *ctx)
{
    return 0;
}

static int on_video_data(esp_peer_video_frame_t *f, void *ctx)
{
    return 0; // GPT-Live sends no video
}

// In the peer task: send the Opus packets waiting in tx_ring.
static void send_audio(void)
{
    size_t n;
    uint8_t *item;
    while ((item = xRingbufferReceive(tx_ring, &n, 0))) {
        uint32_t pts;
        memcpy(&pts, item, sizeof(pts));
        esp_peer_audio_frame_t f = {
            .pts = pts, .data = item + sizeof(pts), .size = (int)(n - sizeof(pts))};
        const int sent = connected ? PEER_CALL(esp_peer_send_audio(peer, &f)) : ESP_PEER_ERR_NONE;
        vRingbufferReturnItem(tx_ring, item);
        if (sent == ESP_PEER_ERR_NONE) {
            tx_count++;
        } else {
            tx_errors++;
            tx_last_error = sent;
        }
    }
}

// esp_peer's loop: every 10 ms. Every 5 ms cost more of core 0, which is
// full in a talk with the camera; the voice packets are 20 ms apart.
#define PEER_LOOP_MS 10

static void peer_task(void *arg)
{
    while (peer_running) {
        PEER_CALL(esp_peer_main_loop(peer));
        send_audio();
        vTaskDelay(pdMS_TO_TICKS(PEER_LOOP_MS));
    }
    xSemaphoreGive(peer_done);
    vTaskSuspend(NULL); // session_end() deletes it (its stack is in PSRAM)
}

// ---------------------------------------------------------------------------
// Sending: the microphones (opus task) and the camera (video task)

static int16_t *opus_in; // opus_task's buffers, made (and checked) by live_init()
static uint8_t *opus_out;

static void opus_task(void *arg)
{
    int16_t *in = opus_in;
    uint8_t *out = opus_out;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10));
        // A talk (from connecting to its end) or the camera test keeps the
        // board awake. Here and not in the screen task, which may be missing.
        if (state != LIVE_OFF || video_running()) {
            tr_sleep_activity();
        }
        if (!connected || !peer) {
            audio_clean_flush();
            continue;
        }
        while (audio_clean_available() >= MIC_SAMPLES) {
            audio_clean_read(in, MIC_SAMPLES);
#if CONFIG_EVO06_OPUS_8K
            down2(in, MIC_SAMPLES);
#endif
            esp_audio_enc_in_frame_t i = {.buffer = (uint8_t *)in, .len = OPUS_SAMPLES * 2};
            esp_audio_enc_out_frame_t o = {.buffer = out, .len = 512};
            const int64_t t0 = esp_timer_get_time();
            if (esp_opus_enc_process(opus_enc, &i, &o) != ESP_AUDIO_ERR_OK) {
                continue;
            }
            enc_us = (int)(esp_timer_get_time() - t0);
            // The time of the sound, not of the send: frames go out in bursts,
            // and with the send time several got almost the same RTP
            // timestamp, so OpenAI heard only bits ("¿me repites eso?").
            // The packet waits in tx_ring for the peer task (send_audio).
            uint8_t *slot;
            const size_t need = sizeof(uint32_t) + o.encoded_bytes;
            if (xRingbufferSendAcquire(tx_ring, (void **)&slot, need, 0) == pdTRUE) {
                const uint32_t pts = audio_pts;
                memcpy(slot, &pts, sizeof(pts));
                memcpy(slot + sizeof(pts), out, o.encoded_bytes);
                xRingbufferSendComplete(tx_ring, slot);
            } else {
                tx_errors++;
                tx_last_error = -1; // the queue is full: the peer task is stuck
            }
            audio_pts += OPUS_MS;
            frames_in++;
            if (esp_timer_get_time() - window >= 1000000) {
                break; // update the numbers below even if we fall behind
            }
        }
        const int64_t now = esp_timer_get_time();
        if (now - window >= 1000000) {
            audio_tx = tx_count;
            audio_rx = rx_count;
            tx_count = rx_count = 0;
            window = now;
        }
    }
}

static void video_out(const uint8_t *h264, int len, uint32_t pts_ms)
{
    if (!connected || !peer || !cam_on) {
        return;
    }
    esp_peer_video_frame_t f = {.pts = pts_ms, .data = (uint8_t *)h264, .size = len};
    PEER_CALL(esp_peer_send_video(peer, &f));
}

#if CONFIG_EVO06_DEBUG
// POST /video?test=encode: encode, send nothing.
static void video_discard(const uint8_t *h264, int len, uint32_t pts_ms)
{
}
#endif

// ---------------------------------------------------------------------------
// The session

// The Worker's address: TALK_URL is 04-talk's wss://.../live; ours is
// https://.../rtc on the same Worker.
static void live_url(char *url, size_t size)
{
    const char *u = CONFIG_TALK_URL;
    const char *host = strstr(u, "://");
    host = host ? host + 3 : u;
    const char *path = strrchr(host, '/');
    const int host_len = path ? (int)(path - host) : (int)strlen(host);
    snprintf(url, size, "https://%.*s/rtc?voice=%s", host_len, host, voice);
}

// POST the offer to the Worker; the answer comes back in `answer`.
static int exchange_sdp(void)
{
    char url[160];
    live_url(url, sizeof(url));
    const esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (!h) {
        set_error("no memory for the Worker request");
        return -1;
    }
    esp_http_client_set_header(h, "X-Robot-Token", CONFIG_TALK_TOKEN);
    esp_http_client_set_header(h, "Content-Type", "application/sdp");
    int len = -1;
    esp_err_t err = esp_http_client_open(h, offer_len);
    if (err == ESP_OK && esp_http_client_write(h, offer, offer_len) == offer_len) {
        esp_http_client_fetch_headers(h);
        const int status = esp_http_client_get_status_code(h);
        int got = 0, n;
        while (got < MAX_SDP - 1 &&
               (n = esp_http_client_read(h, answer + got, MAX_SDP - 1 - got)) > 0) {
            got += n;
        }
        answer[got] = 0;
        if (status == 200 && strncmp(answer, "v=0", 3) == 0) {
            len = got;
        } else {
            set_error("Worker %d: %.60s", status, answer);
        }
    } else {
        set_error("Worker unreachable: %s", esp_err_to_name(err));
    }
    esp_http_client_cleanup(h);
    return len;
}

static void session_end(void)
{
    state = LIVE_CLOSING;
    if (dc_open && !session_closed) {
        send_event("{\"type\":\"session.close\"}");
        for (int i = 0; i < 30 && !session_closed && connected; i++) { // 1.5 s at most
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    video_off();
    connected = false;
    if (peer_running) {
        peer_running = false;
        if (xSemaphoreTake(peer_done, pdMS_TO_TICKS(3000)) != pdTRUE) {
            // The peer task is stuck, maybe inside esp_peer with the peer
            // lock held: deleting it would leave the lock taken and every
            // later send waiting for ever. Start again instead.
            ESP_LOGE(TAG, "the peer task did not stop: restarting");
            vTaskDelay(pdMS_TO_TICKS(100));
            esp_restart();
        }
    }
    if (peer_task_h) {
        peer_stack_left = uxTaskGetStackHighWaterMark(peer_task_h);
        vTaskDeleteWithCaps(peer_task_h);
        peer_task_h = NULL;
    }
    // Under the lock: the Opus and video tasks may be sending right now.
    xSemaphoreTake(peer_lock, portMAX_DELAY);
    if (peer) {
        esp_peer_disconnect(peer);
        esp_peer_close(peer);
        peer = NULL;
    }
    xSemaphoreGive(peer_lock);
    dc_open = dc_wanted = false;
#if CONFIG_EVO06_DEBUG
    last_event[0] = last_heard_event[0] = 0;
#endif
    log_clear();
    ring_drain(rx_ring);
    ring_drain(tx_ring);
    audio_play_flush();
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    ESP_LOGI(TAG, "talk ended after %lld s; internal RAM lowest %u KB",
             (esp_timer_get_time() - t_tap) / 1000000,
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024);
    state = LIVE_OFF;
}

static bool session_open(void)
{
    // esp_peer's buffers, smaller than its defaults (100 to 400 KB each). They
    // go to PSRAM (malloc above CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL).
    esp_peer_default_cfg_t def = {
        .agent_recv_timeout = 500,
        .data_ch_cfg = {.send_cache_size = 16 * 1024, .recv_cache_size = 96 * 1024},
        .rtp_cfg =
            {
                .audio_recv_jitter = {.cache_size = 32 * 1024},
                .send_pool_size = 192 * 1024,
                .send_queue_num = 128,
            },
    };
    esp_peer_cfg_t cfg = {
        .role = ESP_PEER_ROLE_CONTROLLING,
        // 48000: the RTP clock of Opus in WebRTC, whatever rate we encode at.
        // esp_peer makes the RTP timestamps from it: with 16000 they ran at a
        // third of the speed, and OpenAI never heard the microphone.
        .audio_info = {.codec = ESP_PEER_AUDIO_CODEC_OPUS, .sample_rate = 48000, .channel = 1},
        .video_info = {.codec = ESP_PEER_VIDEO_CODEC_H264,
                       .width = VIDEO_W,
                       .height = VIDEO_H,
                       .fps = video_get_fps()},
        .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
        .video_dir = ESP_PEER_MEDIA_DIR_SEND_ONLY,
        .enable_data_channel = true,
        .manual_ch_create = true,
        .no_auto_reconnect = true,
        .on_state = on_state,
        .on_msg = on_msg,
        .on_audio_info = on_audio_info,
        .on_audio_data = on_audio_data,
        .on_video_info = on_video_info,
        .on_video_data = on_video_data,
        .on_channel_open = on_channel_open,
        .on_data = on_data,
        .on_channel_close = on_channel_close,
        .extra_cfg = &def,
        .extra_size = sizeof(def),
    };
    int ret = esp_peer_open(&cfg, esp_peer_get_default_impl(), &peer);
    if (ret != ESP_PEER_ERR_NONE) {
        set_error("esp_peer_open: %d", ret);
        peer = NULL;
        return false;
    }
    peer_running = true;
    // Core 0 with Wi-Fi. DTLS and the Opus decoder (on_audio_data) need a
    // big stack: 12 KB crashed in the handshake. Espressif's openai_demo
    // gives pc_task 25 KB and the Opus decoder 40 KB. In PSRAM: internal RAM
    // is what runs out, and this task never writes the flash.
    if (xTaskCreatePinnedToCoreWithCaps(peer_task, "peer", 40 * 1024, NULL, 5, &peer_task_h, 0,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        peer_task_h = NULL;
        peer_running = false;
        set_error("no memory for the peer task");
        return false;
    }
    offer_len = 0;
    ulTaskNotifyTake(pdTRUE, 0);
    if ((ret = PEER_CALL(esp_peer_new_connection(peer))) != ESP_PEER_ERR_NONE) {
        set_error("esp_peer_new_connection: %d", ret);
        return false;
    }
    // The offer comes once the candidates are gathered (on_msg).
    if (!ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000)) || offer_len == 0) {
        set_error("no offer from esp_peer");
        return false;
    }
    t_offer = esp_timer_get_time();
    const int n = exchange_sdp();
    if (n <= 0) {
        return false;
    }
    t_answer = esp_timer_get_time();
    ESP_LOGI(TAG, "offer %d bytes in %lld ms, answer %d bytes in %lld ms", offer_len,
             (t_offer - t_tap) / 1000, n, (t_answer - t_offer) / 1000);
    esp_peer_msg_t m = {.type = ESP_PEER_MSG_TYPE_SDP, .data = (uint8_t *)answer, .size = n};
    if ((ret = PEER_CALL(esp_peer_send_msg(peer, &m))) != ESP_PEER_ERR_NONE) {
        set_error("their answer was refused: %d", ret);
        return false;
    }
    return true;
}

static void talk_task(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (state != LIVE_CONNECTING) {
            continue;
        }
        last_error[0] = state_log[0] = event_types[0] = last_type[0] = 0;
#if CONFIG_EVO06_DEBUG
        last_event[0] = last_heard_event[0] = 0;
#endif
        log_clear();
        frames_in = tx_errors = tx_last_error = 0;
        audio_pts = 0;
        close_asked = session_closed = connected = dc_open = dc_wanted = false;
        t_offer = t_answer = t_connected = t_live = 0;
        delegations = dc_msgs = 0;
        ring_drain(rx_ring);
        ring_drain(tx_ring);
        rx_dropped = 0;
        esp_opus_dec_reset(opus_dec);
        esp_wifi_set_ps(WIFI_PS_NONE); // no modem sleep in a talk: less delay
        if (!CONFIG_TALK_URL[0] || !CONFIG_TALK_TOKEN[0]) {
            set_error("no Worker set (TALK_URL, TALK_TOKEN)");
            session_end();
            continue;
        }
        if (!session_open()) {
            session_end();
            continue;
        }
        bool video_sending = false;
        while (!close_asked && esp_timer_get_time() - t_tap < MAX_TALK_US) {
            if (dc_wanted && !dc_open) {
                dc_wanted = false;
                esp_peer_data_channel_cfg_t ch = {
                    .type = ESP_PEER_DATA_CHANNEL_RELIABLE, .ordered = true, .label = DC_LABEL};
                PEER_CALL(esp_peer_create_data_channel(peer, &ch));
            }
            // The video runs only while it is wanted: CAM on, the session
            // started (with the video running from the DTLS handshake on,
            // the data channel never opened) and not on standby. OpenAI
            // bills video by the minute, not by the frame, so off means off:
            // the camera and the encoder stop. On again starts with a key frame.
            const bool want_video = state == LIVE_TALKING && cam_on && !standby;
            if (want_video != video_sending) {
                if (want_video) {
                    video_on(video_out); // the encoder starts with an IDR frame
                } else {
                    video_off();
                }
                video_sending = want_video;
            }
            if (standby && esp_timer_get_time() - t_standby > STANDBY_END_US) {
                ESP_LOGI(TAG, "standby for 2 min: the talk ends");
                break;
            }
            if (state == LIVE_CONNECTING && esp_timer_get_time() - t_tap > CONNECT_US) {
                set_error(connected ? "no session.started" : "no connection in 20 s");
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        session_end();
    }
}

// ---------------------------------------------------------------------------

esp_err_t live_init(void)
{
    offer = heap_caps_calloc(1, MAX_SDP, MALLOC_CAP_SPIRAM);
    answer = heap_caps_calloc(1, MAX_SDP, MALLOC_CAP_SPIRAM);
    event_buf = heap_caps_malloc(MAX_EVENT, MALLOC_CAP_SPIRAM);
    pcm = heap_caps_malloc(PCM_MAX * 2, MALLOC_CAP_SPIRAM);
    peer_done = xSemaphoreCreateBinary();
    peer_lock = xSemaphoreCreateMutex();
    log_lock = xSemaphoreCreateMutex();
    talk_log = heap_caps_calloc(1, LOG_SIZE, MALLOC_CAP_SPIRAM);
    opus_in = heap_caps_malloc(MIC_SAMPLES * 2, MALLOC_CAP_SPIRAM);
    opus_out = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
    if (!offer || !answer || !event_buf || !pcm || !peer_done || !peer_lock || !log_lock ||
        !talk_log || !opus_in || !opus_out) {
        return ESP_ERR_NO_MEM;
    }
    // Opus at 16 kHz mono, 20 ms, for speech (VOIP), low complexity: the CPU
    // is for the echo canceller and the video.
    esp_opus_enc_config_t ec = ESP_OPUS_ENC_CONFIG_DEFAULT();
    ec.sample_rate = OPUS_RATE;
    ec.channel = 1;
    ec.bits_per_sample = 16;
    ec.bitrate = OPUS_KBPS * 1000;
    ec.frame_duration = ESP_OPUS_ENC_FRAME_DURATION_20_MS;
    ec.application_mode = ESP_OPUS_ENC_APPLICATION_VOIP;
    ec.complexity = 0; // 2 took 9 ms of each 20 ms frame, 37 ms with the camera on
    ec.enable_vbr = true;
    if (esp_opus_enc_open(&ec, sizeof(ec), &opus_enc) != ESP_AUDIO_ERR_OK) {
        return ESP_FAIL;
    }
    // Their voice decoded straight to our 16 kHz mono, whatever they send.
    esp_opus_dec_cfg_t dc = ESP_OPUS_DEC_CONFIG_DEFAULT();
    dc.sample_rate = OPUS_RATE;
    dc.channel = 1;
    if (esp_opus_dec_open(&dc, sizeof(dc), &opus_dec) != ESP_AUDIO_ERR_OK) {
        return ESP_FAIL;
    }
    live_mark("opus");
    // The DTLS certificate takes a few seconds the first time: make it now.
    esp_peer_pre_generate_cert();
    live_mark("cert");
    // Without either task a talk cannot work: live_start() then refuses (an
    // error here would stop the boot, and with it the updates over Wi-Fi).
    if (xTaskCreatePinnedToCoreWithCaps(talk_task, "talk", 6144, NULL, 4, &talk_task_h, 0,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        talk_task_h = NULL;
        ESP_LOGE(TAG, "no memory for the talk task");
    }
    // The Opus encoder uses about 19 KB of stack (openai_demo gives it 40 KB).
    // In PSRAM: in internal RAM it was not faster (measured).
    // Core 1, between the echo canceller (6) and the video (3): in a talk
    // with the camera, core 0 had 1 % idle (peer 46 %, Opus 33 %, Wi-Fi 20 %)
    // and core 1 had 38 %. If core 1 runs short, the video loses frames.
    // Their voice: a 16 KB ring of packets (about 2 s at 48 kbit/s) and its
    // decode task, on core 0 with the peer task, one priority above it: core
    // 0 is full in a talk with the camera, and the voice we play must not
    // wait (the ring holds the network meanwhile).
    rx_ring = xRingbufferCreateWithCaps(16 * 1024, RINGBUF_TYPE_NOSPLIT, MALLOC_CAP_SPIRAM);
    tx_ring = xRingbufferCreateWithCaps(8 * 1024, RINGBUF_TYPE_NOSPLIT, MALLOC_CAP_SPIRAM);
    if (!tx_ring) {
        return ESP_ERR_NO_MEM;
    }
    if (!rx_ring || xTaskCreatePinnedToCoreWithCaps(dec_task, "decode", 32 * 1024, NULL, 6,
                                                    &dec_task_h, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        dec_task_h = NULL;
        ESP_LOGE(TAG, "no memory for the decode task");
    }
    if (xTaskCreatePinnedToCoreWithCaps(opus_task, "opus", 40 * 1024, NULL, 4, &opus_task_h, 1,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        opus_task_h = NULL;
        ESP_LOGE(TAG, "no memory for the Opus task");
    }
    return ESP_OK;
}

void live_start(void)
{
    if (state != LIVE_OFF) {
        return;
    }
    tr_sleep_wake(); // a talk started over Wi-Fi while the robot slept
    if (!audio_ready()) {
        set_error("no audio: see the log of the boot");
        return;
    }
    if (!talk_task_h || !opus_task_h || !dec_task_h) {
        set_error("no %s task: no memory at boot", !talk_task_h   ? "talk"
                                                   : !opus_task_h ? "Opus"
                                                                  : "decode");
        return;
    }
    // TLS for the Worker and DTLS need some internal RAM (their big buffers
    // are in PSRAM).
    const size_t free_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (free_int < 20 * 1024) {
        set_error("not enough memory (%u KB internal)", (unsigned)(free_int / 1024));
        return;
    }
    t_tap = esp_timer_get_time();
    standby = false;
    state = LIVE_CONNECTING;
    xTaskNotifyGive(talk_task_h);
}

void live_stop(void)
{
    if (state == LIVE_CONNECTING || state == LIVE_TALKING) {
        close_asked = true;
    }
}

live_state_t live_state(void)
{
    return state;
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

int live_audio_tx(void)
{
    return audio_tx;
}

int live_audio_rx(void)
{
    return audio_rx;
}

static int ms_since(int64_t t)
{
    return t && t_tap ? (int)((t - t_tap) / 1000) : -1;
}

#if CONFIG_EVO06_DEBUG
// The media lines of an SDP (m=, rtpmap, fmtp, direction), to check what
// both sides agreed on.
static void sdp_media(const char *name, const char *sdp, httpd_req_t *req)
{
    if (!sdp || !sdp[0]) {
        return;
    }
    char line[160];
    snprintf(line, sizeof(line), "%s SDP:\n", name);
    httpd_resp_sendstr_chunk(req, line);
    for (const char *p = sdp; *p;) {
        const char *end = strpbrk(p, "\r\n");
        const size_t n = end ? (size_t)(end - p) : strlen(p);
        if (!strncmp(p, "m=", 2) || !strncmp(p, "a=rtpmap", 8) || !strncmp(p, "a=fmtp", 6) ||
            !strncmp(p, "a=send", 6) || !strncmp(p, "a=recv", 6) || !strncmp(p, "a=inactive", 10)) {
            snprintf(line, sizeof(line), "  %.*s\n", (int)(n < 150 ? n : 150), p);
            httpd_resp_sendstr_chunk(req, line);
        }
        if (!end) {
            break;
        }
        p = end + strspn(end, "\r\n");
    }
}
#endif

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
        httpd_resp_sendstr_chunk(req, "CPU per task: no talk yet\n");
        return;
    }
    configRUN_TIME_COUNTER_TYPE total;
    const UBaseType_t n = uxTaskGetSystemState(now, CPU_TASKS, &total);
    const uint64_t span = total - cpu_then_total; // the time of one core
    char line[80];
    snprintf(line, sizeof(line), "CPU per task (%% of one core) in the last %llu s:\n",
             (unsigned long long)(span / 1000000));
    httpd_resp_sendstr_chunk(req, line);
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
        httpd_resp_sendstr_chunk(req, line);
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
    static char text[1700];
    snprintf(text, sizeof(text),
             "talk: %s%s%s%s, voice %s, camera %s\n"
             "steps (ms after the tap): offer %d, answer %d, connected %d, live %d; peer state %d\n"
             "audio packets per second: sent %d, received %d; Opus " OPUS_KHZ
             " encode %d us, decode %d us; "
             "in this talk: %d frames, %d sends failed (last error %d), %d received dropped\n"
             "data channel: %s, %d messages, %d handed to gpt-6-luna; peer states: %s\n"
             "event types: %s\n",
             names[state], live_standby() ? " (standby)" : "",
             last_error[0] ? ", last error: " : "", last_error, voice, cam_on ? "on" : "off",
             ms_since(t_offer), ms_since(t_answer), ms_since(t_connected), ms_since(t_live),
             peer_state, audio_tx, audio_rx, enc_us, dec_us, frames_in, tx_errors, tx_last_error,
             rx_dropped, dc_open ? "open" : "closed", dc_msgs, delegations, state_log, event_types);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_sendstr_chunk(req, text);
    audio_stats(text, sizeof(text));
    httpd_resp_sendstr_chunk(req, text);
    video_stats(text, sizeof(text));
    httpd_resp_sendstr_chunk(req, text);
    {
        char sl[80];
        tr_sleep_status(sl, sizeof(sl));
        httpd_resp_sendstr_chunk(req, sl);
    }
    int light, near;
    if (tr_light_read(&light, &near) == ESP_OK) {
        char l[64];
        snprintf(l, sizeof(l), "light: %d (raw), proximity %d\n", light, near);
        httpd_resp_sendstr_chunk(req, l);
    }
    { // the talk so far, its last 600 bytes, as "you:" and "bot:" lines
        static char t[601];
        unsigned v;
        live_talk_copy(t, sizeof(t), &v);
        httpd_resp_sendstr_chunk(req, "talk:");
        for (char *p = t; *p; p++) {
            if (*p == '\x01' || *p == '\x02') {
                httpd_resp_sendstr_chunk(req, *p == '\x01' ? "\n  you: " : "\n  bot: ");
            } else {
                httpd_resp_send_chunk(req, p, 1);
            }
        }
        httpd_resp_sendstr_chunk(req, "\n");
    }
#if CONFIG_EVO06_DEBUG
    httpd_resp_sendstr_chunk(req, "last input transcript event: ");
    httpd_resp_sendstr_chunk(req, last_heard_event);
    httpd_resp_sendstr_chunk(req, "\n");
    httpd_resp_sendstr_chunk(req, "last event: ");
    httpd_resp_sendstr_chunk(req, last_event);
    httpd_resp_sendstr_chunk(req, "\n");
    sdp_media("offer", offer, req);
    sdp_media("answer", answer, req);
#endif
    snprintf(text, sizeof(text),
             "internal RAM: free %u KB, lowest %u KB, biggest block %u KB; PSRAM free %u KB\n",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024,
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024,
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
    httpd_resp_sendstr_chunk(req, text);
    snprintf(text, sizeof(text), "stack left (bytes): peer %u (last talk), opus %u, talk %u\n",
             peer_task_h ? (unsigned)uxTaskGetStackHighWaterMark(peer_task_h) : peer_stack_left,
             opus_task_h ? (unsigned)uxTaskGetStackHighWaterMark(opus_task_h) : 0u,
             talk_task_h ? (unsigned)uxTaskGetStackHighWaterMark(talk_task_h) : 0u);
    httpd_resp_sendstr_chunk(req, text);
    crash_text(text, sizeof(text));
    if (text[0]) {
        httpd_resp_sendstr_chunk(req, text);
        httpd_resp_sendstr_chunk(req, "\n");
    }
    httpd_resp_sendstr_chunk(req, "internal RAM free after each boot step (KB): ");
    httpd_resp_sendstr_chunk(req, boot_marks);
    httpd_resp_sendstr_chunk(req, "\n");
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    cpu_text(req);
#endif
    return httpd_resp_sendstr_chunk(req, NULL);
}

#if CONFIG_EVO06_DEBUG
// GET /video/mic: the last 2 s of the cleaned microphone sound (what goes to
// Opus), as a 16 kHz mono WAV file.
esp_err_t live_mic_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    const int n = 2 * AUDIO_RATE;
    uint8_t *wav = heap_caps_malloc(44 + n * 2, MALLOC_CAP_SPIRAM);
    if (!wav) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    }
    const int got = audio_clean_last((int16_t *)(wav + 44), n);
    const uint32_t data = got * 2, rate = AUDIO_RATE, byte_rate = AUDIO_RATE * 2;
    memcpy(wav, "RIFF", 4);
    const uint32_t riff = 36 + data;
    memcpy(wav + 4, &riff, 4);
    memcpy(wav + 8, "WAVEfmt ", 8);
    const uint32_t fmt_len = 16;
    const uint16_t pcm = 1, mono = 1, align = 2, bits = 16;
    memcpy(wav + 16, &fmt_len, 4);
    memcpy(wav + 20, &pcm, 2);
    memcpy(wav + 22, &mono, 2);
    memcpy(wav + 24, &rate, 4);
    memcpy(wav + 28, &byte_rate, 4);
    memcpy(wav + 32, &align, 2);
    memcpy(wav + 34, &bits, 2);
    memcpy(wav + 36, "data", 4);
    memcpy(wav + 40, &data, 4);
    httpd_resp_set_type(req, "audio/wav");
    const esp_err_t err = httpd_resp_send(req, (const char *)wav, 44 + data);
    free(wav);
    return err;
}

#endif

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
        if (httpd_query_key_value(query, "kbps", value, sizeof(value)) == ESP_OK) {
            video_set_kbps(atoi(value));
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
        // vsink= in a talk with the camera on: where its frames go. cam: only
        // taken from the camera; encode: encoded, not sent; send: sent.
        if (httpd_query_key_value(query, "vsink", value, sizeof(value)) == ESP_OK &&
            state == LIVE_TALKING && cam_on) {
            video_on(strcmp(value, "cam") == 0      ? NULL
                     : strcmp(value, "encode") == 0 ? video_discard
                                                    : video_out);
        }
        // ask=1: in a talk, asks the model by text what the camera shows, to
        // check the video without speaking to the robot.
        if (httpd_query_key_value(query, "ask", value, sizeof(value)) == ESP_OK &&
            state == LIVE_TALKING) {
            send_event("{\"type\":\"response.item.create\",\"item\":{\"type\":\"message\","
                       "\"role\":\"user\",\"content\":[{\"type\":\"input_text\",\"text\":"
                       "\"Describe en una frase lo que ves ahora mismo por la camara.\"}]}}");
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
        if (httpd_query_key_value(query, "loopback", value, sizeof(value)) == ESP_OK) {
            audio_loopback(value[0] == '1');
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
