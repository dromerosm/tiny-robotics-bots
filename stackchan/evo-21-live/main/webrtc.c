#include "webrtc.h"
#include "srtp.h"
#include "sctp.h"
#include "sdp.h"
#include "stun.h"
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/idf_additions.h"
#include "lwip/sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/debug.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "esp_http_client.h"
#include "esp_crt_bundle.h"

#define MTU      1200 // RTP payload per packet: fits any path with room for SRTP and IPv6
#define PT_PCMU  0
#define PT_OPUS  111 // their voice only: we send PCMU, they may send Opus
#define PT_H264  102
#define COOKIE   0x2112A442u
#define MAX_CAND SDP_MAX_CAND

// DTLS identity, made once.
static EXT_RAM_BSS_ATTR mbedtls_x509_crt crt; // PSRAM: read only in the handshake
static EXT_RAM_BSS_ATTR mbedtls_pk_context pk;
static EXT_RAM_BSS_ATTR char fp_hex[32 * 3];

// Session.
static int sock = -1;
static struct sockaddr_in peer;
static EXT_RAM_BSS_ATTR sdp_answer_t
    ans; // the peer's answer: ICE credentials, fingerprint, candidates
static EXT_RAM_BSS_ATTR char lufrag[9], lpwd[25];
static psa_key_id_t k_lpwd, k_rpwd; // HMAC-SHA1 keys for STUN message integrity
static uint8_t tiebreak[8];
static EXT_RAM_BSS_ATTR mbedtls_ssl_context ssl;
static EXT_RAM_BSS_ATTR mbedtls_ssl_config conf;
static srtp_t tx, rx;
static TaskHandle_t rx_task;
static volatile int rx_run, want_key;
static volatile int cancel;      // webrtc_cancel(): give up the connect going on
static volatile int connecting;  // in webrtc_connect(): only there does cancel count
static volatile int64_t last_ok; // last STUN success from the peer (consent)
// Why the transport ended before consent expired: the peer closed DTLS or the data channel, or
// the channel could not start. NULL while it is up. Set by the rx task only.
static const char *volatile ended;
static volatile int send_lost; // datagrams a full Wi-Fi queue refused, taken as lost on the way
static uint32_t rtcp_idx;      // highest SRTCP index seen from the peer
static int rtcp_have;
static volatile int rx_stack = -1; // the rx task's unused stack, as it last saw it; -1 never ran
static EXT_RAM_BSS_ATTR struct stream { // one per media; buf: the packet being sent (PSRAM, not a
                                        // stack)
    uint32_t ssrc, ts0, roc;
    uint16_t seq;
    uint8_t pt;
    int pkts;
    int64_t bytes;
    uint8_t buf[12 + MTU + 16];
} vs, as;
static int rtcp_in, pli_in;
// Incoming: audio RTP (the peer's SSRC is taken from its first packet) and the data channel.
static srtp_rx_t a_rx;
static uint32_t a_ssrc;
static int a_have, a_pkts, a_lost, a_bad;
// Late audio: a packet older than the newest one. It was counted in a_lost when the gap opened, and
// is dropped. a_late40: late by at most 40 ms after the gap opened (a reorder buffer of that depth
// would have saved it); a_late_max: the latest one, in ms. Measured to decide whether such a buffer
// is worth its memory.
static EXT_RAM_BSS_ATTR int a_late, a_late40, a_late_max, a_dup;
// Each missing sequence number and when its gap opened (the last GAP_MAX of them), so a late packet
// is timed against its own gap, even when another gap opens before it comes. In PSRAM: touched
// only on a gap or a late packet.
#define GAP_MAX 64
static EXT_RAM_BSS_ATTR struct {
    uint16_t seq;
    uint8_t missing;
    uint32_t ms; // esp_timer ms when the gap opened
} gap[GAP_MAX];
static uint16_t a_seq;
#if CONFIG_EVO06_DEBUG
int webrtc_drop_audio;
static unsigned drop_k;
// Time between incoming audio packets (ms): the longest, and how many waits were over 60, 100 and
// 150 ms (Wi-Fi delivers in bursts).
static int64_t ia_last;
static int ia_max, ia60, ia100, ia150;
// Where the voice is held or lost, against the video going out: each wait over 60 ms and each gap
// (the last HOLD_MAX), with the video frame sent last before the wait began.
#define HOLD_MAX 64
#define SENT_MAX 8
static EXT_RAM_BSS_ATTR struct {
    int64_t at;
    uint16_t pkts, ms;
    uint8_t key;
} v_sent[SENT_MAX];
static unsigned v_sent_n;
static EXT_RAM_BSS_ATTR struct {
    uint32_t at_ms;                   // into the call
    uint16_t wait_ms, lost, after_ms; // after_ms: from that frame's first packet to the wait
    uint16_t pkts, send_ms, during;   // that frame; during: frames sent while waiting
    uint16_t data, busy_ms; // since the audio packet before: data channel datagrams, and the
                            // time the rx task worked
    uint8_t key, key_during;
    uint16_t ts_ms; // how far the sender's own clock moved from the packet before to this one
} hold[HOLD_MAX];
static unsigned hold_n;
static uint32_t ia_ts; // the RTP timestamp of the audio packet before
static int64_t call_t0;
// The data channel's datagrams (DTLS): how many, the time they took in all, and the slowest.
static int dt_n, dt_ms_max, since_dt;
static int64_t dt_us, since_us;
#endif
static webrtc_audio_cb on_audio;
static webrtc_text_cb on_text;
// The data channel's datagrams wait here while the socket holds more: see rx_loop.
#define DQ 96
static EXT_RAM_BSS_ATTR uint8_t dq[DQ][1500];
static uint16_t dq_len[DQ];
static unsigned dq_wr, dq_rd;
static int dq_max, dq_full; // the most that waited, and those dropped for lack of room
static uint8_t *dtls_in;    // a DTLS datagram waiting for mbedtls_ssl_read (rx task)
static int dtls_in_n;
static uint8_t *app; // decrypted DTLS application data (an SCTP packet), PSRAM
#define APP_SIZE 4096
static char *mbox; // a text message for the channel, handed to the rx task
static volatile int mbox_n;
#define MBOX_SIZE 1024

static void rnd_str(char *s, int n)
{
    static const char a[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    for (int i = 0; i < n; i++)
        s[i] = a[esp_random() % 62];
    s[n] = 0;
}

static psa_key_id_t hmac_key(const char *k)
{
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t id = 0;
    psa_set_key_type(&a, PSA_KEY_TYPE_HMAC);
    psa_set_key_bits(&a, strlen(k) * 8);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_VERIFY_MESSAGE);
    psa_set_key_algorithm(&a, PSA_ALG_HMAC(PSA_ALG_SHA_1));
    psa_import_key(&a, (const uint8_t *)k, strlen(k), &id);
    return id;
}

// The prewarmed connection to the Worker: see webrtc_prewarm.
static esp_http_client_handle_t warm;
static int64_t warm_t;
static SemaphoreHandle_t warm_lock;
static EXT_RAM_BSS_ATTR char warm_url[160];
static const char *warm_token;
#if CONFIG_EVO06_DEBUG
bool webrtc_warm_dead; // debug: warm up on / instead, which Cloudflare answers and closes
#endif
static bool warm_busy; // a warm_task is opening a connection; set and cleared with __atomic
static TaskHandle_t warm_waiter; // the task that closes the warm connection if no talk takes it
static bool warm_used;           // the last https_post went over a prewarmed connection

