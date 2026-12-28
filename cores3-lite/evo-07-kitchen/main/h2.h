// h2: a small HTTP/2 client for GET requests over TLS (h2.c).
//
// The Worker's zone challenges every HTTP/1.1 request that is not from a
// known bot, and esp_http_client only speaks HTTP/1.1. This one speaks just
// enough HTTP/2 (h2core.c) over esp-tls, one request at a time on one
// connection, which can stay open between requests.
#pragma once

typedef struct h2 h2_t;

// Connects to `host` (a name, port 443) and starts HTTP/2. NULL if it fails.
h2_t *h2_open(const char *host, int timeout_ms);

// GET `path` with one extra header (its name in lower case; NULL for none).
// The body goes to out, at most cap bytes. Returns the HTTP status, -1 with
// no whole answer (the connection is then of no use: close it), -2 when the
// body is longer than cap.
int h2_get(h2_t *c, const char *path, const char *header, const char *value, char *out, int cap,
           int timeout_ms, int *len);

void h2_close(h2_t *c);
