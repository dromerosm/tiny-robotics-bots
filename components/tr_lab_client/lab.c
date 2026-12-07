// The lab client. The stick has one radio and one station, so it can be on
// only one network at a time. It lives on the home network (tr_ota, for
// updates) and goes to the lab network only for a try:
//
//   1. tr_ota_wifi_pause(): tr_ota leaves home and lends us the station
//   2. join "cores3-lab" with the security of the profile, wait for DHCP
//   3. ping 192.168.4.1 and ask its page for lab clients (port 8080): extras,
//      since the DHCP exchange already proved data flows with the new keys
//   4. leave, tr_ota_wifi_resume(): back home
//
// A test run does this for each profile. Before each try, from home, it
// switches the access point with POST http://cores3-lite.local/ap?profile=<key>
// (X-Token). At the end it puts the access point back on the profile it had.
#include "lab.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_check.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ping/ping_sock.h"
#include "sdkconfig.h"
#include "tr_ota.h"
#include "probe_io.h"

static const char *TAG = "lab";

#define JOIN_MS      15000 // one try: associate and get an address
#define HOME_MS      30000 // back on the home network
#define PAUSE_MS     10000 // tr_ota lets go of the station
#define SWITCH_MS    1500  // the access point restarts with a new profile
#define HTTP_MS      4000
#define MAX_ATTEMPTS 2 // connects within one try (the first may miss a beacon)

#define CONNECTED BIT0
#define GOT_IP    BIT1
#define FAILED    BIT2

static EventGroupHandle_t net;
static TaskHandle_t task;
static volatile int asked; // the test lab_test() asked for
static SemaphoreHandle_t lock;
static volatile bool borrowed; // the station is ours: count its events
static volatile int last_reason;
static volatile int64_t connected_us;
static volatile wifi_auth_mode_t link_auth;
static lab_state_t state;
static lab_result_t rows[16];
static lab_tls_result_t tls_rows[4];
static lab_result_t neg_rows[8];
static const lab_neg_case_t *neg_now; // the negative case being tried, or NULL
static void (*changed)(void);

static const char *lab_ssid(void)
{
    return CONFIG_LAB_SSID[0] ? CONFIG_LAB_SSID : "cores3-lab";
}

const char *lab_ap_host(void)
{
    return CONFIG_LAB_AP_HOST[0] ? CONFIG_LAB_AP_HOST : "cores3-lite.local";
}

static void notify(void)
{
    if (changed) {
        changed();
    }
}

void lab_set_note(const char *note)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    strlcpy(state.note, note, sizeof(state.note));
    xSemaphoreGive(lock);
    notify();
}

static const char *auth_name(wifi_auth_mode_t a)
{
    switch (a) {
        case WIFI_AUTH_OPEN:
            return "open";
        case WIFI_AUTH_WEP:
            return "WEP";
        case WIFI_AUTH_WPA_PSK:
            return "WPA";
        case WIFI_AUTH_WPA2_PSK:
            return "WPA2";
        case WIFI_AUTH_WPA_WPA2_PSK:
            return "WPA/WPA2";
        case WIFI_AUTH_WPA3_PSK:
            return "WPA3-SAE";
        case WIFI_AUTH_WPA2_WPA3_PSK:
            return "WPA2/WPA3";
        case WIFI_AUTH_OWE:
            return "OWE";
        default:
            return "other";
    }
}

static const char *cipher_name(wifi_cipher_type_t c)
{
    switch (c) {
        case WIFI_CIPHER_TYPE_UNKNOWN:
            return "unknown";
        case WIFI_CIPHER_TYPE_NONE:
            return "none";
        case WIFI_CIPHER_TYPE_WEP40:
            return "WEP40";
        case WIFI_CIPHER_TYPE_WEP104:
            return "WEP104";
        case WIFI_CIPHER_TYPE_TKIP:
            return "TKIP";
        case WIFI_CIPHER_TYPE_CCMP:
            return "CCMP";
        case WIFI_CIPHER_TYPE_TKIP_CCMP:
            return "TKIP+CCMP";
        case WIFI_CIPHER_TYPE_AES_CMAC128:
            return "CMAC";
        case WIFI_CIPHER_TYPE_GCMP:
            return "GCMP";
        case WIFI_CIPHER_TYPE_GCMP256:
            return "GCMP-256";
        case WIFI_CIPHER_TYPE_AES_GMAC128:
            return "GMAC-128";
        case WIFI_CIPHER_TYPE_AES_GMAC256:
            return "GMAC-256";
        default: {
            static char unknown[8][8]; // a few at once in one log line
            static int at;
            char *out = unknown[at++ % 8];
            snprintf(out, 8, "c%d", (int)c);
            return out;
        }
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!borrowed) {
        return; // the home network: tr_ota's business
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        const wifi_event_sta_connected_t *e = data;
        link_auth = e->authmode;
        connected_us = esp_timer_get_time();
        xEventGroupSetBits(net, CONNECTED);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *e = data;
        last_reason = e->reason;
        xEventGroupClearBits(net, CONNECTED | GOT_IP);
        xEventGroupSetBits(net, FAILED);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(net, GOT_IP);
    }
}