int webrtc_init(void)
{
    if (!warm_lock)
        warm_lock = xSemaphoreCreateMutex();
    if (fp_hex[0])
        return 0;
    if (psa_crypto_init() != PSA_SUCCESS)
        return -1;
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t key;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_SIGN_MESSAGE);
    // Any hash: the DTLS cipher suite picks SHA-256 or SHA-384 for CertificateVerify (OpenAI's
    // gives SHA-384).
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    if (psa_generate_key(&a, &key) != PSA_SUCCESS)
        return -2;
    mbedtls_pk_init(&pk);
    if (mbedtls_pk_wrap_psa(&pk, key))
        return -3;
    mbedtls_x509write_cert w;
    mbedtls_x509write_crt_init(&w);
    uint8_t serial[8];
    esp_fill_random(serial, sizeof serial);
    serial[0] &= 0x7f;
    mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&w, &pk);
    mbedtls_x509write_crt_set_issuer_key(&w, &pk);
    int e = mbedtls_x509write_crt_set_subject_name(&w, "CN=cores3") ||
            mbedtls_x509write_crt_set_issuer_name(&w, "CN=cores3") ||
            mbedtls_x509write_crt_set_serial_raw(&w, serial, sizeof serial) ||
            mbedtls_x509write_crt_set_validity(&w, "20250101000000", "20450101000000");
    static EXT_RAM_BSS_ATTR uint8_t der[600];
    int n = e ? -1 : mbedtls_x509write_crt_der(&w, der, sizeof der);
    mbedtls_x509write_crt_free(&w);
    if (n <= 0)
        return -4;
    mbedtls_x509_crt_init(&crt);
    if (mbedtls_x509_crt_parse_der(&crt, der + sizeof der - n, n))
        return -5;
    uint8_t h[32];
    size_t hl;
    psa_hash_compute(PSA_ALG_SHA_256, der + sizeof der - n, n, h, sizeof h, &hl);
    for (int i = 0; i < 32; i++)
        sprintf(fp_hex + 3 * i, "%02X%s", h[i], i < 31 ? ":" : "");
    return 0;
}

// --- STUN (RFC 5389) for ICE (RFC 8445) ---

static void put16(uint8_t *p, int v)
{
    p[0] = v >> 8;
    p[1] = v;
}
static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}
static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

// Our requests waiting for an answer: each success response is taken once, and only when its whole
// transaction id is one of these and it comes from the address the request went to. what: the
// candidate index of a check, 0xfe the nomination, 0xff a consent check to peer. A check or
// nomination sent again to the same address keeps its transaction id (a retransmission, RFC
// 5389 7.2.1), so ICE needs at most MAX_CAND + 1 entries at once; consent checks get a new id each
// time (RFC 7675). The oldest entry gives way to a new one.
#define NPEND (MAX_CAND + 4)
static EXT_RAM_BSS_ATTR struct {
    uint8_t id[12];
    uint32_t addr;
    uint16_t port;
    uint8_t what, live;
} pend[NPEND];
static int pend_next;

static void stun_request(const struct sockaddr_in *to, uint8_t what, int nominate)
{
    uint8_t b[200], v[8];
    int n = 20, k = -1;
    put16(b, 0x0001);
    put32(b + 4, COOKIE);
    for (int i = 0; what != 0xff && i < NPEND && k < 0; i++)
        if (pend[i].live && pend[i].what == what && pend[i].addr == to->sin_addr.s_addr &&
            pend[i].port == to->sin_port)
            k = i;
    if (k < 0) {
        k = pend_next;
        pend_next = (pend_next + 1) % NPEND;
        esp_fill_random(pend[k].id, 12);
        pend[k].addr = to->sin_addr.s_addr;
        pend[k].port = to->sin_port;
        pend[k].what = what;
        pend[k].live = 1;
    }
    memcpy(b + 8, pend[k].id, 12);
    char user[200];
    int ul = snprintf(user, sizeof user, "%s:%s", ans.ufrag, lufrag);
    n = stun_attr(b, n, 0x0006, user, ul);
    put32(v, (110u << 24) | (65535u << 8) | 255); // PRIORITY of a peer-reflexive candidate
    n = stun_attr(b, n, 0x0024, v, 4);
    n = stun_attr(b, n, 0x802A, tiebreak, 8); // ICE-CONTROLLING
    if (nominate)
        n = stun_attr(b, n, 0x0025, NULL, 0); // USE-CANDIDATE
    n = stun_seal(b, n, k_rpwd);
    if (n > 0)
        sendto(sock, b, n, 0, (const struct sockaddr *)to, sizeof *to);
}

// Answers a binding request from the peer, or takes note of a success response. Returns what the
// matching request was for (see pend), else -1. Only a consent response from peer refreshes
// last_ok.
static int stun_in(uint8_t *b, int n, const struct sockaddr_in *from)
{
    if (n < 20 || get32(b + 4) != COOKIE)
        return -1;
    int type = b[0] << 8 | b[1];
    if (type == 0x0001 && stun_ok(b, n, k_lpwd)) {
        uint8_t r[100], x[8];
        int m = 20;
        put16(r, 0x0101);
        memcpy(r + 4, b + 4, 16);
        x[0] = 0;
        x[1] = 1;
        put16(x + 2, ntohs(from->sin_port) ^ (COOKIE >> 16));
        put32(x + 4, ntohl(from->sin_addr.s_addr) ^ COOKIE);
        m = stun_attr(r, m, 0x0020, x, 8);
        m = stun_seal(r, m, k_lpwd);
        if (m > 0)
            sendto(sock, r, m, 0, (const struct sockaddr *)from, sizeof *from);
    } else if (type == 0x0101 && stun_ok(b, n, k_rpwd)) {
        for (int i = 0; i < NPEND; i++) {
            if (!pend[i].live || memcmp(pend[i].id, b + 8, 12) ||
                pend[i].addr != from->sin_addr.s_addr || pend[i].port != from->sin_port)
                continue;
            pend[i].live = 0; // once: a replay of it finds nothing
            int what = pend[i].what;
            if (what == 0xff && from->sin_addr.s_addr == peer.sin_addr.s_addr &&
                from->sin_port == peer.sin_port)
                last_ok = esp_timer_get_time();
            return what;
        }
    }
    return -1;
}

// --- Signalling ---

static bool cert_failed; // the last POST failed at the certificate check

bool webrtc_cert_failed(void)
{
    return cert_failed;
}

// A connection to the Worker opened ahead of the tap (webrtc_prewarm): the TLS handshake, about
// 1.8 s on this chip (its elliptic-curve maths is all software), is then done before the person
// taps Talk. The next https_post uses it if it is younger than WARM_MAX_US, and frees it either
// way, so a talk never holds it (internal RAM is shortest in a talk). warm_lock: a tap during the
// handshake waits for it, as that is quicker than starting another.
#define WARM_MAX_US (50 * 1000000LL)

static esp_http_client_handle_t https_client(const char *url, esp_http_client_method_t method)
{
    esp_http_client_config_t c = {.url = url,
                                  .method = method,
                                  .timeout_ms = 15000,
                                  .crt_bundle_attach = esp_crt_bundle_attach,
                                  .disable_auto_redirect = true,
                                  .buffer_size = 1536,
                                  .buffer_size_tx = 1024};
    return esp_http_client_init(&c);
}

