// libFuzzer target for evo-07-kitchen's h2core.c: any bytes as what the server sends, for two
// requests on one connection, each a GET or a POST.
// Byte 0: bits 0 and 1: before request 1 (2), nothing has come yet; bits 2 to 4: the size of the
//         reads; bit 5: at the end, silence and not a closed connection; bit 6: every second look
//         without a wait finds nothing, so that DATA goes out between two frames of the server.
// Byte 1: bits 0 to 2: the room for the body; bit 3: 20,000 zeros after the input, so that a frame
//         can be long enough to move the windows; bits 4 and 5: request 1 (2) is a POST; bits 6
//         and 7: the length of its body.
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
    bool quiet, stall, slow, held;
    int64_t clock;
    int writes;
    // What the client sent: the frame under way, and the request.
    int frame_left;
    bool ended, reset;
    const uint8_t *body;
    int got;
    uint32_t stream;
    // The windows, counted here a second time, from what the client has read.
    size_t counted;
    int64_t first, conn, win;
} server_t;

static uint32_t f_32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

// Up to the last whole frame that the client has read.
static void count_windows(server_t *s)
{
    while (s->counted + 9 <= s->at) {
        const uint8_t *p = s->data + s->counted;
        const size_t n = f_32(p) >> 8;
        if (n > s->at - s->counted - 9)
            break;
        if (p[3] == SETTINGS && !(p[4] & ACK)) {
            for (size_t i = 9; i + 6 <= n + 9; i += 6) {
                if (p[i] == 0 && p[i + 1] == 4) {
                    s->win += (int64_t)f_32(p + i + 2) - s->first;
                    s->first = f_32(p + i + 2);
                }
            }
        } else if (p[3] == WINDOW_UPDATE && n == 4) {
            const uint32_t stream = f_32(p + 5) & 0x7fffffff;
            if (stream == 0)
                s->conn += f_32(p + 9) & 0x7fffffff;
            else if (stream == s->stream)
                s->win += f_32(p + 9) & 0x7fffffff;
        }
        s->counted += 9 + n;
    }
}

static int f_read(void *io, uint8_t *buf, int max, int timeout_ms)
{
    server_t *s = io;
    MUST(max > 0 && timeout_ms >= 0);
    if (timeout_ms == 0 && s->slow)
        s->held = !s->held;
    if (timeout_ms == 0 && (s->quiet || s->held))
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

// Each write is one or more whole frames, and no longer than the frame buffer. Only DATA comes in
// two: its header, then all of its bytes.
static int f_write(void *io, const uint8_t *buf, int n)
{
    server_t *s = io;
    if (s->frame_left) {
        MUST(n == s->frame_left && !memcmp(buf, s->body + s->got, (size_t)n));
        s->got += n;
        s->frame_left = 0;
        return 0;
    }
    MUST(n > 0 && n <= H2CORE_BUF);
    count_windows(s);
    int at = s->writes++ ? 0 : 24; // the first one starts with the preface
    while (at < n) {
        MUST(n - at >= 9);
        MUST(buf[at + 3] <= WINDOW_UPDATE && !(buf[at + 5] & 0x80));
        const uint8_t type = buf[at + 3];
        const int size = (int)(f_32(buf + at) >> 8);
        const uint32_t stream = f_32(buf + at + 5);
        if (type == HEADERS) {
            MUST(stream == (s->stream ? s->stream + 2 : 1));
            s->stream = stream;
            s->win = s->first;
            s->got = 0;
            s->ended = buf[at + 4] & END_STREAM;
            s->reset = false;
        } else if (stream != 0) {
            MUST(stream == s->stream && !s->reset);
            s->reset = type == RST_STREAM;
        }
        if (type == DATA) {
            MUST(n == 9 && s->body && !s->ended && size > 0 && size <= 16384);
            s->conn -= size;
            s->win -= size;
            MUST(s->conn >= 0 && s->win >= 0);
            s->ended = buf[at + 4] & END_STREAM;
            s->frame_left = size;
            return 0;
        }
        at += 9 + size;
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
    static const int lengths[4] = {0, 300, 9000, 91000};
    static uint8_t in[2048 + FILLER], pattern[91000];
    static char out[16384 + GUARD];
    if (size < 2 || size > 2048)
        return 0;
    const uint8_t a = data[0], b = data[1];
    const int body_len = lengths[b >> 6];
    if (!pattern[1]) {
        for (int i = 0; i < (int)sizeof(pattern); i++)
            pattern[i] = (uint8_t)(i * 31 + i / 253);
    }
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
    // Its end is the end of the heap block too.
    uint8_t *body = malloc(body_len ? (size_t)body_len : 1);
    MUST(body);
    memcpy(body, pattern, (size_t)body_len);
    server_t s = {.data = stream,
                  .n = n,
                  .chunk = chunks[a >> 2 & 7],
                  .stall = a & 0x20,
                  .slow = a & 0x40,
                  .first = 65535,
                  .conn = 65535};
    const h2_io_t io = {f_read, f_write, f_now, &s};
    MUST(h2core_start(c, &io, "h.example"));
    const int cap = caps[b & 7];
    for (int i = 0; i < 2; i++) {
        memset(out + cap, 0xa5, GUARD);
        s.quiet = a >> i & 1;
        s.held = false;
        const bool posts = b >> (4 + i) & 1;
        s.body = posts ? body : NULL;
        const bool dead = c->dead;
        const int writes = s.writes;
        const int64_t start = s.clock;
        int len = -99;
        const int r = posts ? h2core_post(c, "/path", "x-token", "secret", "a/b", body, body_len,
                                          out, cap, 15000, &len)
                            : h2core_get(c, "/path", "x-token", "secret", out, cap, 15000, &len);
        MUST(r == -1 || r == -2 || (r >= 100 && r <= 999));
        MUST(len >= 0 && len <= cap && (r != -1 || len == 0));
        MUST(!dead || (r == -1 && s.writes == writes));
        MUST(r != -1 || c->dead);
        MUST(s.clock - start <= 15000);
        MUST(c->conn_window >= 0 && (c->dead || c->conn_window <= WINDOW_MAX));
        if (!c->dead) {
            // Our side of the stream is closed, in one way or the other.
            MUST(s.frame_left == 0 && (s.ended || s.reset));
            MUST(!s.ended || !posts || s.got == body_len);
        }
        MUST(c->conn_owed >= 0 && (c->dead || c->conn_owed < WINDOW_CHUNK));
        for (int k = 0; k < GUARD; k++)
            MUST((uint8_t)out[cap + k] == 0xa5);
    }
    free(c);
    free(body);
    free(stream);
    return 0;
}
