// web: the lab network over HTTP, on tr_ota's server.
//
//   GET  /ap   settings, clients and the last events, as text. The password
//              only with the update token (X-Token), as on the screen.
//   POST /ap?profile=wpa3&ssid=lab&password=...&hidden=0&channel=6&max=10
//              (X-Token) changes what is given and keeps the rest.
//   GET  /ap/events?since=N  the numbered event history (events.h), for tests.
//
// A management answer carries X-Lab-Resource (what served it) and, for
// GET /ap, X-Lab-Event: the boot ID and number of its own "served" event.
#include "web.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ap.h"
#include "esp_http_server.h"
#include "esp_app_desc.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "events.h"
#include "firewall.h"
#include "tr_ota.h"
#include "tr_ota_parts.h"

// Decode %xx and + in place.
static void url_decode(char *s)
{
    char *out = s;
    for (; *s; s++) {
        if (*s == '+') {
            *out++ = ' ';
        } else if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            const char hex[3] = {s[1], s[2], 0};
            *out++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else {
            *out++ = *s;
        }
    }
    *out = 0;
}

static bool query_value(const char *query, const char *key, char *out, size_t size)
{
    if (httpd_query_key_value(query, key, out, size) != ESP_OK) {
        return false;
    }
    url_decode(out);
    return true;
}

// A text buffer that never runs past its end: once full, more text is cut.
typedef struct {
    char *text;
    size_t size, used;
} text_t;

static void add(text_t *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void add(text_t *t, const char *fmt, ...)
{
    if (t->used + 1 >= t->size) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    const int n = vsnprintf(t->text + t->used, t->size - t->used, fmt, args);
    va_end(args);
    if (n > 0) {
        t->used = t->used + n < t->size ? t->used + n : t->size - 1;
    }
}

static esp_err_t ap_get_handler(httpd_req_t *req)
{
    if (!ap_ready()) {
        tr_ota_send_error(req, "503 Service Unavailable", "starting\n");
        return ESP_OK;
    }
    const bool owner = tr_ota_header_is(req, "X-Token", tr_ota_token());
    ap_settings_t s;
    ap_get(&s);
    text_t t = {.text = malloc(3072), .size = 3072};
    if (!t.text) {
        tr_ota_send_error(req, "500 Internal Server Error", "no memory\n");
        return ESP_OK;
    }
    t.text[0] = 0;
    const ap_profile_t *p = ap_profile(s.profile);
    const char *password = !p->password ? "(none)"
                           : owner      ? s.password
                                        : "(send X-Token to see it)";
    esp_ip4_addr_t ip = {.addr = ap_ip()};
    add(&t, "profile: %s (%s)\n", p->key, p->detail);
    add(&t, "ssid: %s%s\n", s.ssid, s.hidden ? " (hidden)" : "");
    add(&t, "password: %s\n", password);
    add(&t, "channel: %d\n", ap_channel());
    add(&t, "address: " IPSTR "/24\n", IP2STR(&ip));
    add(&t, "max clients: %d\n", s.max_clients);
    firewall_counts_t fw;
    firewall_counts(&fw);
    add(&t, "firewall: dropped %lu IPv4 and %lu IPv6 from the lab, %lu IPv4 from home\n",
        (unsigned long)fw.lab_v4, (unsigned long)fw.lab_v6, (unsigned long)fw.home_v4);
    firewall_drop_t drops[8];
    const int n_drops = firewall_last_drops(drops, 8);
    for (int i = 0; i < n_drops; i++) {
        esp_ip4_addr_t src = {.addr = drops[i].src}, dst = {.addr = drops[i].dst};
        add(&t, "  dropped " IPSTR " > " IPSTR " proto %u port %u flags 0x%04x len %u/%u\n",
            IP2STR(&src), IP2STR(&dst), drops[i].proto, drops[i].dport, drops[i].offset,
            drops[i].len, drops[i].tot_len);
    }

    ap_client_t c[AP_MAX_CLIENTS];
    const int count = ap_clients(c, AP_MAX_CLIENTS);
    add(&t, "\nclients: %d\n", count);
    for (int i = 0; i < count; i++) {
        esp_ip4_addr_t cip = {.addr = c[i].ip};
        add(&t, "  " MACSTR "  %d dBm  " IPSTR "  %s\n", MAC2STR(c[i].mac), c[i].rssi, IP2STR(&cip),
            c[i].name);
    }

    char lines[8][AP_EVENT_LEN];
    const int events = ap_events(lines, 8);
    add(&t, "\nevents:\n");
    for (int i = 0; i < events; i++) {
        add(&t, "  %s\n", lines[i]);
    }
    add(&t,
        "\nradio: configured %s; per-client auth mode, cipher and SA reuse: unknown (the AP "
        "driver does not report them)\n",
        p->key);
    add(&t, "\nprofiles:");
    for (int i = 0; i < ap_profile_count(); i++) {
        add(&t, " %s", ap_profile(i)->key);
    }
    add(&t, "\n");
    event_t e = {.kind = EV_SERVED, .status = 200};
    events_from_socket(httpd_req_to_sockfd(req), &e);
    strlcpy(e.route, "/ap", sizeof(e.route));
    char id[24];
    snprintf(id, sizeof(id), "%08lx-%lu", (unsigned long)events_boot_id(),
             (unsigned long)events_add(&e));
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Lab-Resource", "management-ap");
    httpd_resp_set_hdr(req, "X-Lab-Event", id);
    httpd_resp_sendstr(req, t.text);
    free(t.text);
    return ESP_OK;
}

static const char *kind_name(uint8_t kind)
{
    static const char *const names[] = {"drop", "deny", "served", "tls-ok", "tls-fail", "wifi"};
    return kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "?";
}

// What a TLS library error means, for the ones a lab test meets.
static const char *tls_reason(int32_t code)
{
    switch (code) {
        case -0x7480:
            return "no-client-certificate";
        case -0x7280:
            return "connection-closed";
        case -0x7780:
            return "fatal-alert";
        case -0x2700:
            return "certificate-not-trusted";
        case -0x0050:
            return "connection-reset";
        case 0:
            return "unknown";
        default:
            return "other";
    }
}

// GET /ap/events?since=N: events numbered after N, one line each, oldest
// first. The first line has the boot ID, the build date, and the oldest and
// newest numbers the board still holds: if oldest > N+1, events were lost.
static esp_err_t events_handler(httpd_req_t *req)
{
    char query[32], value[12];
    uint32_t since = 0;
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "since", value, sizeof(value)) == ESP_OK) {
        since = strtoul(value, NULL, 10);
    }
    event_t *list = malloc(64 * sizeof(event_t));
    if (!list) {
        tr_ota_send_error(req, "500 Internal Server Error", "no memory\n");
        return ESP_OK;
    }
    uint32_t oldest, newest;
    const int n = events_read(since, list, 64, &oldest, &newest);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Lab-Resource", "management-events");
    char line[256];
    snprintf(line, sizeof(line),
             "boot=%08lx built=\"%s %s\" uptime_ms=%lu oldest=%lu newest=%lu since=%lu count=%d\n",
             (unsigned long)events_boot_id(), esp_app_get_description()->date,
             esp_app_get_description()->time, (unsigned long)(esp_timer_get_time() / 1000),
             (unsigned long)oldest, (unsigned long)newest, (unsigned long)since, n);
    httpd_resp_sendstr_chunk(req, line);
    for (int i = 0; i < n; i++) {
        const event_t *e = &list[i];
        esp_ip4_addr_t peer = {.addr = e->peer_ip}, local = {.addr = e->local_ip};
        static const char *const ifs[] = {"none", "lab", "home"};
        text_t t = {.text = line, .size = sizeof(line)};
        line[0] = 0;
        add(&t, "n=%lu t=%lu profile=%s kind=%s if=%s", (unsigned long)e->n,
            (unsigned long)e->uptime_ms, ap_profile(e->profile)->key, kind_name(e->kind),
            ifs[e->ingress < 3 ? e->ingress : 0]);
        if (e->proto) {
            add(&t, " peer=" IPSTR ":%u local=" IPSTR ":%u", IP2STR(&peer), e->peer_port,
                IP2STR(&local), e->local_port);
        }
        if (e->route[0]) {
            add(&t, " route=%s status=%u", e->route, e->status);
        }
        if (e->kind == EV_TLS_OK || e->kind == EV_TLS_FAIL) {
            add(&t, " listener=%u conn=%lu", e->local_port, (unsigned long)e->conn);
        }
        if (e->kind == EV_TLS_FAIL && e->code) {
            add(&t, " code=-0x%04lx reason=%s", (unsigned long)-e->code, tls_reason(e->code));
        } else if (e->kind == EV_TLS_FAIL) {
            add(&t, " code=unknown reason=unknown");
        }
        if (e->kind == EV_TLS_OK) {
            const char *cn = strncmp(e->detail, "CN=", 3) == 0 ? e->detail + 3 : e->detail;
            add(&t, " client_cn=%s", cn[0] ? cn : "none");
        } else if (e->detail[0]) {
            add(&t, " detail=%s", e->detail);
        }
        add(&t, "\n");
        httpd_resp_sendstr_chunk(req, line);
    }
    httpd_resp_sendstr_chunk(req, NULL);
    free(list);
    return ESP_OK;
}