static void warm_task(void *arg)
{
    xSemaphoreTake(warm_lock, portMAX_DELAY);
    // One still good for 15 s or more is kept; an older one is replaced, and its waiter let go.
    if (warm && esp_timer_get_time() - warm_t > WARM_MAX_US - 15000000LL) {
        esp_http_client_cleanup(warm);
        warm = NULL;
        if (warm_waiter)
            xTaskNotifyGive(warm_waiter);
        warm_waiter = NULL;
    }
    bool mine = false;
    if (!warm) {
        // A POST to the talk's path, with the token, that is not an SDP offer: the Worker answers
        // 400 at once and calls no one; only the connection is wanted. (The zone lets only POSTs
        // to the talk's path through; what Cloudflare refuses itself, it answers and closes.)
        // The reply is read to the end, so the connection stays open for the real POST.
        esp_http_client_handle_t h = https_client(warm_url, HTTP_METHOD_POST);
        bool ok = false;
        if (h) {
            esp_http_client_set_header(h, "Content-Type", "application/sdp");
            esp_http_client_set_header(h, "X-Robot-Token", warm_token);
        }
        if (h && esp_http_client_open(h, 1) == ESP_OK && esp_http_client_write(h, "-", 1) == 1 &&
            esp_http_client_fetch_headers(h) >= 0) {
            char sink[64];
            while (esp_http_client_read(h, sink, sizeof sink) > 0) {
            }
            ok = esp_http_client_get_status_code(h) == 400;
#if CONFIG_EVO06_DEBUG
            ok |= webrtc_warm_dead;
#endif
        }
        ESP_LOGI("webrtc", "prewarm: HTTP %d", h ? esp_http_client_get_status_code(h) : -1);
        if (ok) {
            warm = h;
            warm_t = esp_timer_get_time();
            warm_waiter = xTaskGetCurrentTaskHandle();
            mine = true;
        } else if (h) {
            esp_http_client_cleanup(h);
        }
    }
    xSemaphoreGive(warm_lock);
    __atomic_store_n(&warm_busy, false, __ATOMIC_RELEASE);
    if (mine) {
        // Wait until a talk takes it or a new one replaces it (both notify), or until it is too
        // old: then close it, so it holds no RAM or socket while the robot idles.
        // Notified: no longer ours, nothing to do (the notifier cleared warm_waiter).
        if (!ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(WARM_MAX_US / 1000 + 1000))) {
            xSemaphoreTake(warm_lock, portMAX_DELAY);
            if (warm_waiter == xTaskGetCurrentTaskHandle()) { // still ours: nobody took it
                if (warm)
                    esp_http_client_cleanup(warm);
                warm = NULL;
                warm_waiter = NULL;
            }
            xSemaphoreGive(warm_lock);
        }
    }
    vTaskDeleteWithCaps(NULL);
}

void webrtc_prewarm(const char *url, const char *token)
{
    const char *q = strchr(url, '?');
    const int n = q ? (int)(q - url) : (int)strlen(url); // the URL without its query
    // Claimed at once (the UI and the debug server may both call): one warm_task at a time, and
    // only it reads warm_url and warm_token.
    if (!warm_lock || strncmp(url, "https://", 8) || n + 1 > (int)sizeof warm_url ||
        __atomic_exchange_n(&warm_busy, true, __ATOMIC_ACQ_REL))
        return;
    memcpy(warm_url, url, n);
    warm_url[n] = 0;
#if CONFIG_EVO06_DEBUG
    if (webrtc_warm_dead) {
        const char *path = strchr(warm_url + 8, '/');
        if (path)
            strcpy((char *)path, "/");
    }
#endif
    warm_token = token;
    // Its stack in PSRAM, as the talk's: it never writes the flash.
    if (xTaskCreatePinnedToCoreWithCaps(warm_task, "warm", 16384, NULL, 4, NULL, 0,
                                        MALLOC_CAP_SPIRAM) != pdPASS)
        __atomic_store_n(&warm_busy, false, __ATOMIC_RELEASE);
}

static bool reply_whole; // the last reply read to its end (its length or last chunk), not cut

// The POST on h. Returns the HTTP status (the answer in out), -2 if the request could not be
// sent (a prewarmed connection the server has closed), or -1.
static int post_on(esp_http_client_handle_t h, const char *token, const char *body, char *out,
                   int size)
{
    esp_http_client_set_header(h, "Content-Type", "application/sdp");
    esp_http_client_set_header(h, "X-Robot-Token", token);
    int len = strlen(body), n = 0, st = -1;
    out[0] = 0;
    reply_whole = false;
    if (cancel && connecting)
        return -1;
    if (esp_http_client_open(h, len) != ESP_OK || esp_http_client_write(h, body, len) != len)
        return -2;
    int hl = esp_http_client_fetch_headers(h);
    if (hl >= 0 || esp_http_client_is_chunked_response(h)) {
        st = esp_http_client_get_status_code(h);
        int64_t end = esp_timer_get_time() + 15000000;
        int r;
        while (n < size - 1 && !(cancel && connecting) && esp_timer_get_time() < end &&
               (r = esp_http_client_read(h, out + n, size - 1 - n)) > 0)
            n += r;
        reply_whole = esp_http_client_is_complete_data_received(h);
    }
    out[n] = 0; // sent but no reply: not sent again, the Worker may have made a session
    return st;
}

// HTTPS POST of the offer to the Worker, its certificate checked against the CA bundle; the token
// names the robot. 15 s in all. Returns the HTTP status (the answer in out), or -1.
static int https_post(const char *url, const char *token, const char *body, char *out, int size)
{
    cert_failed = false;
    esp_http_client_handle_t h = NULL;
    // A handshake going on holds warm_lock: wait for it (quicker than a new one), but give up at
    // once on Cancel, and after 5 s.
    bool locked = false;
    for (int i = 0; warm_lock && !locked && !(cancel && connecting) && i < 50; i++)
        locked = xSemaphoreTake(warm_lock, pdMS_TO_TICKS(100)) == pdTRUE;
    if (locked) {
        if (warm && esp_timer_get_time() - warm_t < WARM_MAX_US) {
            h = warm;
            warm = NULL;
            if (warm_waiter)
                xTaskNotifyGive(warm_waiter); // taken: its waiter can end now
            warm_waiter = NULL;
        }
        xSemaphoreGive(warm_lock);
    }
    warm_used = h != NULL;
    if (h && (esp_http_client_set_url(h, url) != ESP_OK ||
              esp_http_client_set_method(h, HTTP_METHOD_POST) != ESP_OK)) {
        esp_http_client_cleanup(h);
        h = NULL;
        warm_used = false;
    }
    if (h) {
        // Closed by the server meanwhile? It sends nothing on an idle connection, so anything to
        // read (its close, or a reset) means closed. Checked before the offer goes, not after.
        const int fd = esp_http_client_get_socket(h);
        fd_set rd;
        FD_ZERO(&rd);
        struct timeval now = {0};
        if (fd >= 0)
            FD_SET(fd, &rd);
        if (fd < 0 || select(fd + 1, &rd, NULL, NULL, &now) != 0) {
            esp_http_client_cleanup(h);
            h = NULL;
            warm_used = false;
        }
    }
    int st = -2;
    if (h) {
        st = post_on(h, token, body, out, size);
        ESP_LOGI("webrtc", "prewarmed connection: %d", st);
        // The write failed: the offer did not reach the Worker whole, so it cannot have made a
        // session; a new connection, as without one. Once the offer is sent, never again.
        if (st == -2) {
            esp_http_client_cleanup(h);
            h = NULL;
            warm_used = false;
        }
    }
    if (!h) {
        h = https_client(url, HTTP_METHOD_POST);
        if (!h)
            return -1;
        st = post_on(h, token, body, out, size);
    }
    int tls_code = 0, tls_flags = 0;
    esp_http_client_get_and_clear_last_tls_error(h, &tls_code, &tls_flags);
    cert_failed = tls_flags != 0 || tls_code == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    return st < 0 ? -1 : st;
}

