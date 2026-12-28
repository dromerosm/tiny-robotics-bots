// h2: a small HTTP/2 client for GET and POST requests over TLS (h2.c).
//
// The Worker's zone challenges every HTTP/1.1 request that is not from a
// known bot, and esp_http_client only speaks HTTP/1.1. This one speaks just
// enough HTTP/2 (h2core.c) over esp-tls, one request at a time on one
// connection, which can stay open between requests.
#pragma once

#include <stdint.h>

typedef struct h2 h2_t;

// Connects to `host` (a name, port 443) and starts HTTP/2. NULL if it fails.
h2_t *h2_open(const char *host, int timeout_ms);

// GET `path` with one extra header (its name in lower case; NULL for none).
// The body goes to out, at most cap bytes. Returns the HTTP status, -1 with
// no whole answer (the connection is then of no use: close it), -2 when the
// body is longer than cap.
int h2_get(h2_t *c, const char *path, const char *header, const char *value, char *out, int cap,
           int timeout_ms, int *len);

// POST `path` with a body of body_len bytes of type `type` ("application/octet-stream"),
// and one extra header as in h2_get. The answer's body goes to out, at most cap bytes.
// Returns as h2_get: the HTTP status, -1 with no whole answer (close the connection),
// -2 when the answer's body is longer than cap. The status can come before the
// whole body was sent (401, 413). At most 1 MB; the body is read where it is.
int h2_post(h2_t *c, const char *path, const char *header, const char *value, const char *type,
            const uint8_t *body, int body_len, char *out, int cap, int timeout_ms, int *len);

void h2_close(h2_t *c);