// Ping the access point: lwIP answers it, whatever runs on its ports, and
// the AP's firewall lets ping through. Returns how many of 5 came back.
static void on_ping_end(esp_ping_handle_t h, void *arg)
{
    xTaskNotifyGive((TaskHandle_t)arg);
}

static int ping(const esp_ip4_addr_t *to)
{
    esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
    cfg.count = 5;
    cfg.interval_ms = 500;
    cfg.timeout_ms = 1000;
    cfg.target_addr.type = IPADDR_TYPE_V4;
    cfg.target_addr.u_addr.ip4.addr = to->addr;
    const esp_ping_callbacks_t cbs = {.cb_args = xTaskGetCurrentTaskHandle(),
                                      .on_ping_end = on_ping_end};
    esp_ping_handle_t h;
    if (esp_ping_new_session(&cfg, &cbs, &h) != ESP_OK) {
        return 0;
    }
    ulTaskNotifyTake(pdTRUE, 0);
    esp_ping_start(h);
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(8000));
    uint32_t replies = 0;
    esp_ping_get_profile(h, ESP_PING_PROF_REPLY, &replies, sizeof(replies));
    esp_ping_stop(h);
    esp_ping_delete_session(h);
    return (int)replies;
}

// The CoreS3 Lite names what served an answer (evo-05-ap README, "Event history").
static esp_err_t on_http(esp_http_client_event_t *e)
{
    lab_http_id_t *id = e->user_data;
    if (id && e->event_id == HTTP_EVENT_ON_HEADER && e->header_key && e->header_value) {
        if (!strcasecmp(e->header_key, "X-Lab-Resource")) {
            strlcpy(id->resource, e->header_value, sizeof(id->resource));
        } else if (!strcasecmp(e->header_key, "X-Lab-Event")) {
            strlcpy(id->event, e->header_value, sizeof(id->event));
        }
    }
    return ESP_OK;
}

// One HTTP request. Returns the status, or -1 if nothing answered. body may
// be NULL.
int lab_http(esp_http_client_method_t method, const char *url, bool token, char *body, size_t size)
{
    return lab_http_id(method, url, token, body, size, NULL);
}

// The same, and the answer's X-Lab-Resource and X-Lab-Event in *id (may be NULL).
int lab_http_id(esp_http_client_method_t method, const char *url, bool token, char *body,
                size_t size, lab_http_id_t *id)
{
    if (id) {
        memset(id, 0, sizeof(*id));
    }
    const esp_http_client_config_t cfg = {.url = url,
                                          .method = method,
                                          .timeout_ms = HTTP_MS,
                                          .disable_auto_redirect = true,
                                          .event_handler = on_http,
                                          .user_data = id};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return -1;
    }
    if (token) {
        esp_http_client_set_header(c, "X-Token", CONFIG_LAB_AP_TOKEN);
    }
    int status = -1;
    if (esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) >= 0) {
        status = esp_http_client_get_status_code(c);
        if (body && size) {
            const int n = esp_http_client_read_response(c, body, (int)size - 1);
            body[n > 0 ? n : 0] = '\0';
        }
    }
    esp_http_client_cleanup(c);
    return status;
}

// Auto: what the lab network offers now. With a password set, ESP-IDF
// refuses open and OWE networks, so look first. WIFI_AUTH_MAX if not seen.
static wifi_auth_mode_t scan_lab(uint8_t channel)
{
    wifi_scan_config_t scan = {.ssid = (uint8_t *)lab_ssid(), .channel = channel};
    wifi_auth_mode_t auth = WIFI_AUTH_MAX;
    if (esp_wifi_scan_start(&scan, true) == ESP_OK) {
        uint16_t n = 1;
        wifi_ap_record_t ap;
        if (esp_wifi_scan_get_ap_records(&n, &ap) == ESP_OK && n == 1) {
            auth = ap.authmode;
        }
    }
    esp_wifi_clear_ap_list();
    return auth;
}

// The station config for a profile: exactly its security, nothing weaker.
static void config_for(int index, wifi_config_t *cfg, uint8_t channel)
{
    memset(cfg, 0, sizeof(*cfg));
    wifi_sta_config_t *sta = &cfg->sta;
    strlcpy((char *)sta->ssid, lab_ssid(), sizeof(sta->ssid));
    sta->channel = channel; // the lab network shares the home network's channel
    sta->scan_method = WIFI_FAST_SCAN;
    sta->sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    const lab_profile_t *p = lab_profile(index);
    if (!p) {
        // Auto: whatever the access point offers now.
        const wifi_auth_mode_t auth = scan_lab(channel);
        if (auth != WIFI_AUTH_OPEN && auth != WIFI_AUTH_OWE) {
            strlcpy((char *)sta->password, CONFIG_LAB_PASSWORD, sizeof(sta->password));
        }
        sta->threshold.authmode = WIFI_AUTH_OPEN;
        sta->owe_enabled = auth == WIFI_AUTH_OWE;
        return;
    }
    if (p->password) {
        strlcpy((char *)sta->password, CONFIG_LAB_PASSWORD, sizeof(sta->password));
    }
    static const wifi_auth_mode_t min[] = {[LAB_MIN_OPEN] = WIFI_AUTH_OPEN,
                                           [LAB_MIN_OWE] = WIFI_AUTH_OWE,
                                           [LAB_MIN_WPA] = WIFI_AUTH_WPA_PSK,
                                           [LAB_MIN_WPA2] = WIFI_AUTH_WPA2_PSK,
                                           [LAB_MIN_WPA3] = WIFI_AUTH_WPA3_PSK};
    sta->threshold.authmode = min[p->min];
    sta->owe_enabled = p->min == LAB_MIN_OWE;
    sta->pmf_cfg.required = p->pmf_required;
    lab_pwe_t pwe = p->pwe;
    if (neg_now) {
        // A negative case: the profile's network, asked for the wrong way.
        if (neg_now->wrong_password) {
            strlcpy((char *)sta->password, "not-the-lab-password", sizeof(sta->password));
        }
        sta->threshold.authmode = min[neg_now->min];
        sta->pmf_cfg.required = false;
        sta->disable_wpa3_compatible_mode = neg_now->no_compat;
        pwe = neg_now->pwe;
    }
    sta->sae_pwe_h2e = pwe == LAB_PWE_H2E   ? WPA3_SAE_PWE_HASH_TO_ELEMENT
                       : pwe == LAB_PWE_HNP ? WPA3_SAE_PWE_HUNT_AND_PECK
                                            : WPA3_SAE_PWE_BOTH;
}