// The offer goes to url, https:// only (the Worker), and always with the token.
static int post_offer(const char *url, const char *token, const char *body, char *out, int size)
{
    return !strncmp(url, "https://", 8) && token && token[0]
               ? https_post(url, token, body, out, size)
               : -1;
}

// Appends to o, n bytes of size used; once something does not fit, it returns size (and appends
// nothing more).
__attribute__((format(printf, 4, 5))) static int addf(char *o, int n, int size, const char *f, ...)
{
    if (n >= size)
        return size;
    va_list a;
    va_start(a, f);
    int r = vsnprintf(o + n, size - n, f, a);
    va_end(a);
    return r < 0 || r >= size - n ? size : n + r;
}

static int offer(char *o, int size, const char *ip, int port)
{
    const char *common =
        "c=IN IP4 0.0.0.0\r\na=ice-ufrag:%s\r\na=ice-pwd:%s\r\na=fingerprint:sha-256 "
        "%s\r\na=setup:active\r\n"
        "a=%s\r\na=rtcp-mux\r\na=candidate:1 1 udp 2130706431 %s %d typ "
        "host\r\na=end-of-candidates\r\n";
    int n = addf(o, 0, size,
                 "v=0\r\no=- %lu 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\na=group:BUNDLE 0 1 2\r\n"
                 "m=audio 9 UDP/TLS/RTP/SAVPF %d %d\r\na=mid:0\r\n",
                 (unsigned long)esp_random(), PT_OPUS, PT_PCMU);
    n = addf(o, n, size, common, lufrag, lpwd, fp_hex, "sendrecv", ip,
             port); // OpenAI sets a sendonly audio inactive
    n = addf(o, n, size,
             "a=rtpmap:%d opus/48000/2\r\na=fmtp:%d minptime=10;useinbandfec=1\r\n"
             "a=rtpmap:%d PCMU/8000\r\na=ssrc:%lu cname:cores3\r\n"
             "m=video 9 UDP/TLS/RTP/SAVPF %d\r\na=mid:1\r\n",
             PT_OPUS, PT_OPUS, PT_PCMU, (unsigned long)as.ssrc, PT_H264);
    n = addf(o, n, size, common, lufrag, lpwd, fp_hex, "sendonly", ip, port);
    n = addf(o, n, size,
             "a=rtcp-rsize\r\na=rtpmap:%d H264/90000\r\na=fmtp:%d level-asymmetry-allowed=1;"
             "packetization-mode=1;profile-level-id=42e01f\r\na=rtcp-fb:%d nack pli\r\na=ssrc:%lu "
             "cname:cores3\r\n",
             PT_H264, PT_H264, PT_H264, (unsigned long)vs.ssrc);
    n = addf(o, n, size, "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\na=mid:2\r\n");
    n = addf(o, n, size, common, lufrag, lpwd, fp_hex, "sendrecv", ip, port);
    n = addf(o, n, size, "a=sctp-port:5000\r\na=max-message-size:65536\r\n");
    return n < size ? 0 : -1;
}

// Reads what the board needs from the answer: ICE credentials, the DTLS fingerprint, IPv4 UDP
// candidates.
// --- DTLS over the same socket (RFC 7983 demux by first byte) ---

static struct {
    int64_t start;
    uint32_t i, f;
} timer;
static void t_set(void *c, uint32_t i, uint32_t f)
{
    timer.start = esp_timer_get_time();
    timer.i = i;
    timer.f = f;
}
static int t_get(void *c)
{
    if (!timer.f)
        return -1;
    int64_t ms = (esp_timer_get_time() - timer.start) / 1000;
    return ms >= timer.f ? 2 : ms >= timer.i ? 1 : 0;
}

