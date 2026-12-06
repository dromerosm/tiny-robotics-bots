// web: the lab network over HTTP, on tr_ota's server.
//
//   GET  /ap   settings, clients and the last events, as text. The password
//              only with the update token (X-Token), as on the screen.
//   POST /ap?profile=wpa3&ssid=lab&password=...&hidden=0&channel=6&max=10
//              (X-Token) changes what is given and keeps the rest.
#include "web.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ap.h"
#include "esp_http_server.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "tr_ota.h"
#include "tr_ota_parts.h"

// Decode %xx and + in place.
static void url_decode(char *s)
{
    char *out = s;
    for (; *s; s++) {
        if (*s == '+') {
            *out++ = ' ';
        } else if (*s == '%' && s[1] && s[2]) {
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

static esp_err_t ap_get_handler(httpd_req_t *req)
{
    const bool owner = tr_ota_header_is(req, "X-Token", tr_ota_token());
    ap_settings_t s;
    ap_get(&s);
    char *text = malloc(3072);
    if (!text) {
        tr_ota_send_error(req, "500 Internal Server Error", "no memory\n");
        return ESP_OK;
    }
    const ap_profile_t *p = ap_profile(s.profile);
    const uint32_t ip = ap_ip();
    int n = snprintf(text, 3072,
                     "profile: %s (%s)\nssid: %s%s\npassword: %s\nchannel: %d\n"
                     "address: " IPSTR "/24\nmax clients: %d\n",
                     p->key, p->detail, s.ssid, s.hidden ? " (hidden)" : "",
                     !p->password ? "(none)"
                     : owner      ? s.password
                                  : "(send X-Token to see it)",
                     ap_channel(), IP2STR((esp_ip4_addr_t *)&ip), s.max_clients);

    ap_client_t c[AP_MAX_CLIENTS];
    const int count = ap_clients(c, AP_MAX_CLIENTS);
    n += snprintf(text + n, 3072 - n, "\nclients: %d\n", count);
    for (int i = 0; i < count && n < 2900; i++) {
        n += snprintf(text + n, 3072 - n, "  " MACSTR "  %d dBm  " IPSTR "  %s\n",
                      MAC2STR(c[i].mac), c[i].rssi, IP2STR((esp_ip4_addr_t *)&c[i].ip), c[i].name);
    }

    char lines[8][AP_EVENT_LEN];
    const int events = ap_events(lines, 8);
    n += snprintf(text + n, 3072 - n, "\nevents:\n");
    for (int i = 0; i < events && n < 2900; i++) {
        n += snprintf(text + n, 3072 - n, "  %s\n", lines[i]);
    }
    n += snprintf(text + n, 3072 - n, "\nprofiles:");
    for (int i = 0; i < ap_profile_count() && n < 3000; i++) {
        n += snprintf(text + n, 3072 - n, " %s", ap_profile(i)->key);
    }
    snprintf(text + n, 3072 - n, "\n");
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, text);
    free(text);
    return ESP_OK;
}

static esp_err_t ap_post_handler(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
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
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        esp_err_t err = tr_ota_add_uri(&uris[i]);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}