static uint32_t ms_since(int64_t t0_us, int64_t t_us)
{
    return t_us > t0_us ? (uint32_t)((t_us - t0_us) / 1000) : 0;
}

static void fail(lab_result_t *r, const char *why)
{
    if (!r->why[0]) {
        strlcpy(r->why, why, sizeof(r->why));
    }
}

// Steps 1 to 4 above. r->profile and r->ap_set are set by the caller.
static void try_join(lab_result_t *r, void (*while_joined)(void))
{
    r->done = true;
    wifi_ap_record_t home;
    const uint8_t channel = esp_wifi_sta_get_ap_info(&home) == ESP_OK ? home.primary : 0;
    if (tr_ota_wifi_pause(PAUSE_MS) != ESP_OK) {
        fail(r, "station busy");
        return;
    }
    lab_set_note("joining the lab");
    wifi_config_t cfg;
#ifdef CONFIG_TR_LAB_PROBE
    if (r->profile >= 0) {
        wifi_auth_mode_t seen = scan_lab(channel);
        strlcpy(r->advertised, seen == WIFI_AUTH_MAX ? "unseen" : auth_name(seen),
                sizeof(r->advertised));
    }
#endif
    config_for(r->profile, &cfg, channel);
    xEventGroupClearBits(net, CONNECTED | GOT_IP | FAILED);
    last_reason = 0;
    borrowed = true;
    if (esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK) {
        borrowed = false;
        fail(r, "station config failed");
        tr_ota_wifi_resume();
        return;
    }

    const int64_t t0 = esp_timer_get_time();
    for (int attempt = 0; attempt < MAX_ATTEMPTS; attempt++) {
        const int64_t left = JOIN_MS - (esp_timer_get_time() - t0) / 1000;
        if (left <= 0) {
            break;
        }
        xEventGroupClearBits(net, FAILED);
        r->tries++;
        esp_wifi_connect();
        EventBits_t bits = xEventGroupWaitBits(net, CONNECTED | GOT_IP | FAILED, pdFALSE, pdFALSE,
                                               pdMS_TO_TICKS(left));
        if ((bits & CONNECTED) && !(bits & (GOT_IP | FAILED))) {
            lab_set_note("joined, waiting for DHCP");
            const int64_t rest = JOIN_MS - (esp_timer_get_time() - t0) / 1000;
            bits = xEventGroupWaitBits(net, GOT_IP | FAILED, pdFALSE, pdFALSE,
                                       pdMS_TO_TICKS(rest > 0 ? rest : 1));
        }
        if (bits & GOT_IP) {
            break;
        }
        if (!(bits & FAILED)) {
            esp_wifi_disconnect(); // timed out: stop the attempt
            break;
        }
        if (attempt == 0) {
            r->first_reason = last_reason;
        }
        vTaskDelay(pdMS_TO_TICKS(300));
    }

    const EventBits_t bits = xEventGroupGetBits(net);
    r->reason = bits & GOT_IP ? 0 : last_reason;
    if (bits & (CONNECTED | GOT_IP)) {
        r->joined = true;
        r->join_ms = ms_since(t0, connected_us);
        strlcpy(r->auth, auth_name(link_auth), sizeof(r->auth));
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            r->rssi = ap.rssi;
            snprintf(r->cipher, sizeof(r->cipher), "%s/%s", cipher_name(ap.pairwise_cipher),
                     cipher_name(ap.group_cipher));
        }
    }
    if (bits & GOT_IP) {
        r->got_ip = true;
        r->ip_ms = ms_since(t0, esp_timer_get_time());
        esp_netif_ip_info_t ip = {0};
        esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"), &ip);
        r->ip = ip.ip.addr;
        // The AP's address. Its DHCP offers no router (the lab has no way
        // out), so the gateway is 0.0.0.0: use the AP's fixed address then.
        esp_ip4_addr_t ap_ip = ip.gw;
        if (!ap_ip.addr) {
            ap_ip.addr = ESP_IP4TOADDR(192, 168, 4, 1);
        }
        // Extras: a ping, and the AP's page for lab clients (port 8080), which
        // says which profile it runs and how it hears us. The AP's firewall
        // decides what gets through, so neither one counts for the pass.
        lab_set_note("pinging the AP");
        r->pings = ping(&ap_ip);
        lab_set_note("asking the AP over HTTP");
        char url[48], body[256];
        snprintf(url, sizeof url, "http://" IPSTR ":8080/me", IP2STR(&ap_ip));
        r->me_status = lab_http(HTTP_METHOD_GET, url, false, body, sizeof body);
        if (r->me_status == 200) {
            lab_parse_me(body, r->ap_profile, sizeof(r->ap_profile), &r->ap_rssi);
        }
        r->reached = r->pings > 0 || r->ap_profile[0];
        if (r->ap_profile[0] && lab_profile(r->profile) &&
            strcmp(r->ap_profile, lab_profile(r->profile)->key) != 0) {
            fail(r, "AP runs another profile");
        }
    } else if (r->joined) {
        fail(r, "no address from DHCP");
    } else {
        const char *name = lab_reason_name(r->reason);
        if (name) {
            fail(r, name);
        } else if (r->reason) {
            char why[24];
            snprintf(why, sizeof why, "reason %d", r->reason);
            fail(r, why);
        } else {
            fail(r, "timed out");
        }
    }
    ESP_LOGI(TAG, "%s: %s, %s %s, %d dBm, ip %lu ms, %d tries (1st reason %d)%s%s",
             neg_now                   ? neg_now->name
             : lab_profile(r->profile) ? lab_profile(r->profile)->key
                                       : "auto",
             lab_passed(r) ? "pass" : "FAIL", r->auth, r->cipher, r->rssi, (unsigned long)r->ip_ms,
             r->tries, r->first_reason, r->why[0] ? ", " : "", r->why);

    if (while_joined && r->got_ip) {
        while_joined();
    }
    lab_set_note("going back home");
    esp_wifi_disconnect();
    xEventGroupWaitBits(net, FAILED, pdFALSE, pdFALSE, pdMS_TO_TICKS(2000));
    borrowed = false;
    tr_ota_wifi_resume();
}