// A datagram that the Wi-Fi queue has no room for is lost, as on the network: DTLS and SCTP send
// it again. Not WANT_WRITE: Mbed TLS would keep the record and send it with the next write, and
// report that next one as sent when it is not.
static int d_send(void *c, const unsigned char *b, size_t n)
{
    if (sendto(sock, b, n, 0, (struct sockaddr *)&peer, sizeof peer) >= 0)
        return n;
    if (errno == ENOMEM || errno == ENOBUFS || errno == EAGAIN || errno == EWOULDBLOCK) {
        send_lost++;
        return n;
    }
    return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

// A datagram that is already in the socket: its length, or 0 with none.
static int poll_pkt(uint8_t *b, int size, struct sockaddr_in *from)
{
    socklen_t fl = sizeof *from;
    int n = recvfrom(sock, b, size, MSG_DONTWAIT, (struct sockaddr *)from, &fl);
    return n > 0 ? n : 0;
}

// Waits for a datagram up to ms; answers STUN on the way. Returns its length, 0 on timeout.
static int wait_pkt(uint8_t *b, int size, int ms, struct sockaddr_in *from)
{
    int64_t end = esp_timer_get_time() + ms * 1000LL;
    for (;;) {
        int64_t left = end - esp_timer_get_time();
        if (left <= 0 || (cancel && connecting))
            return 0;
        if (left > 50000)
            left = 50000; // to see a cancel soon
        fd_set fs;
        FD_ZERO(&fs);
        FD_SET(sock, &fs);
        struct timeval tv = {.tv_sec = left / 1000000, .tv_usec = left % 1000000};
        if (select(sock + 1, &fs, NULL, NULL, &tv) <= 0)
            continue;
        socklen_t fl = sizeof *from;
        int n = recvfrom(sock, b, size, 0, (struct sockaddr *)from, &fl);
        if (n > 0)
            return n;
    }
}

static int d_recv(void *c, unsigned char *b, size_t size, uint32_t ms)
{
    struct sockaddr_in from;
    int64_t end = esp_timer_get_time() + (ms ? ms : 1000) * 1000LL;
    for (;;) {
        int left = (end - esp_timer_get_time()) / 1000;
        int n = left > 0 ? wait_pkt(b, size, left, &from) : 0;
        if (!n)
            return MBEDTLS_ERR_SSL_TIMEOUT;
        if (b[0] < 4)
            stun_in(b, n, &from);
        else if (b[0] >= 20 && b[0] < 64 && from.sin_addr.s_addr == peer.sin_addr.s_addr &&
                 from.sin_port == peer.sin_port)
            return n;
    }
}

#ifdef CONFIG_MBEDTLS_DEBUG
static void dbg(void *c, int level, const char *file, int line, const char *s)
{
    const char *f = strrchr(file, '/');
    printf("D%d %s:%d %s", level, f ? f + 1 : file, line, s);
}
#endif

// The peer's certificate is self-signed: the trust is its SHA-256 matching the answer's
// fingerprint. mbedTLS runs with authmode optional (required wants a CA chain) and this callback
// ends the handshake on a mismatch.
static int fp_ok;
static int verify(void *c, mbedtls_x509_crt *x, int depth, uint32_t *flags)
{
    if (depth) {
        *flags = 0;
        return 0;
    }
    uint8_t h[32];
    size_t hl;
    if (psa_hash_compute(PSA_ALG_SHA_256, x->raw.p, x->raw.len, h, sizeof h, &hl) ||
        memcmp(h, ans.fp, 32))
        return MBEDTLS_ERR_X509_FATAL_ERROR;
    *flags = 0;
    fp_ok = 1;
    return 0;
}

// --- Media out ---

static void rtp_send(struct stream *s, int marker, uint32_t ts, const uint8_t *a, int na,
                     const uint8_t *b, int nb)
{
    uint8_t *p = s->buf;
    p[0] = 0x80;
    p[1] = marker << 7 | s->pt;
    put16(p + 2, s->seq);
    put32(p + 4, ts);
    put32(p + 8, s->ssrc);
    memcpy(p + 12, a, na);
    if (nb)
        memcpy(p + 12 + na, b, nb);
    int n = srtp_protect(&tx, p, 12 + na + nb, s->roc);
    if (++s->seq == 0)
        s->roc++;
    if (n > 0 && sendto(sock, p, n, 0, (struct sockaddr *)&peer, sizeof peer) == n) {
        s->pkts++;
        s->bytes += n;
    }
}

void webrtc_video(int64_t ts_us, const uint8_t *au, int len)
{
    if (sock < 0)
        return;
#if CONFIG_EVO06_DEBUG
    const int64_t v_t0 = esp_timer_get_time();
    const int v_p0 = vs.pkts;
    int v_key = 0;
#endif
    uint32_t ts = vs.ts0 + (uint32_t)(ts_us * 9 / 100);
    const uint8_t *end = au + len, *p = au;
    while (p + 3 <= end && !(p[0] == 0 && p[1] == 0 && p[2] == 1))
        p++;
    while (p + 3 <= end) {
        const uint8_t *nal = p + 3, *q = nal;
        while (q + 3 <= end && !(q[0] == 0 && q[1] == 0 && q[2] == 1))
            q++;
        const uint8_t *next = q + 3 <= end ? q : end;
        const uint8_t *e = next;
        while (e > nal && !e[-1])
            e--; // the zero of a 4-byte start code is not part of the NAL
        int n = e - nal, last = next == end;
        if (n <= 0) {
            p = next;
            continue;
        }
#if CONFIG_EVO06_DEBUG
        v_key |= (nal[0] & 0x1f) == 5;
#endif
        if (n <= MTU)
            rtp_send(&vs, last, ts, nal, n, NULL, 0);
        else { // FU-A (RFC 6184 5.8)
            uint8_t fu[2] = {(nal[0] & 0xe0) | 28, nal[0] & 0x1f};
            const uint8_t *d = nal + 1;
            int left = n - 1;
            fu[1] |= 0x80;
            while (left > 0) {
                int k = left > MTU - 2 ? MTU - 2 : left;
                if (k == left)
                    fu[1] |= 0x40;
                rtp_send(&vs, last && k == left, ts, fu, 2, d, k);
                fu[1] &= ~0x80;
                d += k;
                left -= k;
            }
        }
        p = next;
    }
#if CONFIG_EVO06_DEBUG
    {
        const unsigned i = v_sent_n % SENT_MAX;
        v_sent[i].at = v_t0;
        v_sent[i].pkts = (uint16_t)(vs.pkts - v_p0);
        v_sent[i].ms = (uint16_t)((esp_timer_get_time() - v_t0) / 1000);
        v_sent[i].key = (uint8_t)v_key;
        v_sent_n++; // after the entry is whole: the rx task reads it
    }
#endif
}

void webrtc_audio(const uint8_t *ulaw, int n)
{
    if (sock < 0)
        return;
    rtp_send(&as, 0, as.ts0, ulaw, n, NULL, 0);
    as.ts0 += n;
}

void webrtc_sinks(webrtc_audio_cb audio, webrtc_text_cb text)
{
    on_audio = audio;
    on_text = text;
}

int webrtc_send_text(const char *s)
{
    int n = strlen(s);
    if (sock < 0 || !mbox || n >= MBOX_SIZE)
        return -1;
    for (int i = 0; mbox_n && i < 20; i++)
        vTaskDelay(pdMS_TO_TICKS(10)); // the rx task takes it within 20 ms
    if (mbox_n)
        return -1;
    memcpy(mbox, s, n);
    __atomic_store_n(&mbox_n, n ? n : -1,
                     __ATOMIC_RELEASE); // the text is in place before the rx task sees it
    return 0;
}

int webrtc_channel_open(void)
{
    return sctp_open();
}

int webrtc_want_key(void)
{
    if (!want_key)
        return 0;
    want_key = 0;
    return 1;
}

static void rtcp_in_pkt(uint8_t *b, int n)
{
    if ((n = srtcp_unprotect(&rx, b, n)) < 0)
        return;
    uint32_t idx =
        get32(b + n) & 0x7fffffff; // SRTCP index: only ever forward, so a replay is dropped
    if (rtcp_have && (int32_t)(idx - rtcp_idx) <= 0)
        return;
    rtcp_have = 1;
    rtcp_idx = idx;
    rtcp_in++;
    for (int i = 0; i + 4 <= n;) {
        int pt = b[i + 1], fmt = b[i] & 31, len = 4 * ((b[i + 2] << 8 | b[i + 3]) + 1);
        if (len > n - i)
            break;
        if (pt == 206 && (fmt == 1 || fmt == 4)) {
            want_key = 1;
            pli_in++;
        }
        i += len;
    }
}

// One RTP packet from the peer: the audio it sends back (PCMU or Opus), to the audio sink.
static void rtp_in(uint8_t *b, int n)
{
    const int pt = n >= 12 ? b[1] & 0x7f : -1;
    if (pt != PT_PCMU && pt != PT_OPUS)
        return;
#if CONFIG_EVO06_DEBUG
    if (webrtc_drop_audio > 0 && ++drop_k % webrtc_drop_audio == 0)
        return; // as lost on the way: the next packet opens a gap
#endif
    uint32_t ssrc = get32(b + 8);
    int same = a_have && ssrc == a_ssrc;
    srtp_rx_t st =
        same ? a_rx : (srtp_rx_t){0}; // a new stream starts its state again, but only once a
    if ((n = srtp_unprotect(&rx, &st, b, n)) < 0) {
        a_bad++;
        return;
    } // packet of it has authenticated
    uint16_t seq = b[2] << 8 | b[3];
#if CONFIG_EVO06_DEBUG
    int lost_now = 0;
#endif
    if (same) {
        int16_t d = seq - a_seq;
        if (d <= 0) { // late or repeated: already past it
            const int i = seq % GAP_MAX;
            if (d < 0 && gap[i].missing && gap[i].seq == seq) {
                const int ms = (int)((uint32_t)(esp_timer_get_time() / 1000) - gap[i].ms);
                gap[i].missing = 0;
                a_late++;
                a_late40 += ms <= 40;
                if (ms > a_late_max)
                    a_late_max = ms;
            } else
                a_dup++; // repeated, or from a gap too wide to keep (not timed)
            return;
        }
        if (d > 1) {
            const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
            for (int k = d - 1 < GAP_MAX ? 1 : d - GAP_MAX; k < d; k++) {
                const uint16_t s = a_seq + k;
                gap[s % GAP_MAX].seq = s;
                gap[s % GAP_MAX].missing = 1;
                gap[s % GAP_MAX].ms = now;
            }
        }
        a_lost += d - 1;
#if CONFIG_EVO06_DEBUG
        lost_now = d - 1;
#endif
        if (d > 1 && on_audio)
            on_audio(NULL, d - 1, pt == PT_OPUS); // before this packet, so it plays in order
    }
    a_rx = st;
    a_have = 1;
    a_ssrc = ssrc;
    a_seq = seq;
    int h = 12 + 4 * (b[0] & 15);
    if ((b[0] & 0x10) && h + 4 <= n)
        h += 4 + 4 * (b[h + 2] << 8 | b[h + 3]);
    if (b[0] & 0x20)
        n -= b[n - 1]; // padding
    a_pkts++;
#if CONFIG_EVO06_DEBUG
    {
        const int64_t now = esp_timer_get_time();
        if (ia_last) {
            const int ms = (int)((now - ia_last) / 1000);
            ia_max = ms > ia_max ? ms : ia_max;
            ia60 += ms > 60;
            ia100 += ms > 100;
            ia150 += ms > 150;
            if (ms > 60 || lost_now) {
                typeof(hold[0]) *h = &hold[hold_n % HOLD_MAX];
                memset(h, 0, sizeof *h);
                h->at_ms = (uint32_t)((now - call_t0) / 1000);
                h->wait_ms = (uint16_t)ms;
                h->lost = (uint16_t)lost_now;
                h->after_ms = 0xffff;
                h->data = (uint16_t)since_dt;
                h->busy_ms = (uint16_t)(since_us / 1000);
                const uint32_t moved = (get32(b + 4) - ia_ts) / (pt == PT_OPUS ? 48 : 8);
                h->ts_ms = moved > 60000 ? 60000 : (uint16_t)moved;
                // The video frames sent: the last one before the wait began, and those in it.
                const unsigned n_v = v_sent_n;
                for (unsigned k = 0; k < SENT_MAX && k < n_v; k++) {
                    const typeof(v_sent[0]) *v = &v_sent[(n_v - 1 - k) % SENT_MAX];
                    if (v->at > ia_last) {
                        h->during++;
                        h->key_during |= v->key;
                        continue;
                    }
                    h->after_ms = (uint16_t)((ia_last - v->at) / 1000);
                    h->pkts = v->pkts;
                    h->send_ms = v->ms;
                    h->key = v->key;
                    break;
                }
                hold_n++;
            }
        }
        ia_last = now;
        ia_ts = get32(b + 4);
        since_dt = 0;
        since_us = 0;
    }
#endif
    if (n > h && on_audio)
        on_audio(b + h, n - h, pt == PT_OPUS);
}

// DTLS reads from the datagram rx_loop received (after the handshake, the rx task owns the DTLS
// context).
static int d_pending(void *c, unsigned char *b, size_t size)
{
    if (!dtls_in_n)
        return MBEDTLS_ERR_SSL_WANT_READ;
    int n = dtls_in_n < (int)size ? dtls_in_n : (int)size;
    memcpy(b, dtls_in, n);
    dtls_in_n = 0;
    return n;
}

static int sctp_out(const uint8_t *p, int n)
{
    int r = mbedtls_ssl_write(&ssl, p, n);
    return r == n ? 0 : -1;
}

static void sctp_msg(uint8_t *m, int n, int binary)
{
    if (!binary && on_text)
        on_text((char *)m, n); // sctp ended it with a zero, in place
}

static void dtls_rx(uint8_t *b, int n)
{
    dtls_in = b;
    dtls_in_n = n;
    int r;
    while ((r = mbedtls_ssl_read(&ssl, app, APP_SIZE)) > 0)
        sctp_input(app, r);
    dtls_in_n = 0;
    // A record that does not decrypt is dropped by Mbed TLS (DTLS); only these end the session.
    if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE)
        ended = "the peer closed DTLS";
}

