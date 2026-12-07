// lab: a small web server for the lab clients, at http://192.168.4.1:8080/.
//
// Read only. It tells each client about its own connection and about the
// network, never the password and never the other clients. It is a server of
// its own, apart from tr_ota's (which is for the home network), and it
// answers only clients of the lab network: the firewall lets no one else
// reach the AP's address, and each request is checked again here.
//
//   GET /        a page for a browser
//   GET /me      the same as key=value lines, for a board in the lab
//   GET /ca.pem  the lab CA, to trust the HTTPS servers (tls.c)
//
// tls.c serves the same pages over HTTPS on 443 and 8443.
#include "lab.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "ap.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "events.h"
#include "firewall.h"
#include "lwip/sockets.h"
#include "tls.h"

static const char *TAG = "lab";

typedef struct {
    uint32_t ip; // network byte order
    bool known;  // in the client list
    ap_client_t client;
} peer_t;

// The client's IPv4 address, if it is in the lab network (the AP's /24).
static bool lab_peer(httpd_req_t *req, peer_t *peer)
{
    struct sockaddr_storage addr;
    socklen_t len = sizeof(addr);
    if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&addr, &len) != 0) {
        return false;
    }
    uint32_t ip = 0;
    if (addr.ss_family == AF_INET) {
        ip = ((struct sockaddr_in *)&addr)->sin_addr.s_addr;
    } else if (addr.ss_family == AF_INET6) {
        const struct sockaddr_in6 *a6 = (struct sockaddr_in6 *)&addr;
        // An IPv4 client on a dual-stack socket: ::ffff:a.b.c.d
        if (a6->sin6_addr.un.u32_addr[0] || a6->sin6_addr.un.u32_addr[1] ||
            a6->sin6_addr.un.u32_addr[2] != PP_HTONL(0xFFFF)) {
            return false;
        }
        ip = a6->sin6_addr.un.u32_addr[3];
    }
    const uint32_t mask = PP_HTONL(0xFFFFFF00);
    const uint32_t ap = ap_ip();
    if (!ip || !ap || (ip & mask) != (ap & mask)) {
        return false;
    }
    memset(peer, 0, sizeof(*peer));
    peer->ip = ip;
    ap_client_t c[AP_MAX_CLIENTS];
    const int n = ap_clients(c, AP_MAX_CLIENTS);
    for (int i = 0; i < n; i++) {
        if (c[i].ip == ip) {
            peer->client = c[i];
            peer->known = true;
        }
    }
    return true;
}

// Write text with & < > " ' escaped.
static void escape(char *out, size_t size, const char *in)
{
    size_t n = 0;
    for (; *in && n + 7 < size; in++) {
        const char *rep = *in == '&'    ? "&amp;"
                          : *in == '<'  ? "&lt;"
                          : *in == '>'  ? "&gt;"
                          : *in == '"'  ? "&quot;"
                          : *in == '\'' ? "&#39;"
                                        : NULL;
        if (rep) {
            n += strlcpy(out + n, rep, size - n);
        } else {
            out[n++] = *in;
        }
    }
    out[n] = 0;
}

static bool refuse(httpd_req_t *req)
{
    peer_t peer;
    if (ap_ready() && lab_peer(req, &peer)) {
        return false;
    }
    ESP_LOGW(TAG, "%s: refused, not a lab client", req->uri);
    event_t e = {.kind = EV_DENY, .status = 403};
    events_from_socket(httpd_req_to_sockfd(req), &e);
    strlcpy(e.route, req->uri, sizeof(e.route));
    events_add(&e);
    httpd_resp_set_status(req, "403 Forbidden");
    httpd_resp_sendstr(req, "only for clients of the lab network\n");
    return true;
}

// How this request came: plain HTTP, HTTPS, or HTTPS with a client
// certificate (and its name).
static lab_transport_t transport(httpd_req_t *req, char *client, size_t size)
{
    const lab_transport_t mode = (lab_transport_t)(intptr_t)req->user_ctx;
    client[0] = 0;
    if (mode == LAB_MUTUAL_TLS) {
        tls_client_name(httpd_req_to_sockfd(req), client, size);
    }
    return mode;
}

static const char *transport_key(lab_transport_t mode)
{
    return mode == LAB_MUTUAL_TLS ? "mtls" : mode == LAB_TLS ? "https" : "http";
}