bool lab_wait_home(void)
{
    if (tr_ota_wifi_wait(HOME_MS)) {
        return true;
    }
    lab_set_note("no home Wi-Fi");
    return false;
}

static void publish(const lab_result_t *r)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    state.last = *r;
    state.ok += lab_passed(r);
    if (r->profile >= 0 && r->profile < (int)(sizeof(rows) / sizeof(rows[0]))) {
        rows[r->profile] = *r;
    }
    xSemaphoreGive(lock);
    notify();
}

// TLS ----------------------------------------------------------------------
//
// The lab's certificates are embedded at build time from LAB_TLS_DIR (see
// main/CMakeLists.txt), never from git. Without them there is no TLS test.
#if LAB_TLS
extern const char ca_pem_start[] asm("_binary_ca_pem_start");
extern const char ca_pem_end[] asm("_binary_ca_pem_end");
extern const char wrong_ca_pem_start[] asm("_binary_wrong_ca_pem_start");
extern const char wrong_ca_pem_end[] asm("_binary_wrong_ca_pem_end");
extern const char client_pem_start[] asm("_binary_client_pem_start");
extern const char client_pem_end[] asm("_binary_client_pem_end");
extern const char client_key_start[] asm("_binary_client_key_start");
extern const char client_key_end[] asm("_binary_client_key_end");

#define AP_ADDR "192.168.4.1"

// One case: the handshake, then GET /me over it.
void lab_tls_request(const lab_tls_case_t *c, lab_tls_result_t *r)
{
    memset(r, 0, sizeof(*r));
    r->done = true;
    esp_tls_cfg_t cfg = {
        .timeout_ms = 6000,
        .common_name = AP_ADDR, // the server certificate has SAN IP:192.168.4.1
    };
    if (c->wrong_ca) {
        cfg.cacert_pem_buf = (const unsigned char *)wrong_ca_pem_start;
        cfg.cacert_pem_bytes = wrong_ca_pem_end - wrong_ca_pem_start;
    } else {
        cfg.cacert_pem_buf = (const unsigned char *)ca_pem_start;
        cfg.cacert_pem_bytes = ca_pem_end - ca_pem_start;
    }
    if (c->client_cert) {
        cfg.clientcert_pem_buf = (const unsigned char *)client_pem_start;
        cfg.clientcert_pem_bytes = client_pem_end - client_pem_start;
        cfg.clientkey_pem_buf = (const unsigned char *)client_key_start;
        cfg.clientkey_pem_bytes = client_key_end - client_key_start;
    }
    esp_tls_t *tls = esp_tls_init();
    if (!tls) {
        r->err = ESP_ERR_NO_MEM;
        return;
    }
    const int64_t t0 = esp_timer_get_time();
    const int ok = esp_tls_conn_new_sync(AP_ADDR, strlen(AP_ADDR), c->port, &cfg, tls);
    r->ms = ms_since(t0, esp_timer_get_time());
    if (ok == 1) {
        r->connected = true;
        static const char req[] =
            "GET /me HTTP/1.0\r\nHost: " AP_ADDR "\r\nConnection: close\r\n\r\n";
        char body[512];
        int at = 0;
        if (esp_tls_conn_write(tls, req, sizeof(req) - 1) == sizeof(req) - 1) {
            for (int n; at < (int)sizeof(body) - 1 &&
                        (n = esp_tls_conn_read(tls, body + at, sizeof(body) - 1 - at)) > 0;) {
                at += n;
            }
        }
        body[at > 0 ? at : 0] = '\0';
        // An open request still counts: some servers drop the TLS link at
        // once after the answer, without a close message.
        const char *text = strstr(body, "\r\n\r\n");
        if (text && sscanf(body, "HTTP/%*d.%*d %d", &r->http_status) == 1) {
            lab_parse_value(text + 4, "transport", r->transport, sizeof(r->transport));
            lab_parse_value(text + 4, "client_cn", r->client_cn, sizeof(r->client_cn));
            lab_parse_value(text + 4, "tls_conn", r->tls_conn, sizeof(r->tls_conn));
        }
    } else {
        esp_tls_error_handle_t e = NULL;
        int tls_err = 0, flags = 0;
        if (esp_tls_get_error_handle(tls, &e) == ESP_OK && e) {
            esp_tls_get_and_clear_last_error(e, &tls_err, &flags);
        }
        r->err = tls_err;
        r->flags = (uint32_t)flags;
    }
    esp_tls_conn_destroy(tls);
    ESP_LOGI(TAG, "tls %s: %s %s, %lu ms, err -0x%04x, flags 0x%lx%s%s", c->name,
             r->connected ? "connected" : "refused", r->transport, (unsigned long)r->ms,
             r->err < 0 ? -r->err : r->err, (unsigned long)r->flags, r->client_cn[0] ? ", cn=" : "",
             r->client_cn);
}