static void rx_loop(void *arg)
{
    static EXT_RAM_BSS_ATTR uint8_t b[1500];
    int64_t next_check = 0, next_stack = 0;
    bool was_open = false;
    mbedtls_ssl_set_bio(&ssl, NULL, d_send, d_pending, NULL);
    if (sctp_start("oai-events", sctp_out, sctp_msg))
        ended = "no memory for the data channel";
    dq_wr = dq_rd = 0;
    while (rx_run) {
        struct sockaddr_in from;
        // The socket first, and the voice at once. A datagram of the data channel takes 5 to
        // 10 ms (DTLS, SCTP, its answer), and the events of a reply come many at a time. Handled
        // as they came, they kept the socket's queue full for a moment, and the voice that
        // arrived then was lost: 2 to 13 packets in the first second of a reply. So they wait in
        // a queue of ours, and one is handled each time the socket is empty.
        int n = dq_rd != dq_wr ? poll_pkt(b, sizeof b, &from) : wait_pkt(b, sizeof b, 20, &from);
        int from_peer =
            n > 0 && from.sin_addr.s_addr == peer.sin_addr.s_addr && from.sin_port == peer.sin_port;
#if CONFIG_EVO06_DEBUG
        const int64_t rx_t0 = esp_timer_get_time();
        bool is_dtls = false;
#endif
        if (n <= 0) {
            if (dq_rd != dq_wr) {
                dtls_rx(dq[dq_rd % DQ], dq_len[dq_rd % DQ]);
                dq_rd++;
#if CONFIG_EVO06_DEBUG
                is_dtls = true;
#endif
            }
        } else if (b[0] < 4)
            stun_in(b, n, &from); // checked by its message integrity
        else if (!from_peer)
            ; // the rest only from the selected pair
        else if (b[0] >= 20 && b[0] < 64) {
            if (dq_wr - dq_rd < DQ) {
                memcpy(dq[dq_wr % DQ], b, n);
                dq_len[dq_wr % DQ] = (uint16_t)n;
                dq_wr++;
                if ((int)(dq_wr - dq_rd) > dq_max)
                    dq_max = (int)(dq_wr - dq_rd);
            } else
                dq_full++; // no room: the peer sends its data again (SCTP)
        } else if (b[0] >= 128 && b[0] < 192 && b[1] >= 192 && b[1] <= 223)
            rtcp_in_pkt(b, n);
        else if (b[0] >= 128 && b[0] < 192)
            rtp_in(b, n);
        int mn = __atomic_load_n(&mbox_n, __ATOMIC_ACQUIRE);
        if (mn) {
            sctp_send(mbox, mn < 0 ? 0 : mn); // dropped if the channel is not open (callers check)
            mbox_n = 0;
        }
        sctp_tick();
        if (sctp_open())
            was_open = true;
        else if (was_open && !ended)
            ended = "the peer closed the data channel"; // its ABORT or SHUTDOWN
        if (esp_timer_get_time() > next_check) {        // consent freshness (RFC 7675)
            stun_request(&peer, 0xff, 1);
            next_check = esp_timer_get_time() + 2000000;
        }
        if (esp_timer_get_time() >
            next_stack) { // for webrtc_stack_free(): read here, never from outside
            rx_stack = uxTaskGetStackHighWaterMark(NULL);
            next_stack = esp_timer_get_time() + 1000000;
        }
#if CONFIG_EVO06_DEBUG
        {
            const int64_t us = esp_timer_get_time() - rx_t0;
            since_us += us;
            if (is_dtls) {
                dt_n++;
                since_dt++;
                dt_us += us;
                if (us / 1000 > dt_ms_max)
                    dt_ms_max = (int)(us / 1000);
            }
        }
#endif
    }
    sctp_stop(); // ABORT to the peer, while the rx task still owns DTLS
    rx_stack = uxTaskGetStackHighWaterMark(NULL);
    rx_task = NULL;
    vTaskDelete(NULL);
}

