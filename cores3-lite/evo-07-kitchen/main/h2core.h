// h2core: the HTTP/2 of h2.c, with no socket and no ESP-IDF in it.
//
// Only what a small client of GET and POST needs (RFC 9113, and of HPACK, RFC
// 7541, only the way to the status): one request at a time, no push, no
// priorities, and a header table of size 0, so nothing is kept from one
// answer to the next.
// It reads and writes through the h2_io_t the caller gives. It allocates
// nothing: all its state is one h2core_t.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    // Reads up to max bytes. Returns how many (1..max), 0 if nothing came
    // within timeout_ms, <0 if the connection is closed or broken.
    int (*read)(void *io, uint8_t *buf, int max, int timeout_ms);
    // Writes all n bytes. Returns 0, or <0 if the connection broke.
    int (*write)(void *io, const uint8_t *buf, int n);
    int64_t (*now_ms)(void *io);
    void *io;
} h2_io_t;

#define H2CORE_BUF      1024      // a request's headers, or the first part of a header block
#define H2CORE_BODY_MAX (1 << 20) // the longest body to send: far more than any of ours

typedef struct {
    h2_io_t io;
    char host[64];
    int64_t until; // when what is under way must have ended, in ms
    // How many bytes of DATA the server still takes from us (RFC 9113, 6.9).
    // At most 2^31 - 1. The stream's can be below zero. In 64 bits, so that no
    // sum with a number of the server overflows.
    int64_t conn_window, stream_window;
    // The connection.
    uint32_t next_stream;
    int conn_owed;         // DATA bytes read and not yet given back to the server's window
    uint32_t first_window; // the stream_window of a new stream: the server's setting
    // The request under way.
    uint32_t stream; // 0: none
    char *out;
    int cap, len;
    int status;      // 0: no final header block yet
    int stream_owed; // as conn_owed, for the stream's window
    int unsent;      // bytes of the body still to send. 0: our side of the stream is closed
    bool done, too_long;
    bool dead;   // the connection is of no use any more
    bool goaway; // the server takes no new requests
    // The last member, and with no gap after it on a computer: so the
    // sanitizers see a write or a read past its end.
    uint8_t buf[H2CORE_BUF];
} h2core_t;

// Starts HTTP/2 on a new connection to `host`. False if the name is too long
// or the connection broke.
bool h2core_start(h2core_t *c, const h2_io_t *io, const char *host);

// The same as h2_get in h2.h. After a -1 the connection is dead and each new
// call returns -1 at once, except when the request itself was too long to
// send: then nothing was sent. After a -2 the connection can still be used,
// unless it broke on the way.
int h2core_get(h2core_t *c, const char *path, const char *header, const char *value, char *out,
               int cap, int timeout_ms, int *len);

// The same as h2_post in h2.h, and -1 and -2 as in h2core_get. Also -1, with
// nothing sent and the connection as it was, for a body without its bytes or
// its type, or longer than H2CORE_BODY_MAX. The body is not copied.
int h2core_post(h2core_t *c, const char *path, const char *header, const char *value,
                const char *type, const uint8_t *body, int body_len, char *out, int cap,
                int timeout_ms, int *len);