static void tls_cases_now(void)
{
    for (int i = 0; i < lab_tls_case_count(); i++) {
        char note[40];
        snprintf(note, sizeof note, "TLS %s", lab_tls_case(i)->name);
        lab_set_note(note);
        lab_tls_result_t r;
        lab_tls_request(lab_tls_case(i), &r);
        xSemaphoreTake(lock, portMAX_DELAY);
        tls_rows[i] = r;
        state.step = i + 1;
        xSemaphoreGive(lock);
        notify();
    }
}
#endif

static void do_tls(void)
{
#if LAB_TLS
    lab_result_t r = {.profile = LAB_AUTO, .ap_set = -1};
    xSemaphoreTake(lock, portMAX_DELAY);
    memset(tls_rows, 0, sizeof(tls_rows));
    state.step = 0;
    state.steps = lab_tls_case_count();
    xSemaphoreGive(lock);
    try_join(&r, tls_cases_now);
    publish(&r);
    lab_wait_home();
    int ok = 0;
    for (int i = 0; i < lab_tls_case_count(); i++) {
        ok += lab_tls_as_expected(lab_tls_case(i), &tls_rows[i]);
    }
    char note[40];
    snprintf(note, sizeof note, "TLS: %d of %d as expected", ok, lab_tls_case_count());
    lab_set_note(note);
#else
    lab_set_note("no TLS files at build time");
#endif
}

static void do_auto(void)
{
    lab_result_t r = {.profile = LAB_AUTO, .ap_set = -1};
    xSemaphoreTake(lock, portMAX_DELAY);
    state.step = state.steps = 1;
    xSemaphoreGive(lock);
    try_join(&r, NULL);
    publish(&r);
    lab_wait_home();
    char note[40];
    snprintf(note, sizeof note, "auto: %s", lab_passed(&r) ? "pass" : "FAIL");
    lab_set_note(note);
}

