// h2: see h2.h.
//
// All of HTTP/2 is in h2core.c, which can be tested on a computer. Here is
// only the TLS connection under it: open, read with a timeout, write, close.
#include "h2.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "h2core.h"

static const char *TAG = "h2";

#define WRITE_MS 5000 // the longest wait to send one frame: ours are at most 4 KB

struct h2 {
    esp_tls_t *tls;
    h2core_t core;
};

static int64_t now_ms(void *io)
{
    (void)io;
    return esp_timer_get_time() / 1000;
}

static int tls_read(void *io, uint8_t *buf, int max, int timeout_ms)
{
    h2_t *c = io;
    // What TLS has already decoded does not show on the socket.
    if (esp_tls_get_bytes_avail(c->tls) <= 0) {
        int fd = -1;
        if (esp_tls_get_conn_sockfd(c->tls, &fd) != ESP_OK || fd < 0) {
            return -1;
        }
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        struct timeval tv = {.tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000};
        const int r = select(fd + 1, &set, NULL, NULL, &tv);
        if (r <= 0) {
            return r < 0 ? -1 : 0;
        }
    }
    const ssize_t n = esp_tls_conn_read(c->tls, buf, (size_t)max);
    if (n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE) {
        return 0; // part of a TLS record: the rest comes
    }
    return n > 0 ? (int)n : -1; // 0: closed
}

static int tls_write(void *io, const uint8_t *buf, int n)
{
    h2_t *c = io;
    int64_t until = now_ms(NULL) + WRITE_MS;
    // Nor past the deadline of the request. It is 0 while h2core_start says hello.
    if (c->core.until > 0 && c->core.until < until) {
        until = c->core.until;
    }
    for (int at = 0; at < n;) {
        const ssize_t w = esp_tls_conn_write(c->tls, buf + at, (size_t)(n - at));
        if (w > 0) {
            at += (int)w;
        } else if ((w == ESP_TLS_ERR_SSL_WANT_READ || w == ESP_TLS_ERR_SSL_WANT_WRITE) &&
                   now_ms(NULL) < until) {
            vTaskDelay(pdMS_TO_TICKS(10));
        } else {
            return -1;
        }
    }
    return 0;
}

h2_t *h2_open(const char *host, int timeout_ms)
{
    h2_t *c = calloc(1, sizeof(*c));
    if (!c) {
        return NULL;
    }
    static const char *alpn[] = {"h2", NULL};
    const esp_tls_cfg_t cfg = {
        .alpn_protos = alpn,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = timeout_ms,
    };
    c->tls = esp_tls_init();
    if (!c->tls || esp_tls_conn_new_sync(host, (int)strlen(host), 443, &cfg, c->tls) != 1) {
        ESP_LOGW(TAG, "no TLS connection to %s", host);
        h2_close(c);
        return NULL;
    }
    // From here on no read may block: a peer that sends part of a TLS record
    // and stops would hold esp_tls_conn_read past every deadline of h2core.
    // With this, such a read comes back as "want read" and tls_read waits in
    // select(), where the timeout is.
    int fd = -1;
    if (esp_tls_get_conn_sockfd(c->tls, &fd) != ESP_OK || fd < 0 ||
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK) < 0) {
        ESP_LOGW(TAG, "socket setup failed");
        h2_close(c);
        return NULL;
    }
    // A server that did not take "h2" answers our preface with something
    // else, and the first request fails: no need to look at the ALPN result.
    const h2_io_t io = {.read = tls_read, .write = tls_write, .now_ms = now_ms, .io = c};
    if (!h2core_start(&c->core, &io, host)) {
        ESP_LOGW(TAG, "HTTP/2 did not start");
        h2_close(c);
        return NULL;
    }
    return c;
}

int h2_get(h2_t *c, const char *path, const char *header, const char *value, char *out, int cap,
           int timeout_ms, int *len)
{
    return h2core_get(&c->core, path, header, value, out, cap, timeout_ms, len);
}

int h2_post(h2_t *c, const char *path, const char *header, const char *value, const char *type,
            const uint8_t *body, int body_len, char *out, int cap, int timeout_ms, int *len)
{
    return h2core_post(&c->core, path, header, value, type, body, body_len, out, cap, timeout_ms,
                       len);
}

void h2_close(h2_t *c)
{
    if (!c) {
        return;
    }
    // No GOAWAY: we have no request under way, and closing TLS says the same.
    if (c->tls) {
        esp_tls_conn_destroy(c->tls);
    }
    free(c);
}
