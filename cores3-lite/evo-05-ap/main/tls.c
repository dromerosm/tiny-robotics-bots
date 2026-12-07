// tls: HTTPS for the lab, with the lab's own CA (tls/make-certs.sh).
//
//   https://192.168.4.1/      port 443: the server proves who it is
//   https://192.168.4.1:8443/ mutual TLS: the client must show a
//                             certificate from the lab CA, and /me names it
//
// Both serve the same pages as the lab page on port 8080 (lab.c). The
// certificates live in NVS (namespace "tls": ca, cert, key), never in the
// firmware or the repo. They are sent from the home network with the update
// token: POST /tls?part=ca|cert|key with the PEM file as the body.
#include "tls.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_event.h"
#include "esp_tls.h"
#include "events.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lab.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "nvs.h"
#include "tr_ota.h"

static const char *TAG = "tls";

#define MAX_PEM 4096

typedef struct {
    char *pem; // with its final 0, as esp_https_server wants
    size_t len;
} pem_t;

static pem_t ca, cert, key;
static httpd_handle_t server_443, server_8443;
static SemaphoreHandle_t lock;       // peers
static SemaphoreHandle_t certs_lock; // ca, cert, key and the servers

static void tls_restart_task(void *arg);

// Each TLS connection by socket: its number (as in the event history) and,
// on 8443, the name in the client certificate.
#define N_PEERS 6
static struct {
    int fd;
    uint32_t conn;
    char cn[48];
} peers[N_PEERS];
static uint32_t conn_count;

static void load_part(const char *name, pem_t *out)
{
    free(out->pem);
    out->pem = NULL;
    out->len = 0;
    nvs_handle_t nvs;
    if (nvs_open("tls", NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    size_t len = 0;
    if (nvs_get_blob(nvs, name, NULL, &len) == ESP_OK && len > 1 && len <= MAX_PEM + 1) {
        out->pem = malloc(len);
        if (out->pem && nvs_get_blob(nvs, name, out->pem, &len) == ESP_OK) {
            out->pem[len - 1] = 0;
            out->len = len;
        } else {
            free(out->pem);
            out->pem = NULL;
        }
    }
    nvs_close(nvs);
}

// The CN of a certificate in a PEM text, for status lines.
static void subject_of(const pem_t *p, char *out, size_t size)
{
    snprintf(out, size, "(none)");
    if (!p->pem) {
        return;
    }
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    if (mbedtls_x509_crt_parse(&crt, (const unsigned char *)p->pem, p->len) == 0) {
        char dn[96];
        mbedtls_x509_dn_gets(dn, sizeof(dn), &crt.subject);
        snprintf(out, size, "%s, valid to %04d-%02d-%02d", dn, crt.valid_to.year, crt.valid_to.mon,
                 crt.valid_to.day);
    } else {
        snprintf(out, size, "(not a certificate)");
    }
    mbedtls_x509_crt_free(&crt);
}

// Both servers: record every handshake, good or failed, in the event history.
static void on_session(esp_https_server_user_cb_arg_t *arg)
{
    int fd = -1;
    if (esp_tls_get_conn_sockfd(arg->tls, &fd) != ESP_OK) {
        return;
    }
    const bool created = arg->user_cb_state == HTTPD_SSL_USER_CB_SESS_CREATE;
    const bool failed = arg->user_cb_state == HTTPD_SSL_USER_CB_SESS_ERROR;
    event_t e = {.kind = failed ? EV_TLS_FAIL : EV_TLS_OK};
    if (created || failed) {
        events_from_socket(fd, &e);
        if (created) {
            const mbedtls_ssl_context *ssl = esp_tls_get_ssl_context(arg->tls);
            const mbedtls_x509_crt *crt = ssl ? mbedtls_ssl_get_peer_cert(ssl) : NULL;
            if (crt) {
                // Only 8443 asks for a client certificate, and checks it.
                mbedtls_x509_dn_gets(e.detail, sizeof(e.detail), &crt->subject);
            }
        }
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < N_PEERS; i++) {
        if (peers[i].fd == fd) {
            peers[i].fd = -1;
        }
    }
    if (created || failed) {
        e.conn = ++conn_count;
    }
    for (int i = 0; created && i < N_PEERS; i++) {
        if (peers[i].fd < 0) {
            peers[i].fd = fd;
            peers[i].conn = e.conn;
            strlcpy(peers[i].cn, e.detail, sizeof(peers[i].cn));
            break;
        }
    }
    xSemaphoreGive(lock);
    if (created || failed) {
        events_add(&e);
    }
    if (e.detail[0]) {
        ESP_LOGI(TAG, "client certificate: %s", e.detail);
    }
}

// ESP-IDF reports the TLS library's error code in an event of its own.
static void on_https_error(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const esp_https_server_last_error_t *e = data;
    // esp-tls keeps the TLS library's code without its sign: -0x7480 comes as
    // 0x7480. Store it as the library defines it.
    const int code = e->esp_tls_error_code;
    events_tls_code(code > 0 ? -code : code);
}

uint32_t tls_conn(int fd)
{
    uint32_t conn = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < N_PEERS; i++) {
        if (peers[i].fd == fd) {
            conn = peers[i].conn;
        }
    }
    xSemaphoreGive(lock);
    return conn;
}

bool tls_client_name(int fd, char *out, size_t size)
{
    bool found = false;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < N_PEERS; i++) {
        if (peers[i].fd == fd && peers[i].cn[0]) {
            // "CN=sticks3" -> "sticks3"
            const char *cn = strncmp(peers[i].cn, "CN=", 3) == 0 ? peers[i].cn + 3 : peers[i].cn;
            strlcpy(out, cn, size);
            found = true;
        }
    }
    xSemaphoreGive(lock);
    return found;
}