// A request to the access point over the home network. While it starts (an
// update, a restart) it answers 503 "starting", or nothing: try again for
// up to AP_WAIT_MS.
#define AP_WAIT_MS 30000
static int ap_http(esp_http_client_method_t method, const char *url, char *body, size_t size)
{
    const int64_t until = esp_timer_get_time() / 1000 + AP_WAIT_MS;
    for (;;) {
        const int status = lab_http(method, url, method == HTTP_METHOD_POST, body, size);
        if ((status != 503 && status > 0) || esp_timer_get_time() / 1000 >= until) {
            return status;
        }
        lab_set_note("AP starting, waiting");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

// POST the profile to the access point, from home. True if it said "ok".
bool lab_set_profile(const char *key)
{
    char url[96], body[64];
    snprintf(url, sizeof url, "http://%s/ap?profile=%s", lab_ap_host(), key);
    const int status = ap_http(HTTP_METHOD_POST, url, body, sizeof body);
    if (status != 200) {
        ESP_LOGW(TAG, "AP: %s -> %d %s", key, status, status > 0 ? body : "");
    }
    return status == 200;
}

// The profile the access point runs now, asked from home. False if unknown.
bool lab_read_profile(char *key, size_t size)
{
    lab_set_note("asking the AP its profile");
    char url[64], body[160];
    snprintf(url, sizeof url, "http://%s/ap", lab_ap_host());
    if (!lab_wait_home() || ap_http(HTTP_METHOD_GET, url, body, sizeof body) != 200 ||
        !lab_parse_ap_profile(body, key, size)) {
        lab_set_note("AP not found");
        return false;
    }
    return true;
}

static void ap_back(const char *before)
{
    char note[40];
    snprintf(note, sizeof note, "AP back to %s", before);
    lab_set_note(note);
    if (!lab_wait_home() || !lab_set_profile(before)) {
        ESP_LOGW(TAG, "could not put the AP back on %s", before);
    }
}

// Profiles first..first+count-1: switch the access point, join, and at the
// end put the access point back on the profile it had.
static void do_profiles(int first, int count)
{
    const bool all = count > 1;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (all) {
        memset(rows, 0, sizeof(rows));
        for (int i = 0; i < lab_profile_count(); i++) {
            rows[i].profile = i;
            rows[i].ap_set = -1;
        }
        state.has_run = false;
    }
    state.steps = count;
    xSemaphoreGive(lock);

    char before[16] = "";
    if (!lab_read_profile(before, sizeof before)) {
        return;
    }
    for (int i = first; i < first + count; i++) {
        const lab_profile_t *p = lab_profile(i);
        xSemaphoreTake(lock, portMAX_DELAY);
        state.step = i - first + 1;
        xSemaphoreGive(lock);
        char note[40];
        snprintf(note, sizeof note, "AP to %s", p->key);
        lab_set_note(note);

        lab_result_t r = {.profile = i};
        if (!lab_wait_home()) {
            r.done = true;
            fail(&r, "no home Wi-Fi");
        } else if (!lab_set_profile(p->key)) {
            r.done = true;
            r.ap_set = 0;
            fail(&r, "AP refused the profile");
        } else {
            r.ap_set = 1;
            vTaskDelay(pdMS_TO_TICKS(SWITCH_MS));
            try_join(&r, NULL);
        }
        publish(&r);
    }
    ap_back(before);
    xSemaphoreTake(lock, portMAX_DELAY);
    if (all) {
        state.has_run = true;
        state.run_ok = state.ok;
        state.run_n = count;
        snprintf(state.note, sizeof(state.note), "%d of %d ok", state.ok, count);
    } else {
        snprintf(state.note, sizeof(state.note), "%s: %s", lab_profile(first)->key,
                 lab_passed(&state.last) ? "pass" : "FAIL");
    }
    ESP_LOGI(TAG, "%s: %d of %d passed, AP back on %s", all ? "all" : lab_profile(first)->key,
             state.ok, count, before);
    xSemaphoreGive(lock);
    notify();
}

// The negative cases: for each, switch the access point to its profile and
// join the wrong way. A refusal is the expected end, except for the downgrade.
static void do_neg(void)
{
    const int count = lab_neg_case_count();
    xSemaphoreTake(lock, portMAX_DELAY);
    memset(neg_rows, 0, sizeof(neg_rows));
    state.steps = count;
    xSemaphoreGive(lock);
    char before[16] = "";
    if (!lab_read_profile(before, sizeof before)) {
        return;
    }
    int ok = 0;
    for (int i = 0; i < count; i++) {
        const lab_neg_case_t *c = lab_neg_case(i);
        xSemaphoreTake(lock, portMAX_DELAY);
        state.step = i + 1;
        xSemaphoreGive(lock);
        char note[40];
        snprintf(note, sizeof note, "AP to %s", c->ap);
        lab_set_note(note);
        lab_result_t r = {.profile = lab_profile_find(c->ap)};
        if (!lab_wait_home()) {
            r.done = true;
            fail(&r, "no home Wi-Fi");
        } else if (!lab_set_profile(c->ap)) {
            r.done = true;
            r.ap_set = 0;
            fail(&r, "AP refused the profile");
        } else {
            r.ap_set = 1;
            vTaskDelay(pdMS_TO_TICKS(SWITCH_MS));
            neg_now = c;
            try_join(&r, NULL);
            neg_now = NULL;
        }
        const bool expected = lab_neg_as_expected(c, &r);
        ok += expected;
        ESP_LOGI(TAG, "neg %s: %s (reason %d)", c->name, expected ? "as expected" : "NOT expected",
                 r.reason);
        xSemaphoreTake(lock, portMAX_DELAY);
        neg_rows[i] = r;
        state.last = r;
        state.ok = ok;
        xSemaphoreGive(lock);
        notify();
    }
    ap_back(before);
    char note[40];
    snprintf(note, sizeof note, "neg: %d of %d as expected", ok, count);
    lab_set_note(note);
    ESP_LOGI(TAG, "%s, AP back on %s", note, before);
}

static void lab_task(void *arg)
{
    // Updates first: an app on trial must reach home to stay.
    while (!tr_ota_wifi_wait(HOME_MS)) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
#ifdef CONFIG_TR_LAB_PROBE
    probe_recover();
    xSemaphoreTake(lock, portMAX_DELAY);
    state.busy = false;
    xSemaphoreGive(lock);
#else
    lab_set_note("ready");
#endif
    for (;;) {
        xTaskNotifyWait(0, UINT32_MAX, NULL, portMAX_DELAY);
        const int which = asked;
        xSemaphoreTake(lock, portMAX_DELAY);
        state.busy = true;
        state.test = which;
        state.step = state.ok = 0;
        state.started_ms = esp_timer_get_time() / 1000;
        xSemaphoreGive(lock);
        notify();
#ifdef CONFIG_TR_LAB_PROBE
        if (which == LAB_PROBE_TEST) {
            probe_run();
        } else
#endif
            if (which == LAB_TLS_TEST) {
            do_tls();
        } else if (which == LAB_NEG_TEST) {
            do_neg();
        } else if (which == LAB_AUTO) {
            do_auto();
        } else if (which == LAB_ALL) {
            do_profiles(0, lab_profile_count());
        } else {
            do_profiles(which, 1);
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        state.busy = false;
        xSemaphoreGive(lock);
        notify();
    }
}

const char *lab_test_name(int which)
{
    const lab_profile_t *p = lab_profile(which);
    return p                       ? p->key
           : which == LAB_ALL      ? "all"
           : which == LAB_TLS_TEST ? "tls"
           : which == LAB_NEG_TEST ? "neg"
                                   : "auto";
}

bool lab_test(int which)
{
#ifdef CONFIG_TR_LAB_PROBE
    if (which != LAB_PROBE_TEST || !state.can_run)
        return false;
#else
    if ((which != LAB_AUTO && which != LAB_TLS_TEST && !state.can_run) ||
        (which == LAB_TLS_TEST && !LAB_TLS) ||
        (which != LAB_AUTO && which != LAB_ALL && which != LAB_TLS_TEST && which != LAB_NEG_TEST &&
         !lab_profile(which)))
        return false;
#endif
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool start = task && !state.busy;
    if (start) {
        state.busy = true;
        asked = which;
    }
    xSemaphoreGive(lock);
    if (start)
        xTaskNotifyGive(task);
    return start;
}

void probe_join(lab_result_t *r, const lab_neg_case_t *negative, void (*connected)(void))
{
    neg_now = negative;
    try_join(r, connected);
    neg_now = NULL;
}

void lab_get(lab_state_t *out)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    *out = state;
    xSemaphoreGive(lock);
}

int lab_rows(lab_result_t *out, int max)
{
    const int n = lab_profile_count() < max ? lab_profile_count() : max;
    xSemaphoreTake(lock, portMAX_DELAY);
    memcpy(out, rows, n * sizeof(rows[0]));
    xSemaphoreGive(lock);
    return n;
}

int lab_tls_rows(lab_tls_result_t *out, int max)
{
    const int n = lab_tls_case_count() < max ? lab_tls_case_count() : max;
    xSemaphoreTake(lock, portMAX_DELAY);
    memcpy(out, tls_rows, n * sizeof(tls_rows[0]));
    xSemaphoreGive(lock);
    return n;
}

int lab_neg_rows(lab_result_t *out, int max)
{
    const int n = lab_neg_case_count() < max ? lab_neg_case_count() : max;
    xSemaphoreTake(lock, portMAX_DELAY);
    memcpy(out, neg_rows, n * sizeof(neg_rows[0]));
    xSemaphoreGive(lock);
    return n;
}

void lab_on_change(void (*fn)(void))
{
    changed = fn;
}

// Web ------------------------------------------------------------------------

static void status_line(char *text, size_t size)
{
    lab_state_t s;
    lab_get(&s);
    char row[64];
#ifdef CONFIG_TR_LAB_PROBE
    snprintf(text, size, "lab probe: %s\n", s.note);
    return;
#endif
    lab_row(&s.last, row, sizeof row);
    snprintf(text, size, "lab: %s, last %s\n", s.note, s.last.done ? row : "none");
}

static esp_err_t page_handler(httpd_req_t *req)
{
#ifdef CONFIG_TR_LAB_PROBE
    return probe_page(req);
#endif
    const size_t size = 12288;
    char *html = malloc(size);
    if (!html) {
        tr_ota_send_error(req, "500 Internal Server Error", "no memory\n");
        return ESP_OK;
    }
    lab_state_t s;
    lab_get(&s);
    static lab_result_t copy[16];
    const int n = lab_rows(copy, 16);
    char row[64];
    lab_row(&s.last, row, sizeof row);
    int at = snprintf(
        html, size,
        "<!doctype html><meta charset=utf-8><meta name=viewport content=\"width=device-width\">"
        "<title>sticks3 lab</title><style>body{font:14px system-ui;margin:16px}"
        "table{border-collapse:collapse}td,th{border:1px solid #888;padding:3px 6px;"
        "text-align:left}.ok{color:#080}.fail{color:#c00}</style>"
        "<h1>Lab client</h1><p>Network <b>%s</b>, access point <b>%s</b>. Now: %s.</p>"
        "<p>Last try: <code>%s</code></p><h2>Test run</h2><p>%s</p>",
        lab_ssid(), lab_ap_host(), s.note, s.last.done ? row : "none",
        s.has_run ? "" : "No complete run yet.");
    if (at > 0 && (size_t)at < size) {
        at += lab_table_html(copy, n, html + at, size - at);
    }
    if (LAB_TLS && at > 0 && (size_t)at < size) {
        lab_tls_result_t t[4];
        const int m = lab_tls_rows(t, 4);
        at += snprintf(html + at, size - at,
                       "<h2>TLS</h2><table><tr><th>Case</th><th>Expected</th><th>Result</th>"
                       "<th>Handshake</th><th>Client CN</th><th>Error</th></tr>\n");
        for (int i = 0; i < m && at > 0 && (size_t)at < size; i++) {
            const lab_tls_case_t *c = lab_tls_case(i);
            const bool ok = lab_tls_as_expected(c, &t[i]);
            at += snprintf(html + at, size - at,
                           "<tr><td>%s</td><td>%s</td><td class=\"%s\">%s</td><td>%lu ms</td>"
                           "<td>%s</td><td>-0x%04x, flags 0x%lx</td></tr>\n",
                           c->name, c->expect_ok ? "pass" : "refused", ok ? "ok" : "fail",
                           !t[i].done       ? "-"
                           : t[i].connected ? "connected"
                                            : "refused",
                           (unsigned long)t[i].ms, t[i].client_cn,
                           t[i].err < 0 ? -t[i].err : t[i].err, (unsigned long)t[i].flags);
        }
        if (at > 0 && (size_t)at < size) {
            snprintf(html + at, size - at, "</table>\n");
        }
    }
    if (at > 0 && (size_t)at < size) {
        static lab_result_t neg[8];
        const int m = lab_neg_rows(neg, 8);
        at += snprintf(html + at, size - at,
                       "<h2>Negative joins</h2><table><tr><th>Case</th><th>AP profile</th>"
                       "<th>Expected</th><th>Result</th><th>Reason</th></tr>\n");
        for (int i = 0; i < m && at > 0 && (size_t)at < size; i++) {
            const lab_neg_case_t *c = lab_neg_case(i);
            const lab_result_t *r = &neg[i];
            const char *why = lab_reason_name(r->reason);
            at += snprintf(html + at, size - at,
                           "<tr><td>%s</td><td>%s</td><td>%s</td><td class=\"%s\">%s %s</td>"
                           "<td>%d %s</td></tr>\n",
                           c->name, c->ap, c->expect_join ? c->auth : "refused",
                           lab_neg_as_expected(c, r) ? "ok" : "fail",
                           !r->done    ? "-"
                           : r->joined ? "joined"
                                       : "refused",
                           r->joined ? r->auth : "", r->reason, why ? why : "");
        }
        if (at > 0 && (size_t)at < size) {
            snprintf(html + at, size - at, "</table>\n");
        }
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, html);
    free(html);
    return ESP_OK;
}

// POST /lab/test?profile=all|auto|tls|neg|<key>
static esp_err_t test_handler(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
#ifdef CONFIG_TR_LAB_PROBE
    if (!lab_test(LAB_PROBE_TEST)) {
        tr_ota_send_error(req, "409 Conflict", "busy or missing lab token\n");
    } else {
        httpd_resp_sendstr(req, "started\n");
    }
    return ESP_OK;
#endif
    char query[64], key[16] = "auto";
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "profile", key, sizeof(key));
    }
    const int which = strcmp(key, "tls") == 0    ? LAB_TLS_TEST
                      : strcmp(key, "neg") == 0  ? LAB_NEG_TEST
                      : strcmp(key, "all") == 0  ? LAB_ALL
                      : strcmp(key, "auto") == 0 ? LAB_AUTO
                                                 : lab_profile_find(key);
    if (which == -1 && strcmp(key, "auto") != 0) {
        tr_ota_send_error(req, "400 Bad Request",
                          "profile: all, auto, tls, neg or a profile key\n");
        return ESP_OK;
    }
    if (which == LAB_TLS_TEST && !LAB_TLS) {
        tr_ota_send_error(req, "409 Conflict", "no TLS files at build time (LAB_TLS_DIR)\n");
        return ESP_OK;
    }
    if (which != LAB_AUTO && which != LAB_TLS_TEST && !state.can_run) {
        tr_ota_send_error(req, "409 Conflict", "no AP token at build time (LAB_AP_TOKEN)\n");
        return ESP_OK;
    }
    if (state.busy) {
        tr_ota_send_error(req, "409 Conflict", "a test is running\n");
        return ESP_OK;
    }
    lab_test(which);
    httpd_resp_sendstr(req, "started: the stick leaves home for a few seconds, see GET /lab\n");
    return ESP_OK;
}