int webrtc_stack_free(void)
{
    return rx_stack;
}

// Consent expires after 30 s (RFC 7675); a close from the peer ends it at once.
int webrtc_alive(void)
{
    return !ended && esp_timer_get_time() - last_ok < 30000000;
}

int webrtc_stats(char *line, int size)
{
    int alive = webrtc_alive();
    int n = snprintf(
        line, size,
        "video=%d pkt %lld B audio=%d pkt rtcp=%d pli=%d peer=%s in_audio=%d lost=%d bad=%d "
        "late=%d (<=40ms %d, max %d ms) dup=%d send_lost=%d %s%s",
        vs.pkts, vs.bytes, as.pkts, rtcp_in, pli_in, alive ? "alive" : "silent", a_pkts, a_lost,
        a_bad, a_late, a_late40, a_late_max, a_dup, send_lost, ended ? ended : "",
        ended ? " " : "");
#if CONFIG_EVO06_DEBUG
    if (n < size)
        n += snprintf(
            line + n, size - n,
            "wait max %d ms, >60 %d, >100 %d, >150 %d data=%d pkt in %lld ms (slowest %d), "
            "%d waiting at most, %d dropped ",
            ia_max, ia60, ia100, ia150, dt_n, dt_us / 1000, dt_ms_max, dq_max, dq_full);
#endif
    if (n < size)
        sctp_stats(line + n, size - n);
    return alive ? 0 : -1;
}

#if CONFIG_EVO06_DEBUG
int webrtc_holds(int i, char *line, int size)
{
    const unsigned n = hold_n, have = n < HOLD_MAX ? n : HOLD_MAX;
    if (i < 0 || (unsigned)i >= have)
        return -1;
    const typeof(hold[0]) *h = &hold[(n - have + i) % HOLD_MAX];
    int at = snprintf(line, size, "  %6.1f s: wait %3u ms, lost %u; ", h->at_ms / 1000.0,
                      h->wait_ms, h->lost);
    if (h->after_ms == 0xffff)
        at += snprintf(line + at, size - at, "no video before");
    else
        at += snprintf(line + at, size - at, "%3u ms after a %sframe of %u packets (sent in %u ms)",
                       h->after_ms, h->key ? "key " : "", h->pkts, h->send_ms);
    if (at < size)
        snprintf(line + at, size - at,
                 ", %u frame(s) in the wait%s; %u data, %u ms busy; sender's clock +%u ms\n",
                 h->during, h->key_during ? " (a key frame)" : "", h->data, h->busy_ms, h->ts_ms);
    return 0;
}
#endif

void webrtc_close(void)
{
    rx_run = 0;
    while (rx_task)
        vTaskDelay(pdMS_TO_TICKS(20));
    if (sock >= 0) {
        mbedtls_ssl_close_notify(&ssl);
        close(sock);
        sock = -1;
    }
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    srtp_free(&tx);
    srtp_free(&rx);
    heap_caps_free(app);
    heap_caps_free(mbox);
    app = NULL;
    mbox = NULL;
    mbox_n = 0;
    psa_destroy_key(k_lpwd);
    psa_destroy_key(k_rpwd);
    k_lpwd = k_rpwd = 0;
}

static volatile int step_done;
int webrtc_step(void)
{
    return step_done;
}
void webrtc_cancel(int on)
{
    cancel = on;
}

static int connect_steps(const char *url, const char *token, char *why, int ws);

#define ANSWER_MAX 8192 // OpenAI's SDK takes up to 8 KB too
#define OFFER_MAX  3072

// The offer and answer hold ICE passwords: wiped before the memory goes back.
static void wipe_free(char *b)
{
    if (b) {
        mbedtls_platform_zeroize(b, ANSWER_MAX + OFFER_MAX);
        heap_caps_free(b);
    }
}

int webrtc_connect(const char *url, const char *token, char *why, int ws)
{
    connecting = 1;
    const int ret = connect_steps(url, token, why, ws);
    connecting = 0;
    return ret;
}

static int connect_steps(const char *url, const char *token, char *why, int ws)
{
    step_done = 0;
    ended = NULL;
    send_lost = 0;
    const int64_t tc0 = esp_timer_get_time(); // each step's time goes into why on success
    int64_t tc_post = 0, tc_answer = 0, tc_ice = 0;
    int ret = -8; // this board: identity, memory, the rx task
    char *buf = NULL;
    snprintf(why, ws, "ok");
    if (webrtc_init()) {
        snprintf(why, ws, "identity");
        goto fail;
    }
    webrtc_close();
    memset(pend, 0, sizeof pend);
    memset(&vs, 0, sizeof vs);
    memset(&as, 0, sizeof as);
    vs.ssrc = esp_random();
    vs.ts0 = esp_random();
    vs.seq = esp_random() & 0x7fff; // far from 65535: the peer's first ROC guess stays right
    vs.pt = PT_H264;
    as.ssrc = esp_random();
    as.ts0 = esp_random();
    as.seq = esp_random() & 0x7fff;
    as.pt = PT_PCMU;
    rtcp_in = pli_in = want_key = 0;
    memset(&a_rx, 0, sizeof a_rx);
    a_have = a_pkts = a_lost = a_bad = 0;
#if CONFIG_EVO06_DEBUG
    ia_last = 0;
    ia_max = ia60 = ia100 = ia150 = 0;
    hold_n = v_sent_n = 0;
    dt_n = dt_ms_max = since_dt = 0;
    dt_us = since_us = 0;
    call_t0 = esp_timer_get_time();
#endif
    a_late = a_late40 = a_late_max = a_dup = 0;
    dq_max = dq_full = 0;
    memset(gap, 0, sizeof gap);
    rtcp_have = 0;
    app = heap_caps_malloc(APP_SIZE, MALLOC_CAP_SPIRAM);
    mbox = heap_caps_malloc(MBOX_SIZE, MALLOC_CAP_SPIRAM);
    if (!app || !mbox) {
        snprintf(why, ws, "memory");
        goto fail;
    }
    rnd_str(lufrag, 8);
    rnd_str(lpwd, 24);
    esp_fill_random(tiebreak, sizeof tiebreak);

    ret = -1; // the network: no IP, the socket
    esp_netif_ip_info_t ip;
    esp_netif_t *nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!nif || esp_netif_get_ip_info(nif, &ip) || !ip.ip.addr) {
        snprintf(why, ws, "no ip");
        goto fail;
    }
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in me = {.sin_family = AF_INET};
    socklen_t ml = sizeof me;
    if (sock < 0 || bind(sock, (struct sockaddr *)&me, sizeof me) ||
        getsockname(sock, (struct sockaddr *)&me, &ml)) {
        snprintf(why, ws, "socket");
        goto fail;
    }
    char ips[16];
    esp_ip4addr_ntoa(&ip.ip, ips, sizeof ips);

    buf = heap_caps_malloc(ANSWER_MAX + OFFER_MAX, MALLOC_CAP_SPIRAM); // answer, then offer
    if (!buf) {
        snprintf(why, ws, "memory");
        ret = -8;
        goto fail;
    }
    ret = -2;
    if (offer(buf + ANSWER_MAX, OFFER_MAX, ips, ntohs(me.sin_port))) {
        snprintf(why, ws, "offer too big");
        goto fail;
    }
    tc_post = esp_timer_get_time();
    int st = post_offer(url, token, buf + ANSWER_MAX, buf, ANSWER_MAX);
    tc_answer = esp_timer_get_time();
    if (cancel)
        goto cancelled;
    if (st != 200 && st != 201) {
        snprintf(why, ws, "http %d", st);
        goto fail;
    }
    if (!reply_whole) { // a cut answer could still parse, with a candidate or a line missing
        snprintf(why, ws, "answer cut short (%d B)", (int)strlen(buf));
        goto fail;
    }
    step_done = 1;
    ret = -3;
    if (sdp_answer(buf, &ans, why, ws))
        goto fail;
    k_lpwd = hmac_key(lpwd);
    k_rpwd = hmac_key(ans.pwd);

    // ICE: check every candidate; the first that answers is nominated alone (USE-CANDIDATE), so
    // both ends use the same pair (a peer with several addresses would otherwise pick another
    // nominated one).
    ret = -4;
    int64_t end = esp_timer_get_time() + 5000000, next = 0;
    int got = -1, nominated = 0;
    while (!nominated && !cancel && esp_timer_get_time() < end) {
        if (esp_timer_get_time() >= next) {
            if (got < 0)
                for (int i = 0; i < ans.ncand; i++)
                    stun_request(&ans.cand[i], i, 0);
            else
                stun_request(&ans.cand[got], 0xfe, 1);
            next = esp_timer_get_time() + 100000;
        }
        struct sockaddr_in from;
        int n = wait_pkt((uint8_t *)buf, 1500, 20, &from);
        if (n > 0 && buf[0] < 4) {
            int i = stun_in((uint8_t *)buf, n, &from);
            if (got < 0 && i >= 0 && i < ans.ncand) {
                got = i;
                next = 0;
            } else if (got >= 0 && i == 0xfe)
                nominated = 1;
        }
    }
    if (cancel)
        goto cancelled;
    if (got < 0) {
        snprintf(why, ws, "no candidate answered (%d tried)", ans.ncand);
        goto fail;
    }
    if (!nominated) {
        snprintf(why, ws, "nomination not answered");
        goto fail;
    }
    peer = ans.cand[got];
    tc_ice = esp_timer_get_time();

    step_done = 2;
    ret = -5; // DTLS client
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    static const mbedtls_ssl_srtp_profile prof[] = {MBEDTLS_TLS_SRTP_AES128_CM_HMAC_SHA1_80,
                                                    MBEDTLS_TLS_SRTP_UNSET};
    // Only ECDHE (forward secrecy) with AES-GCM: what WebRTC peers offer, and nothing weaker to
    // fall back to.
    static const int suites[] = {MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
                                 MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
                                 MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
                                 MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384, 0};
    int e = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                        MBEDTLS_SSL_TRANSPORT_DATAGRAM, MBEDTLS_SSL_PRESET_DEFAULT);