bool tls_ca_copy(char *out, size_t size)
{
    xSemaphoreTake(certs_lock, portMAX_DELAY);
    const bool ok = ca.pem && ca.len <= size;
    if (ok) {
        memcpy(out, ca.pem, ca.len);
    }
    xSemaphoreGive(certs_lock);
    return ok;
}

static httpd_handle_t start_one(uint16_t port, uint16_t ctrl_port, bool mutual)
{
    httpd_ssl_config_t cfg = HTTPD_SSL_CONFIG_DEFAULT();
    cfg.port_secure = port;
    cfg.httpd.ctrl_port = ctrl_port;
    cfg.httpd.max_open_sockets = 3;
    cfg.httpd.stack_size = 12288;
    // The handshake runs in the server's only task, so a client that connects
    // and sends nothing holds every other client off until it times out
    // (about 14 s by default). Each read in it also waits recv_wait_timeout
    // (5 s by default) before the handshake timeout is checked. A lab client,
    // a few meters away, needs well under a second for both.
    cfg.tls_handshake_timeout_ms = 2000;
    cfg.httpd.recv_wait_timeout = 1;
    cfg.servercert = (const uint8_t *)cert.pem;
    cfg.servercert_len = cert.len;
    cfg.prvtkey_pem = (const uint8_t *)key.pem;
    cfg.prvtkey_len = key.len;
    cfg.user_cb = on_session;
    if (mutual) {
        cfg.cacert_pem = (const uint8_t *)ca.pem; // a client certificate is required
        cfg.cacert_len = ca.len;
    }
    httpd_handle_t server = NULL;
    const esp_err_t err = httpd_ssl_start(&server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "port %u: %s", port, esp_err_to_name(err));
        return NULL;
    }
    lab_register(server, mutual ? LAB_MUTUAL_TLS : LAB_TLS);
    ESP_LOGI(TAG, "HTTPS on port %u%s", port, mutual ? ", client certificate required" : "");
    return server;
}

static void stop_all(void)
{
    if (server_443) {
        httpd_ssl_stop(server_443);
        server_443 = NULL;
    }
    if (server_8443) {
        httpd_ssl_stop(server_8443);
        server_8443 = NULL;
    }
}

static void start_all(void)
{
    load_part("ca", &ca);
    load_part("cert", &cert);
    load_part("key", &key);
    if (!cert.pem || !key.pem) {
        ESP_LOGI(TAG, "no certificate yet: send one with POST /tls (tls/send-certs.sh)");
        return;
    }
    server_443 = start_one(443, 32771, false);
    if (ca.pem) {
        server_8443 = start_one(8443, 32772, true);
    }
}