esp_err_t lab_start(void)
{
    net = xEventGroupCreate();
    lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(net && lock, ESP_ERR_NO_MEM, TAG, "no memory");
#ifdef CONFIG_TR_LAB_PROBE
    state.busy = true;
#endif
    state.can_run = CONFIG_LAB_AP_TOKEN[0] != '\0';
    strlcpy(state.note, "starting", sizeof(state.note));
    state.last.profile = LAB_AUTO;
    const esp_err_t err = esp_event_loop_create_default(); // tr_ota_start() may not have run
    ESP_RETURN_ON_FALSE(err == ESP_OK || err == ESP_ERR_INVALID_STATE, err, TAG, "event loop");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL),
                        TAG, "events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL),
                        TAG, "events");
    static const httpd_uri_t uris[] = {
        {.uri = "/lab", .method = HTTP_GET, .handler = page_handler},
#ifdef CONFIG_TR_LAB_PROBE
        {.uri = "/lab/run", .method = HTTP_POST, .handler = test_handler},
#else
        {.uri = "/lab/test", .method = HTTP_POST, .handler = test_handler},
#endif
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        ESP_RETURN_ON_ERROR(tr_ota_add_uri(&uris[i]), TAG, "uri");
    }
    ESP_RETURN_ON_ERROR(tr_ota_add_status(status_line), TAG, "status");
    ESP_RETURN_ON_FALSE(xTaskCreate(lab_task, "lab", 14336, NULL, 4, &task) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "lab task"); // mbedTLS needs room
    return ESP_OK;
}