#ifdef CONFIG_MBEDTLS_DEBUG
    mbedtls_ssl_conf_dbg(&conf, dbg, NULL);
    mbedtls_debug_set_threshold(2);
#endif
    if (!e) {
        mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
        mbedtls_ssl_conf_verify(&conf, verify, NULL);
        mbedtls_ssl_conf_handshake_timeout(&conf, 250, 8000);
        mbedtls_ssl_conf_ciphersuites(&conf, suites);
        e = mbedtls_ssl_conf_own_cert(&conf, &crt, &pk) ||
            mbedtls_ssl_conf_dtls_srtp_protection_profiles(&conf, prof) ||
            mbedtls_ssl_setup(&ssl, &conf) || mbedtls_ssl_set_hostname(&ssl, NULL);
    }
    if (e) {
        snprintf(why, ws, "dtls setup -0x%x", -e);
        goto fail;
    }
    mbedtls_ssl_set_bio(&ssl, NULL, d_send, NULL, d_recv);
    mbedtls_ssl_set_timer_cb(&ssl, NULL, t_set, t_get);
    mbedtls_ssl_set_mtu(&ssl, MTU);
    int64_t t0 = esp_timer_get_time();
    fp_ok = 0;
    while ((e = mbedtls_ssl_handshake(&ssl)) == MBEDTLS_ERR_SSL_WANT_READ ||
           e == MBEDTLS_ERR_SSL_WANT_WRITE || e == MBEDTLS_ERR_SSL_TIMEOUT) {
        if (cancel || esp_timer_get_time() - t0 > 10000000)
            break;
    }
    if (cancel)
        goto cancelled;
    if (e) {
        snprintf(why, ws, "dtls -0x%x", -e);
        goto fail;
    }
    if (!fp_ok || mbedtls_ssl_get_verify_result(&ssl)) {
        snprintf(why, ws, "dtls fingerprint");
        goto fail;
    }

    step_done = 3;
    ret = -6; // SRTP keys (RFC 5764 4.2): client key, server key, salts
    mbedtls_dtls_srtp_info si;
    mbedtls_ssl_get_dtls_srtp_negotiation_result(&ssl, &si);
    uint8_t km[60];
    if (si.MBEDTLS_PRIVATE(chosen_dtls_srtp_profile) != MBEDTLS_TLS_SRTP_AES128_CM_HMAC_SHA1_80 ||
        mbedtls_ssl_export_keying_material(&ssl, km, sizeof km, "EXTRACTOR-dtls_srtp", 19, NULL, 0,
                                           0) ||
        srtp_init(&tx, km, km + 32) || srtp_init(&rx, km + 16, km + 46)) {
        mbedtls_platform_zeroize(km, sizeof km); // a plain memset may be optimized away
        snprintf(why, ws, "srtp");
        goto fail;
    }
    mbedtls_platform_zeroize(km, sizeof km); // a plain memset may be optimized away
    snprintf(why, ws, "peer %s:%d prep %d, https%s %d, ice %d, dtls %d ms, audio %s",
             inet_ntoa(peer.sin_addr), ntohs(peer.sin_port), (int)((tc_post - tc0) / 1000),
             warm_used ? " (prewarmed)" : "", (int)((tc_answer - tc_post) / 1000),
             (int)((tc_ice - tc_answer) / 1000), (int)((esp_timer_get_time() - t0) / 1000),
             ans.audio);
    wipe_free(buf);
    buf = NULL;
    last_ok = esp_timer_get_time();
    rx_run = 1;
    if (xTaskCreatePinnedToCore(rx_loop, "rtc_rx", 5120, NULL, 4, &rx_task, 0) != pdPASS) {
        rx_run = 0;
        rx_task = NULL;
        snprintf(why, ws, "rx task");
        ret = -8;
        goto fail;
    }
    return 0;
cancelled:
    snprintf(why, ws, "cancelled");
    ret = -7;
fail:
    wipe_free(buf);
    webrtc_close();
    return ret;
}

#if CONFIG_EVO06_DEBUG
int webrtc_https_test(const char *url, const char *body, bool *prewarmed, bool *whole, int *len)
{
    static EXT_RAM_BSS_ATTR char out[16384]; // Cloudflare's 403 page fits whole
    const int st = https_post(url, "", body, out, sizeof out);
    *prewarmed = warm_used;
    *whole = reply_whole;
    *len = (int)strlen(out);
    return st;
}
#endif