esp_err_t tls_start(void)
{
    lock = xSemaphoreCreateMutex();
    certs_lock = xSemaphoreCreateMutex();
    for (int i = 0; i < N_PEERS; i++) {
        peers[i].fd = -1;
    }
    esp_event_handler_register(ESP_HTTPS_SERVER_EVENT, HTTPS_SERVER_EVENT_ERROR, on_https_error,
                               NULL);
    xSemaphoreTake(certs_lock, portMAX_DELAY);
    start_all();
    xSemaphoreGive(certs_lock);
    return ESP_OK;
}

// POST /tls?part=ca|cert|key (token): save one PEM part, then start the
// HTTPS servers again with it. POST /tls?part=all&delete=1 removes them all.
static esp_err_t tls_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char query[64], part[8] = "", del[4] = "";
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "part", part, sizeof(part));
        httpd_query_key_value(query, "delete", del, sizeof(del));
    }
    const bool all = strcmp(part, "all") == 0;
    if (!all && strcmp(part, "ca") && strcmp(part, "cert") && strcmp(part, "key")) {
        tr_ota_send_error(req, "400 Bad Request", "part: ca, cert or key\n");
        return ESP_OK;
    }
    nvs_handle_t nvs;
    if (nvs_open("tls", NVS_READWRITE, &nvs) != ESP_OK) {
        tr_ota_send_error(req, "500 Internal Server Error", "nvs\n");
        return ESP_OK;
    }
    esp_err_t err = ESP_OK;
    if (del[0] == '1') {
        err = all ? nvs_erase_all(nvs) : nvs_erase_key(nvs, part);
        err = err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
    } else if (all) {
        err = ESP_ERR_INVALID_ARG;
    } else {
        if (req->content_len < 20 || req->content_len > MAX_PEM) {
            nvs_close(nvs);
            tr_ota_send_error(req, "400 Bad Request", "body: one PEM file, up to 4 KB\n");
            return ESP_OK;
        }
        char *body = malloc(req->content_len + 1);
        size_t got = 0;
        while (body && got < req->content_len) {
            const int n = httpd_req_recv(req, body + got, req->content_len - got);
            if (n <= 0) {
                break;
            }
            got += n;
        }
        if (!body || got != req->content_len || strncmp(body, "-----BEGIN ", 11) != 0) {
            free(body);
            nvs_close(nvs);
            tr_ota_send_error(req, "400 Bad Request", "body: one PEM file\n");
            return ESP_OK;
        }
        body[got] = 0;
        err = nvs_set_blob(nvs, part, body, got + 1);
        memset(body, 0, got); // a private key should not stay in the heap
        free(body);
    }
    err = err ?: nvs_commit(nvs);
    nvs_close(nvs);
    if (err != ESP_OK) {
        tr_ota_send_error(req, "500 Internal Server Error", "could not save\n");
        return ESP_OK;
    }
    httpd_resp_sendstr(req, "saved\n");
    // Start the HTTPS servers again from another task: this one is tr_ota's.
    xTaskCreate(tls_restart_task, "tls_restart", 4096, NULL, 4, NULL);
    return ESP_OK;
}

static void tls_restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(200));
    xSemaphoreTake(certs_lock, portMAX_DELAY);
    stop_all();
    start_all();
    xSemaphoreGive(certs_lock);
    vTaskDelete(NULL);
}

// GET /tls: what is saved, never the key.
static esp_err_t tls_get(httpd_req_t *req)
{
    char line[160], text[600];
    int n = 0;
    xSemaphoreTake(certs_lock, portMAX_DELAY);
    subject_of(&ca, line, sizeof(line));
    n += snprintf(text + n, sizeof(text) - n, "ca: %s\n", line);
    subject_of(&cert, line, sizeof(line));
    n += snprintf(text + n, sizeof(text) - n, "cert: %s\n", line);
    n += snprintf(text + n, sizeof(text) - n, "key: %s\n", key.pem ? "saved" : "(none)");
    snprintf(text + n, sizeof(text) - n, "https 443: %s\nmutual tls 8443: %s\n",
             server_443 ? "on" : "off", server_8443 ? "on" : "off");
    xSemaphoreGive(certs_lock);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_sendstr(req, text);
    return ESP_OK;
}

esp_err_t tls_web_start(void)
{
    static const httpd_uri_t uris[] = {
        {.uri = "/tls", .method = HTTP_GET, .handler = tls_get},
        {.uri = "/tls", .method = HTTP_POST, .handler = tls_post},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        esp_err_t err = tr_ota_add_uri(&uris[i]);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}
