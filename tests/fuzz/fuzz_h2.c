// libFuzzer target for evo-07-kitchen's h2core.c: any bytes as what the server sends, for two
// requests on one connection.
// Byte 0: bits 0 and 1: before request 1 (2), nothing has come yet; bits 2 to 4: the size of the
//         reads; bit 5: at the end, silence and not a closed connection.
// Byte 1: bits 0 to 2: the room for the body; bit 3: 20,000 zeros after the input, so that a frame
//         can be long enough to move the windows.
// Everything after them is the stream. test_h2 <dir> writes the first corpus.
#include <stdio.h>
#include <stdlib.h>
#include "../../cores3-lite/evo-07-kitchen/main/h2core.c"

#define GUARD  64
#define FILLER 20000
#define MUST(c)                                                                                    \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            fprintf(stderr, "broken: %s (line %d)\n", #c, __LINE__);                               \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

typedef struct {
    const uint8_t *data;
    size_t n, at;
    int chunk;
    bool quiet, stall;
    int64_t clock;
    int writes;
} server_t;

static int f_read(void *io, uint8_t *buf, int max, int timeout_ms)
{
    server_t *s = io;
    MUST(max > 0 && timeout_ms >= 0);
    if (timeout_ms == 0 && s->quiet)
        return 0;
    size_t n = s->n - s->at;
    if (n == 0) {
        s->clock += timeout_ms;
        return s->stall ? 0 : -1;
    }
    n = n < (size_t)max ? n : (size_t)max;
    n = n < (size_t)s->chunk ? n : (size_t)s->chunk;
    memcpy(buf, s->data + s->at, n);
    s->at += n;
    return (int)n;
}

// Each write is one or more whole frames, and no longer than the frame buffer.
static int f_write(void *io, const uint8_t *buf, int n)
{
    server_t *s = io;
    MUST(n > 0 && n <= H2CORE_BUF);
    int at = s->writes++ ? 0 : 24; // the first one starts with the preface
    while (at < n) {
        MUST(n - at >= 9);
        MUST(buf[at + 3] <= WINDOW_UPDATE && !(buf[at + 5] & 0x80));
        at += 9 + (buf[at] << 16 | buf[at + 1] << 8 | buf[at + 2]);
    }
    MUST(at == n);
    return 0;
}

static int64_t f_now(void *io)
{
    return ((server_t *)io)->clock;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const int chunks[8] = {1, 2, 3, 5, 8, 9, 64, 1 << 20};
    static const int caps[8] = {0, 1, 2, 9, 100, 1000, 4096, 16384};
    static uint8_t in[2048 + FILLER];
    static char out[16384 + GUARD];
    if (size < 2 || size > 2048)
        return 0;
    const uint8_t a = data[0], b = data[1];
    size_t n = size - 2;
    memcpy(in, data + 2, n);
    if (b & 8) {
        memset(in + n, 0, FILLER);
        n += FILLER;
    }
    // On the heap and as long as it is, so that AddressSanitizer sees its ends.
    uint8_t *stream = malloc(n ? n : 1);
    h2core_t *c = malloc(sizeof(*c));
    MUST(stream && c);
    memcpy(stream, in, n);
    server_t s = {.data = stream, .n = n, .chunk = chunks[a >> 2 & 7], .stall = a & 0x20};
    const h2_io_t io = {f_read, f_write, f_now, &s};
    MUST(h2core_start(c, &io, "h.example"));
    const int cap = caps[b & 7];
    for (int i = 0; i < 2; i++) {
        memset(out + cap, 0xa5, GUARD);
        s.quiet = a >> i & 1;
        const bool dead = c->dead;
        const int writes = s.writes;
        const int64_t start = s.clock;
        int len = -99;
        const int r = h2core_get(c, "/path", "x-token", "secret", out, cap, 15000, &len);
        MUST(r == -1 || r == -2 || (r >= 100 && r <= 999));
        MUST(len >= 0 && len <= cap && (r != -1 || len == 0));
        MUST(!dead || (r == -1 && s.writes == writes));
        MUST(r != -1 || c->dead);
        MUST(s.clock - start <= 15000);
        MUST(c->conn_owed >= 0 && (c->dead || c->conn_owed < WINDOW_CHUNK));
        for (int k = 0; k < GUARD; k++)
            MUST((uint8_t)out[cap + k] == 0xa5);
    }
    free(c);
    free(stream);
    return 0;
}