// The least free stack this server task has had, TLS handshake included.
static void log_stack(void)
{
    ESP_LOGI(TAG, "stack left: %u bytes", (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static esp_err_t me_handler(httpd_req_t *req)
{
    if (refuse(req)) {
        return ESP_OK;
    }
    httpd_resp_set_hdr(req, "X-Lab-Resource", "lab-me");
    log_stack();
    peer_t peer;
    lab_peer(req, &peer);
    ap_settings_t s;
    ap_get(&s);
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000000);
    esp_ip4_addr_t ip = {.addr = peer.ip};
    char text[400];
    int n = snprintf(text, sizeof(text), "ip=" IPSTR "\n", IP2STR(&ip));
    if (peer.known) {
        n += snprintf(text + n, sizeof(text) - n,
                      "mac=" MACSTR "\nrssi=%d\nname=%s\nconnected_s=%lu\n",
                      MAC2STR(peer.client.mac), peer.client.rssi, peer.client.name,
                      (unsigned long)(now - peer.client.joined_s));
    }
    char client[48];
    const lab_transport_t mode = transport(req, client, sizeof(client));
    n += snprintf(text + n, sizeof(text) - n, "transport=%s\n", transport_key(mode));
    if (client[0]) {
        n += snprintf(text + n, sizeof(text) - n, "client_cn=%s\n", client);
    }
    const uint32_t conn = mode == LAB_HTTP ? 0 : tls_conn(httpd_req_to_sockfd(req));
    if (conn) {
        // The same number as the tls-ok event in GET /ap/events.
        n += snprintf(text + n, sizeof(text) - n, "tls_conn=%lu\n", (unsigned long)conn);
    }
    snprintf(text + n, sizeof(text) - n, "network=%s\nprofile=%s\nchannel=%d\n", s.ssid,
             ap_profile(s.profile)->key, ap_channel());
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, text);
    return ESP_OK;
}

typedef struct {
    char ssid[200], name[150], you[600], client[48], client_html[150], how[260], net[700];
    ap_client_t c[AP_MAX_CLIENTS];
} page_t;

static esp_err_t page_handler(httpd_req_t *req)
{
    if (refuse(req)) {
        return ESP_OK;
    }
    httpd_resp_set_hdr(req, "X-Lab-Resource", "lab-page");
    log_stack();
    peer_t peer;
    lab_peer(req, &peer);
    ap_settings_t s;
    ap_get(&s);
    const ap_profile_t *p = ap_profile(s.profile);
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000000);
    // The page's buffers come from the heap: the server tasks have small stacks.
    page_t *pg = malloc(sizeof(page_t));
    if (!pg) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
        return ESP_OK;
    }
    escape(pg->ssid, sizeof(pg->ssid), s.ssid);
    esp_ip4_addr_t ip = {.addr = peer.ip};
    if (peer.known) {
        escape(pg->name, sizeof(pg->name), peer.client.name[0] ? peer.client.name : "(none)");
        const uint32_t up = now - peer.client.joined_s;
        snprintf(pg->you, sizeof(pg->you),
                 "<tr><th>Address</th><td>" IPSTR "</td></tr>"
                 "<tr><th>MAC</th><td>" MACSTR "</td></tr>"
                 "<tr><th>Signal</th><td>%d dBm</td></tr>"
                 "<tr><th>Name (DHCP)</th><td>%s</td></tr>"
                 "<tr><th>Connected for</th><td>%lu min %lu s</td></tr>",
                 IP2STR(&ip), MAC2STR(peer.client.mac), peer.client.rssi, pg->name,
                 (unsigned long)(up / 60), (unsigned long)(up % 60));
    } else {
        snprintf(pg->you, sizeof(pg->you), "<tr><th>Address</th><td>" IPSTR "</td></tr>",
                 IP2STR(&ip));
    }
    const lab_transport_t mode = transport(req, pg->client, sizeof(pg->client));
    escape(pg->client_html, sizeof(pg->client_html), pg->client);
    snprintf(pg->how, sizeof(pg->how), "<tr><th>Connection</th><td>%s%s%s</td></tr>",
             mode == LAB_MUTUAL_TLS ? "HTTPS with a client certificate: "
             : mode == LAB_TLS      ? "HTTPS"
                                    : "HTTP, not encrypted",
             pg->client_html, "");
    const int clients = ap_clients(pg->c, AP_MAX_CLIENTS);

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'none'; style-src 'unsafe-inline'; frame-ancestors 'none'");
    httpd_resp_sendstr_chunk(
        req, "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
             "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
             "<title>Lab network</title><style>"
             "body{font-family:system-ui,sans-serif;max-width:34em;margin:2em auto;padding:0 1em;"
             "background:#121418;color:#ebebeb;line-height:1.5}"
             "h1{font-size:1.4em}h2{font-size:1.1em;margin-top:1.5em}"
             "th{text-align:left;font-weight:normal;color:#a0a5aa;padding:.15em 1.2em .15em 0}"
             "p{color:#c8ccd0}</style></head><body><h1>You are on the lab network</h1>"
             "<h2>Your connection</h2><table>");
    httpd_resp_sendstr_chunk(req, pg->you);
    httpd_resp_sendstr_chunk(req, pg->how);
    snprintf(pg->net, sizeof(pg->net),
             "</table><h2>The network</h2><table>"
             "<tr><th>Name</th><td>%s</td></tr>"
             "<tr><th>Security</th><td>%s</td></tr>"
             "<tr><th></th><td>%s</td></tr>"
             "<tr><th>Channel</th><td>%d</td></tr>"
             "<tr><th>Clients</th><td>%d of %d</td></tr></table>",
             pg->ssid, p->label, p->detail, ap_channel(), clients, s.max_clients);
    httpd_resp_sendstr_chunk(req, pg->net);
    httpd_resp_sendstr_chunk(
        req, "<p>This network is closed: it has no Internet and no way to the network the "
             "board itself uses. You can ping 192.168.4.1 and open this page. "
             "<code>/me</code> gives the same data as plain text.</p>"
             "<h2>TLS</h2><p>The same page is at <code>https://192.168.4.1/</code>, and with "
             "mutual TLS at <code>https://192.168.4.1:8443/</code> (bring a client "
             "certificate from the lab CA). To trust the server, install the lab CA: "
             "<a href=\"http://192.168.4.1:8080/ca.pem\" style=\"color:#8cc8ff\">ca.pem</a>."
             "</p></body></html>");
    httpd_resp_sendstr_chunk(req, NULL);
    free(pg);
    return ESP_OK;
}