static esp_err_t ap_post_handler(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    if (!ap_ready()) {
        tr_ota_send_error(req, "503 Service Unavailable", "starting\n");
        return ESP_OK;
    }
    char query[256];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        tr_ota_send_error(req, "400 Bad Request", "nothing to change\n");
        return ESP_OK;
    }
    ap_settings_t s;
    ap_get(&s);
    char value[96];
    if (query_value(query, "profile", value, sizeof(value))) {
        s.profile = ap_profile_find(value);
    }
    if (query_value(query, "ssid", value, sizeof(value))) {
        if (strlen(value) >= sizeof(s.ssid)) {
            tr_ota_send_error(req, "400 Bad Request", "ssid: 1 to 32 characters\n");
            return ESP_OK;
        }
        strlcpy(s.ssid, value, sizeof(s.ssid));
    }
    if (query_value(query, "password", value, sizeof(value))) {
        if (strlen(value) >= sizeof(s.password)) {
            tr_ota_send_error(req, "400 Bad Request", "password: 8 to 63 characters\n");
            return ESP_OK;
        }
        strlcpy(s.password, value, sizeof(s.password));
    }
    if (query_value(query, "hidden", value, sizeof(value))) {
        s.hidden = atoi(value) != 0;
    }
    if (query_value(query, "channel", value, sizeof(value))) {
        s.channel = atoi(value);
    }
    if (query_value(query, "max", value, sizeof(value))) {
        s.max_clients = atoi(value);
    }
    const char *problem = ap_apply(&s);
    if (problem) {
        tr_ota_send_error(req, "400 Bad Request", problem);
        return ESP_OK;
    }
    httpd_resp_sendstr(req, "ok\n");
    return ESP_OK;
}

esp_err_t web_start(void)
{
    static const httpd_uri_t uris[] = {
        {.uri = "/ap", .method = HTTP_GET, .handler = ap_get_handler},
        {.uri = "/ap", .method = HTTP_POST, .handler = ap_post_handler},
        {.uri = "/ap/events", .method = HTTP_GET, .handler = events_handler},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        esp_err_t err = tr_ota_add_uri(&uris[i]);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}