// GET /ca.pem: the lab CA, so a phone or a laptop can trust the HTTPS server.
static esp_err_t ca_handler(httpd_req_t *req)
{
    if (refuse(req)) {
        return ESP_OK;
    }
    httpd_resp_set_hdr(req, "X-Lab-Resource", "lab-ca");
    static char pem[4100];
    static SemaphoreHandle_t once;
    if (!once) {
        once = xSemaphoreCreateMutex();
    }
    xSemaphoreTake(once, portMAX_DELAY);
    if (!tls_ca_copy(pem, sizeof(pem))) {
        xSemaphoreGive(once);
        httpd_resp_set_status(req, "404 Not Found");
        httpd_resp_sendstr(req, "no lab CA on this board yet\n");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/x-x509-ca-cert");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"cores3-lab-ca.pem\"");
    httpd_resp_sendstr(req, pem);
    xSemaphoreGive(once);
    return ESP_OK;
}

void lab_register(httpd_handle_t server, lab_transport_t mode)
{
    void *ctx = (void *)(intptr_t)mode;
    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = page_handler, .user_ctx = ctx},
        {.uri = "/me", .method = HTTP_GET, .handler = me_handler, .user_ctx = ctx},
        {.uri = "/ca.pem", .method = HTTP_GET, .handler = ca_handler, .user_ctx = ctx},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(server, &uris[i]);
    }
}

esp_err_t lab_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = LAB_PORT;
    cfg.ctrl_port = 32770; // tr_ota's server has the default one
    cfg.max_open_sockets = 4;
    cfg.max_uri_handlers = 3;
    cfg.lru_purge_enable = true;
    cfg.stack_size = 6144;
    httpd_handle_t server;
    esp_err_t err = httpd_start(&server, &cfg);
    if (err != ESP_OK) {
        return err;
    }
    lab_register(server, LAB_HTTP);
    ESP_LOGI(TAG, "lab page on port %d", LAB_PORT);
    return ESP_OK;
}
