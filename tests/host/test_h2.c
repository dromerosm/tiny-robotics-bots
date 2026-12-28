// Host tests for cores3-lite/evo-07-kitchen's h2core.c: the HTTP/2 client,
// against scripted servers.
//   test_h2 [dir]   with a folder: also writes the servers' bytes there, as
//                   the first corpus of tests/fuzz/fuzz_h2.c
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../cores3-lite/evo-07-kitchen/main/h2core.h"

static int failures;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                    \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

enum { DATA, HEADERS, PRIORITY, RST, SETTINGS, PUSH, PING, GOAWAY, WINDOW, CONT };

#define BODY  153600 // a photo
#define HELLO 45     // the preface and our SETTINGS

// ---- the server ----

static struct {
    uint8_t in[400000]; // what it sends
    int n, at;
    int open;   // what it has sent so far. All of it once a request comes
    int chunk;  // the most bytes in one read
    bool stall; // after the last byte: silence, not the end of the connection
    int64_t clock;
    int step; // ms that each read takes
    long reads;
    bool deaf;            // writes fail
    uint8_t sent[200000]; // what the client wrote
    int n_sent, biggest;
    // For the bodies it receives.
    struct {
        int after, at;
    } gate[80]; // see gate()
    int gates;
    bool slow, held;     // slow: every second look without a wait finds nothing
    int write_ms;        // ms that each write takes
    int deaf_after;      // not 0: from this many bytes on, writes fail
    const uint8_t *body; // what must come
    unsigned stream;     // of the last request
    int parsed;          // how much of sent was looked at
    int got, parts, longest;
    bool ended, reset;
    // The windows, counted here a second time, from what the client has read.
    int counted;
    int64_t first, conn, win;
} f;

static const char *seed_dir;
static int seeds;

static int fake_read(void *io, uint8_t *buf, int max, int timeout_ms)
{
    (void)io;
    if (++f.reads > 3000000) {
        printf("FAIL: the client never ends\n");
        exit(1);
    }
    f.clock += f.step;
    if (timeout_ms == 0 && f.slow) {
        f.held = !f.held;
        if (f.held) {
            return 0;
        }
    }
    if (max <= 0 || timeout_ms < 0) {
        printf("FAIL: a read of %d bytes in %d ms\n", max, timeout_ms);
        exit(1);
    }
    int n = f.open - f.at;
    if (n == 0) {
        if (f.at == f.n && !f.stall) {
            return -1;
        }
        f.clock += timeout_ms;
        return 0;
    }
    n = n < max ? n : max;
    n = n < f.chunk ? n : f.chunk;
    memcpy(buf, f.in + f.at, (size_t)n);
    f.at += n;
    return n;
}

static unsigned be32(const uint8_t *p)
{
    return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3];
}

// Counts the windows, up to the last whole frame that the client has read.
static void count_windows(void)
{
    while (f.counted + 9 <= f.at) {
        const uint8_t *p = f.in + f.counted;
        const int n = p[0] << 16 | p[1] << 8 | p[2];
        if (n > f.at - f.counted - 9) {
            break;
        }
        if (p[3] == SETTINGS && !(p[4] & 1)) {
            for (int i = 0; i + 6 <= n; i += 6) {
                if (p[9 + i] == 0 && p[10 + i] == 4) {
                    f.win += (int64_t)be32(p + 11 + i) - f.first;
                    f.first = be32(p + 11 + i);
                }
            }
        } else if (p[3] == WINDOW && n == 4) {
            const unsigned stream = be32(p + 5) & 0x7fffffff;
            if (stream == 0) {
                f.conn += be32(p + 9) & 0x7fffffff;
            } else if (stream == f.stream) {
                f.win += be32(p + 9) & 0x7fffffff;
            }
        }
        f.counted += 9 + n;
    }
}

// Looks at each whole frame that the client wrote.
static void look(void)
{
    if (f.parsed == 0) {
        f.parsed = 24;
        f.first = f.conn = 65535;
    }
    count_windows();
    bool more = false;
    while (f.parsed + 9 <= f.n_sent) {
        const uint8_t *p = f.sent + f.parsed;
        const int n = p[0] << 16 | p[1] << 8 | p[2];
        if (n > f.n_sent - f.parsed - 9) {
            break;
        }
        f.parsed += 9 + n;
        more = more || p[3] == HEADERS || p[3] == DATA;
        const unsigned stream = be32(p + 5);
        if (stream && stream == f.stream) {
            CHECK(p[3] != HEADERS && !f.reset); // nothing follows a RST_STREAM
            CHECK(!f.ended || p[3] == WINDOW || p[3] == RST);
        }
        if (p[3] == HEADERS) {
            CHECK(stream % 2 && (f.stream == 0 || stream == f.stream + 2));
            f.stream = stream;
            f.win = f.first;
            f.got = f.parts = f.longest = 0;
            f.ended = p[4] & 1;
            f.reset = false;
        } else if (p[3] == RST) {
            f.reset = true;
        } else if (p[3] == DATA) {
            CHECK(stream == f.stream && n > 0 && n <= 16384 && !(p[4] & ~1));
            CHECK(f.body && !memcmp(p + 9, f.body + f.got, (size_t)n));
            f.conn -= n;
            f.win -= n;
            CHECK(f.conn >= 0 && f.win >= 0);
            f.got += n;
            f.parts++;
            f.longest = n > f.longest ? n : f.longest;
            f.ended = p[4] & 1;
        }
    }
    if (more) { // of the request: the server may have more to say
        int i = 0;
        while (i < f.gates && f.gate[i].after <= f.got) {
            i++;
        }
        const int open = i < f.gates ? f.gate[i].at : f.n;
        f.open = open > f.open ? open : f.open;
    }
}

static int fake_write(void *io, const uint8_t *buf, int n)
{
    (void)io;
    f.clock += f.write_ms;
    if (f.deaf || (f.deaf_after && f.n_sent + n > f.deaf_after)) {
        return -1;
    }
    if (f.n_sent + n > (int)sizeof(f.sent)) {
        printf("FAIL: the client writes too much\n");
        exit(1);
    }
    memcpy(f.sent + f.n_sent, buf, (size_t)n);
    f.n_sent += n;
    f.biggest = n > f.biggest ? n : f.biggest;
    look();
    return 0;
}

static int64_t fake_now(void *io)
{
    (void)io;
    return f.clock;
}

static h2core_t *core;
_Static_assert(offsetof(h2core_t, buf) + H2CORE_BUF == sizeof(h2core_t), "buf ends the struct");

// A new server with nothing to say, and a client that said hello to it.
static void begin(void)
{
    memset(&f, 0, sizeof(f));
    f.chunk = 1 << 20;
    f.clock = 1000;
    free(core);
    core = malloc(sizeof(*core)); // on the heap: the sanitizer sees its end
    const h2_io_t io = {fake_read, fake_write, fake_now, NULL};
    CHECK(h2core_start(core, &io, "h.example"));
}

static void raw(const void *p, int n)
{
    if (f.n + n > (int)sizeof(f.in)) {
        printf("FAIL: the test's script is too long\n");
        exit(1);
    }
    memcpy(f.in + f.n, p, (size_t)n);
    f.n += n;
}

static void head(int len, int type, int flags, unsigned stream)
{
    const uint8_t h[9] = {(uint8_t)(len >> 16),    (uint8_t)(len >> 8),    (uint8_t)len,
                          (uint8_t)type,           (uint8_t)flags,         (uint8_t)(stream >> 24),
                          (uint8_t)(stream >> 16), (uint8_t)(stream >> 8), (uint8_t)stream};
    raw(h, 9);
}

static void frame(int type, int flags, unsigned stream, const void *p, int n)
{
    head(n, type, flags, stream);
    raw(p, n);
}
#define FRAME(type, flags, stream, s) frame(type, flags, stream, s, (int)sizeof(s) - 1)

// What the script says from here on, the server says only when it has got
// `after` bytes of the body.
static void gate(int after)
{
    if (f.gates == (int)(sizeof(f.gate) / sizeof(f.gate[0]))) {
        printf("FAIL: too many gates\n");
        exit(1);
    }
    f.gate[f.gates].after = after;
    f.gate[f.gates++].at = f.n;
}

// The script as a fuzzer input: see fuzz_h2.c for the first two bytes. n is
// the length of the body, -1 for a GET.
static void seed(int cap, int n)
{
    if (!seed_dir || f.n > 2046) {
        return;
    }
    static const int caps[8] = {0, 1, 2, 9, 100, 1000, 4096, 16384};
    int k = 0;
    while (k < 7 && caps[k] < cap) {
        k++;
    }
    char name[300];
    snprintf(name, sizeof(name), "%s/seed_%03d", seed_dir, seeds++);
    FILE *o = fopen(name, "wb");
    if (!o) {
        printf("FAIL: cannot write %s\n", name);
        exit(1);
    }
    if (n < 0) {
        fputc((f.open ? 2 : 3) | 7 << 2, o);
        fputc(k, o);
    } else {
        fputc((f.open ? 2 : 3) | 7 << 2 | 0x40, o);
        fputc(k | 0x10 | (n == 0 ? 0 : n <= 300 ? 1 : n <= 9000 ? 2 : 3) << 6, o);
    }
    fwrite(f.in, 1, (size_t)f.n, o);
    fclose(o);
}

static char *out; // exactly cap bytes: the sanitizer sees the next one
static int len;

static int get(int cap)
{
    seed(cap, -1);
    free(out);
    out = malloc(cap ? (size_t)cap : 1);
    len = -99;
    return h2core_get(core, "/p", "x-t", "s", out, cap, 5000, &len);
}

static uint8_t big[H2CORE_BODY_MAX]; // a body to send

// The body is on the heap too, and exactly as long as it says.
static int post(int n, int cap)
{
    seed(cap, n);
    uint8_t *body = malloc(n ? (size_t)n : 1);
    memcpy(body, big, (size_t)n);
    free(out);
    out = malloc(cap ? (size_t)cap : 1);
    len = -99;
    f.body = body;
    const int r =
        h2core_post(core, "/p", "x-t", "s", "t/x", n ? body : NULL, n, out, cap, 5000, &len);
    f.body = NULL;
    f.gates = 0;
    free(body);
    return r;
}

static bool body_is(const char *s)
{
    return len == (int)strlen(s) && !memcmp(out, s, (size_t)len);
}

// How many frames of a type the client sent, and the last one of them.
static const uint8_t *last;
static int count(int type)
{
    int n = 0;
    last = NULL;
    int at = 24;
    while (at + 9 <= f.n_sent) {
        const uint8_t *p = f.sent + at;
        if (p[3] == type) {
            n++;
            last = p;
        }
        at += 9 + (p[0] << 16 | p[1] << 8 | p[2]);
    }
    CHECK(at == f.n_sent); // whole frames, nothing between them
    return n;
}

// ---- the tests ----

static void test_bytes(void)
{
    begin();
    static const uint8_t hello[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n"
                                   "\x00\x00\x0c\x04\x00\x00\x00\x00\x00"
                                   "\x00\x01\x00\x00\x00\x00\x00\x02\x00\x00\x00\x00";
    CHECK(sizeof(hello) - 1 == HELLO);
    CHECK(f.n_sent == HELLO && !memcmp(f.sent, hello, HELLO));

    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(get(10) == 200 && len == 0);
    static const uint8_t request[] = "\x00\x00\x2c\x01\x05\x00\x00\x00\x01"
                                     "\x20\x82\x87"
                                     "\x01\x09h.example"
                                     "\x04\x02/p"
                                     "\x0f\x2b\x10kitchen-magnet/1"
                                     "\x10\x03x-t\x01s";
    CHECK(f.n_sent == HELLO + (int)sizeof(request) - 1);
    CHECK(!memcmp(f.sent + HELLO, request, sizeof(request) - 1));

    // No extra header; a value longer than 126 needs a longer length.
    char value[400];
    memset(value, 'v', 300);
    value[300] = 0;
    begin();
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(h2core_get(core, "/p", NULL, NULL, out, 0, 5000, &len) == 200);
    CHECK(f.n_sent == HELLO + (int)sizeof(request) - 1 - 7);
    begin();
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(h2core_get(core, "/p", "x-t", value, out, 0, 5000, &len) == 200);
    static const uint8_t tail[] = "\x10\x03x-t\x7f\xad\x01vv"; // 300 = 127 + 45 + 1 * 128
    CHECK(!memcmp(f.sent + HELLO + 9 + 37, tail, sizeof(tail) - 1));
    CHECK(count(HEADERS) == 1 && f.n_sent == HELLO + 9 + 37 + 5 + 3 + 300);

    // A request that does not fit is not sent, and the connection lives.
    static char path[3000];
    for (int n = 900; n < 2990; n++) {
        memset(path, 'a', (size_t)n);
        path[n] = 0;
        begin();
        f.stall = true;
        const int r = h2core_get(core, path, "x-t", "s", out, 0, 5000, &len);
        CHECK(r == -1 && f.biggest <= H2CORE_BUF);
        if (f.n_sent == HELLO) {
            CHECK(!core->dead && n > 971);
        } else {
            CHECK(core->dead && n <= 971);
        }
    }
    begin();
    f.stall = true;
    CHECK(h2core_get(core, path, NULL, NULL, out, 0, 5000, &len) == -1);
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(get(0) == 200);

    // A name that does not fit; a connection that does not take the bytes.
    const h2_io_t io = {fake_read, fake_write, fake_now, NULL};
    memset(path, 'h', 64);
    path[64] = 0;
    CHECK(!h2core_start(core, &io, path) && get(0) == -1);
    path[63] = 0;
    CHECK(h2core_start(core, &io, path));
    f.deaf = true;
    CHECK(get(0) == -1 && core->dead);
    CHECK(!h2core_start(core, &io, "h.example") && get(0) == -1);
}

static void test_body(void)
{
    for (int chunk = 1; chunk < 30; chunk++) {
        begin();
        f.chunk = chunk;
        FRAME(SETTINGS, 0, 0, "\x00\x03\x00\x00\x00\x64\x00\x04\x00\x01\x00\x00");
        FRAME(SETTINGS, 1, 0, "");
        FRAME(WINDOW, 0, 0, "\x7f\xff\x00\x00");
        FRAME(HEADERS, 4, 1, "\x88\x5c\x02\x31\x32");
        FRAME(DATA, 0, 1, "Hello");
        FRAME(DATA, 0, 1, "");
        FRAME(DATA, 0, 1, ", ");
        FRAME(DATA, 1, 1, "world");
        CHECK(get(100) == 200 && body_is("Hello, world"));
        CHECK(count(SETTINGS) == 2 && last[4] == 1 && last[2] == 0); // ours, and one ack
        CHECK(count(WINDOW) == 0);
    }
    // The end can come in an empty frame, or in trailers.
    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(DATA, 0, 1, "abc");
    FRAME(DATA, 1, 1, "");
    CHECK(get(3) == 200 && body_is("abc"));
    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(DATA, 0, 1, "abc");
    FRAME(HEADERS, 5, 1, "\x00\x01x\x01y");
    CHECK(get(3) == 200 && body_is("abc"));
    // Trailers that are not the end, a body before the headers.
    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(DATA, 1, 1, "abc");
    CHECK(get(3) == -1 && len == 0);
    begin();
    FRAME(DATA, 0, 1, "abc");
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(get(3) == -1 && core->dead);
}

static int status_of(const void *block, int n)
{
    begin();
    frame(HEADERS, 5, 1, block, n);
    return get(0);
}
#define STATUS(s) status_of(s, (int)sizeof(s) - 1)

static void test_status(void)
{
    static const int known[] = {200, 204, 206, 304, 400, 404, 500};
    for (int i = 0; i < 7; i++) {
        const uint8_t b = (uint8_t)(0x88 + i);
        CHECK(status_of(&b, 1) == known[i]);
    }
    CHECK(STATUS("\x48\x82\x64\x02") == 302); // RFC 7541, C.6.1
    CHECK(STATUS("\x48\x83\x64\x0e\xff") == 307);
    CHECK(STATUS("\x48\x03\x33\x30\x32") == 302); // C.5.1
    CHECK(STATUS("\x08\x03"
                 "403") == 403);
    CHECK(STATUS("\x1e\x03"
                 "503") == 503);
    // Every status, Huffman-coded here with the table of RFC 7541 for digits.
    const char *dir = seed_dir;
    seed_dir = NULL; // 900 of almost the same input
    for (int s = 100; s < 1000; s++) {
        uint32_t bits = 0;
        int n = 0;
        const int digits[3] = {s / 100, s / 10 % 10, s % 10};
        for (int i = 0; i < 3; i++) {
            const int d = digits[i];
            bits = d < 3 ? bits << 5 | (uint32_t)d : bits << 6 | (uint32_t)(0x19 + d - 3);
            n += d < 3 ? 5 : 6;
        }
        while (n % 8) {
            bits = bits << 1 | 1;
            n++;
        }
        uint8_t b[5] = {0x48, (uint8_t)(0x80 | n / 8)};
        for (int i = 0; i < n / 8; i++) {
            b[2 + i] = (uint8_t)(bits >> (n - 8 - 8 * i));
        }
        const int r = status_of(b, 2 + n / 8);
        CHECK(r == (s < 200 ? -1 : s)); // 1xx cannot be the end
    }
    seed_dir = dir;
    // After a size update, and after other fields in every form.
    CHECK(STATUS("\x20\x88") == 200);
    CHECK(STATUS("\x3f\xe1\x1f\x20\x8d") == 404);
    CHECK(STATUS("\x82\x5c\x01"
                 "5\x0f\x0d\x01"
                 "5\x1f\x0d\x01"
                 "5\x40\x01n\x01v\x00\x81\xff\x81\xff\x10\x00\x00\x8e") == 500);
    // Malformed, or without a status.
    CHECK(STATUS("") == -1);
    CHECK(STATUS("\x80") == -1);          // index 0
    CHECK(STATUS("\xbe\x88") == -1);      // the dynamic table, which is empty
    CHECK(STATUS("\x7e\x01v\x88") == -1); // the same, as the name of a literal
    CHECK(STATUS("\xff\xff\xff\xff\xff\xff\xff\x88") == -1);
    CHECK(STATUS("\xff\x80\x80\x80\x80\x80\x80\x00") == -1);
    CHECK(STATUS("\x5c\x01x") == -1);
    CHECK(STATUS("\x5c") == -1);
    CHECK(STATUS("\x5c\x05x") == -1);
    CHECK(STATUS("\x40\x7f\xff\xff\xff\x7f") == -1);
    CHECK(STATUS("\x48\x02"
                 "20") == -1);
    CHECK(STATUS("\x48\x04"
                 "2000") == -1);
    CHECK(STATUS("\x48\x03"
                 "2x0") == -1);
    CHECK(STATUS("\x48\x03"
                 "099") == -1);
    CHECK(STATUS("\x48\x83\x64\x0e\xfe") == -1); // bad padding
    CHECK(STATUS("\x48\x83\x64\x02\xff") == -1); // a whole byte of padding
    CHECK(STATUS("\x48\x81\x64") == -1);
    CHECK(STATUS("\x48\x84\x64\x0e\xff\xff") == -1);
    CHECK(STATUS("\x48\x82\xff\xff") == -1);
    CHECK(STATUS("\x48\x82\x65\x9f") == -1); // two digits and four bits
    CHECK(STATUS("\x3f") == -1);             // a size update cut short

    // A length or a number that goes on after the end of the block: what an
    // older block left in the buffer must not be read as part of this one.
    begin();
    FRAME(HEADERS, 4, 1,
          "\x48\x03"
          "103");
    FRAME(HEADERS, 4, 1,
          "\x48\x03"
          "10");
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(get(9) == -1);
    // The same at the very end of the buffer.
    static const char *const ends[] = {"\x3f", "\xff", "\x48", "\x48\x03", "\x48\x83", "\x40\x7f"};
    for (int i = 0; i < 6; i++) {
        uint8_t full[H2CORE_BUF];
        const size_t n = strlen(ends[i]);
        memset(full, 0x20, sizeof(full));
        memcpy(full + sizeof(full) - n, ends[i], n);
        CHECK(status_of(full, sizeof(full)) == -1);
    }

    // A 103 first, and one that says it is the end.
    begin();
    FRAME(HEADERS, 4, 1,
          "\x48\x03"
          "103\x00\x04link\x01x");
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(DATA, 1, 1, "ok");
    CHECK(get(9) == 200 && body_is("ok"));
    begin();
    FRAME(HEADERS, 5, 1,
          "\x48\x03"
          "103");
    CHECK(get(9) == -1);
}

static void test_padding(void)
{
    begin();
    FRAME(HEADERS, 0x2c, 1, "\x03\x80\x00\x00\x00\x10\x8d\0\0\0");
    FRAME(DATA, 8, 1,
          "\x04"
          "abc\0\0\0\0");
    FRAME(DATA, 8, 1,
          "\x00"
          "de");
    FRAME(DATA, 9, 1, "\x02\0\0");
    CHECK(get(5) == 404 && body_is("abcde"));
    // PRIORITY without padding, and padding without PRIORITY.
    begin();
    FRAME(HEADERS, 0x25, 1, "\x00\x00\x00\x00\x10\x88");
    CHECK(get(5) == 200);
    begin();
    FRAME(HEADERS, 0x0d, 1, "\x01\x88\0");
    CHECK(get(5) == 200);
    // More padding than frame; no room for what the flags say.
    begin();
    FRAME(HEADERS, 0x0d, 1, "\x02\x88\0");
    CHECK(get(5) == -1);
    begin();
    FRAME(HEADERS, 0x2d, 1, "\x01\0\0\0\0\0");
    CHECK(get(5) == -1);
    begin();
    FRAME(HEADERS, 0x25, 1, "\0\0\0\0");
    CHECK(get(5) == -1);
    begin();
    FRAME(HEADERS, 0x0d, 1, "");
    CHECK(get(5) == -1);
    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(DATA, 9, 1,
          "\x03"
          "ab");
    CHECK(get(5) == -1);
    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(DATA, 9, 1, "");
    CHECK(get(5) == -1);
}

static void test_continuation(void)
{
    // The status, then far more than the client keeps.
    static uint8_t big[5000];
    int n = 0;
    big[n++] = 0x88;
    while (n < 4900) {
        big[n++] = 0x00;
        big[n++] = 1;
        big[n++] = 'n';
        big[n++] = 50;
        memset(big + n, 'v', 50);
        n += 50;
    }
    for (int part = 7; part < 1100; part += 13) {
        begin();
        frame(HEADERS, 0, 1, big, part);
        int at = part;
        while (at + part < n) {
            frame(CONT, 0, 1, big + at, part);
            at += part;
        }
        FRAME(CONT, 0, 1, "");
        frame(CONT, 4, 1, big + at, n - at);
        FRAME(DATA, 1, 1, "ok");
        CHECK(get(2) == 200 && body_is("ok"));
    }
    // The status itself cut in two, and END_STREAM on the HEADERS frame.
    begin();
    FRAME(HEADERS, 1, 1, "\x48\x82\x64");
    FRAME(CONT, 4, 1, "\x02");
    CHECK(get(2) == 302);
    // The status after the part that is kept: not found.
    begin();
    big[0] = 0x20;
    big[n] = 0x88;
    frame(HEADERS, 5, 1, big, n + 1);
    CHECK(get(2) == -1);
    // Another frame in between, another stream, none before.
    begin();
    FRAME(HEADERS, 1, 1, "\x88");
    FRAME(PING, 0, 0, "12345678");
    FRAME(CONT, 4, 1, "");
    CHECK(get(2) == -1);
    begin();
    FRAME(HEADERS, 1, 1, "\x88");
    FRAME(CONT, 4, 3, "");
    CHECK(get(2) == -1);
    begin();
    FRAME(CONT, 4, 1, "\x88");
    CHECK(get(2) == -1);
}

static void test_cap(void)
{
    static char big[16384];
    for (int i = 0; i < (int)sizeof(big); i++) {
        big[i] = (char)(i * 7 + i / 256);
    }
    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    frame(DATA, 0, 1, big, 1000);
    frame(DATA, 1, 1, big + 1000, 500);
    CHECK(get(1500) == 200 && len == 1500 && !memcmp(out, big, 1500));

    // One byte more: cancelled, and the connection goes on.
    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    frame(DATA, 0, 1, big, 1000);
    frame(DATA, 1, 1, big + 1000, 500);
    CHECK(get(1499) == -2 && len == 1000 && !memcmp(out, big, 1000));
    CHECK(count(RST) == 1 && be32(last + 5) == 1 && be32(last + 9) == 8 && last[2] == 4);
    FRAME(HEADERS, 4, 3, "\x88");
    FRAME(DATA, 1, 3, "two");
    CHECK(get(9) == 200 && body_is("two"));

    // Nothing fits in nothing, but an empty body does.
    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(DATA, 0, 1, "");
    FRAME(DATA, 1, 1, "a");
    CHECK(get(0) == -2 && len == 0);

    // What the server still sends of the old answer (its DATA, its trailers)
    // is skipped, and its bytes go back to the connection's window.
    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    for (int i = 0; i < 4; i++) {
        frame(DATA, 0, 1, big, 16384);
    }
    CHECK(get(100) == -2 && !core->dead);
    CHECK(count(WINDOW) == 1 && be32(last + 5) == 0 && be32(last + 9) == 16384);
    FRAME(HEADERS, 5, 1, "\xbe"); // not even looked at
    FRAME(RST, 0, 1, "\0\0\0\0");
    f.open = f.n;
    FRAME(HEADERS, 4, 3, "\x88");
    FRAME(DATA, 1, 3, "two");
    CHECK(get(9) == 200 && body_is("two"));
    CHECK(count(WINDOW) == 4 && be32(last + 5) == 0);

    // The connection breaks while the rest is skipped: too long all the same.
    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    head(500, DATA, 0, 1);
    raw(big, 300);
    CHECK(get(100) == -2 && core->dead && get(100) == -1);
}

// A whole photo, in frames of `part` bytes, `pad` of them padding.
static void photo(int part, int pad)
{
    static uint8_t body[BODY], zeros[256];
    for (int i = 0; i < BODY; i++) {
        body[i] = (uint8_t)(i * 31 + i / 253);
    }
    begin();
    f.chunk = 1400;
    FRAME(HEADERS, 4, 1, "\x88");
    int at = 0, flow = 0;
    while (at < BODY) {
        const int room = part - (pad ? 1 + pad : 0);
        const int n = BODY - at < room ? BODY - at : room;
        const int whole = n + (pad ? 1 + pad : 0);
        head(whole, DATA, (pad ? 8 : 0) | (at + n == BODY ? 1 : 0), 1);
        if (pad) {
            const uint8_t b = (uint8_t)pad;
            raw(&b, 1);
        }
        raw(body + at, n);
        raw(zeros, pad);
        at += n;
        flow += whole;
    }
    CHECK(get(BODY) == 200 && len == BODY && !memcmp(out, body, BODY));
    // Every byte goes back to both windows, but the last few.
    int conn = 0, stream = 0;
    for (int i = 24; i < f.n_sent; i += 9 + (f.sent[i + 1] << 8 | f.sent[i + 2])) {
        const uint8_t *p = f.sent + i;
        if (p[3] == WINDOW) {
            const int step = (int)be32(p + 9);
            CHECK(p[2] == 4 && step >= 16384 && step < 16384 + part);
            *(be32(p + 5) ? &stream : &conn) += step;
        }
    }
    CHECK(flow - conn >= 0 && flow - conn < 16384);
    CHECK(flow - stream >= 0 && flow - stream < 16384 + part && stream % part == 0);
    if (part == 16384 && !pad) {
        CHECK(conn == 9 * 16384 && stream == conn && count(WINDOW) == 18);
    }
}

static void test_control(void)
{
    begin();
    FRAME(PING, 0, 0, "abcdefgh");
    FRAME(PING, 1, 0, "notours!"); // an ack: no answer
    FRAME(SETTINGS, 0, 0, "");
    f.open = f.n;
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(PING, 0, 0, "12345678");
    FRAME(PRIORITY, 0, 1, "\0\0\0\0\x10");
    FRAME(0x77, 0xff, 9, "unknown");
    FRAME(WINDOW, 0, 1, "\0\0\0\1");
    FRAME(HEADERS, 5, 7, "\x8d"); // another stream
    FRAME(DATA, 1, 7, "zzz");
    FRAME(RST, 0, 7, "\0\0\0\1");
    FRAME(DATA, 1, 1, "ok");
    CHECK(get(9) == 200 && body_is("ok"));
    CHECK(count(PING) == 2 && last[4] == 1 && !memcmp(last + 9, "12345678", 8));
    CHECK(!memcmp(f.sent + HELLO,
                  "\0\0\x08\x06\x01\0\0\0\0abcdefgh"
                  "\0\0\0\x04\x01\0\0\0\0",
                  26)); // before the request

    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(RST, 0, 1, "\0\0\0\2");
    FRAME(DATA, 1, 1, "ok");
    CHECK(get(9) == -1 && core->dead && get(9) == -1);

    // GOAWAY before a request: nothing is sent.
    begin();
    FRAME(GOAWAY, 0, 0, "\0\0\0\0\0\0\0\0bye");
    f.open = f.n;
    CHECK(get(9) == -1 && core->dead && count(HEADERS) == 0);
    // During one that is still answered, and one that is not.
    begin();
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(GOAWAY, 0, 0, "\0\0\0\1\0\0\0\0");
    FRAME(DATA, 1, 1, "ok");
    CHECK(get(9) == 200 && body_is("ok") && core->dead);
    CHECK(get(9) == -1 && count(HEADERS) == 1);
    begin();
    FRAME(GOAWAY, 0, 0, "\0\0\0\0\0\0\0\0");
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(get(9) == -1);

    // Each of these breaks the connection.
#define BREAKS(...)                                                                                \
    do {                                                                                           \
        begin();                                                                                   \
        __VA_ARGS__;                                                                               \
        FRAME(HEADERS, 5, 1, "\x88");                                                              \
        CHECK(get(9) == -1 && core->dead);                                                         \
    } while (0)
    BREAKS(FRAME(PUSH, 4, 1, "\0\0\0\2\x82"));
    BREAKS(FRAME(PING, 0, 0, "short"));
    BREAKS(FRAME(PING, 0, 0, "12345678\0\0\0\x77\0\0\0\0\0"));
    BREAKS(FRAME(PING, 0, 1, "12345678"));
    BREAKS(FRAME(SETTINGS, 0, 0, "12345"));
    BREAKS(FRAME(SETTINGS, 1, 0, "123456"));
    BREAKS(FRAME(SETTINGS, 0, 1, ""));
    BREAKS(FRAME(GOAWAY, 0, 0, "\0\0\0\1"));
    BREAKS(FRAME(GOAWAY, 0, 1, "\0\0\0\1\0\0\0\0"));
    BREAKS(FRAME(RST, 0, 0, "\0\0\0\1"));
    BREAKS(FRAME(RST, 0, 7, "\0\0"));
    BREAKS(FRAME(DATA, 0, 0, "x"));
    BREAKS(FRAME(HEADERS, 4, 0, "\x88"));
    BREAKS(raw("HTTP/1.1 400 Bad Request\r\n\r\n", 28));
    static const uint8_t zeros[16385];
    BREAKS(frame(0x77, 0, 0, zeros, 16385));
    begin();
    frame(0x77, 0, 0, zeros, 16384);
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(get(9) == 200);
}

static void test_cuts(void)
{
    begin();
    FRAME(SETTINGS, 0, 0, "\x00\x03\x00\x00\x00\x64");
    FRAME(HEADERS, 4, 1,
          "\x48\x03"
          "103");
    FRAME(HEADERS, 0x28, 1, "\x02\0\0\0\0\x10\x48\x83\x64\0\0");
    FRAME(CONT, 0, 1, "\x0e");
    FRAME(CONT, 4, 1,
          "\xff\x5c\x01"
          "5");
    FRAME(PING, 0, 0, "12345678");
    FRAME(DATA, 8, 1,
          "\x02"
          "abc\0\0");
    FRAME(DATA, 1, 1, "de");
    static uint8_t whole[400];
    const int n = f.n;
    memcpy(whole, f.in, (size_t)n);
    static const int chunks[] = {1, 2, 3, 7, 9, 1000};
    for (int cut = 0; cut <= n; cut++) {
        for (int i = 0; i < 12; i++) {
            begin();
            raw(whole, cut);
            f.chunk = chunks[i / 2];
            f.stall = i % 2;
            const int r = get(5);
            CHECK(cut == n ? r == 307 && body_is("abcde") : r == -1 && len == 0 && core->dead);
            CHECK(f.clock <= 1000 + 5000);
            // The same bytes while nobody asks.
            begin();
            raw(whole, cut);
            f.chunk = chunks[i / 2];
            f.stall = i % 2;
            f.open = f.n;
            CHECK(get(5) == -1);
        }
    }
}

static void test_time(void)
{
    begin(); // silence
    f.stall = true;
    CHECK(get(9) == -1 && f.clock == 6000);
    CHECK(get(9) == -1 && f.clock == 6000); // at once

    // Small frames for ever, a header block for ever: 1 ms for each read.
    static const struct {
        int type, first;
    } endless[] = {{PING, 0}, {DATA, 1}, {CONT, 1}, {HEADERS, 1}, {0x77, 0}};
    for (int k = 0; k < 5; k++) {
        const int type = endless[k].type;
        begin();
        f.step = 1;
        if (type == CONT) {
            FRAME(HEADERS, 0, 1, "\x88");
        } else if (type == DATA) {
            FRAME(HEADERS, 4, 1, "\x88");
        }
        while (f.n < 390000) {
            if (type == PING) {
                FRAME(PING, 1, 0, "12345678");
            } else if (type == HEADERS) {
                FRAME(HEADERS, 4, 1,
                      "\x48\x03"
                      "103");
            } else {
                frame(type, 0, (unsigned)endless[k].first, "", 0);
            }
        }
        CHECK(get(9) == -1 && f.clock <= 6001 && f.at < f.n);
    }

    // A kept connection that stopped in the middle of a frame: found out in
    // 2 s, so that there is time to ask again on a new one.
    begin();
    head(8, PING, 0, 0);
    f.open = f.n;
    f.stall = true;
    CHECK(get(9) == -1 && f.clock == 3000 && count(HEADERS) == 0);
}

static void test_reuse(void)
{
    begin();
    f.stall = true;
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(DATA, 1, 1, "one");
    CHECK(get(9) == 200 && body_is("one"));
    CHECK(count(HEADERS) == 1 && be32(last + 5) == 1);
    FRAME(PING, 0, 0, "12345678"); // between the two
    f.open = f.n;
    FRAME(HEADERS, 4, 3, "\x8d");
    FRAME(DATA, 1, 3, "second");
    CHECK(get(9) == 404 && body_is("second"));
    CHECK(count(HEADERS) == 2 && be32(last + 5) == 3 && count(PING) == 1);
    // Closed by the server since then.
    f.stall = false;
    CHECK(get(9) == -1 && count(HEADERS) == 2);
    // The last stream id there is.
    begin();
    core->next_stream = 0x7fffffff;
    FRAME(HEADERS, 5, 0x7fffffff, "\x88");
    CHECK(get(9) == 200 && get(9) == -1);
}

static void window(unsigned stream, unsigned step)
{
    const uint8_t p[4] = {(uint8_t)(step >> 24), (uint8_t)(step >> 16), (uint8_t)(step >> 8),
                          (uint8_t)step};
    frame(WINDOW, 0, stream, p, 4);
}

static void setting(int id, unsigned v)
{
    const uint8_t p[6] = {
        0, (uint8_t)id, (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    frame(SETTINGS, 0, 0, p, 6);
}
#define FIRST_WINDOW(v) setting(4, v)

static void test_post_bytes(void)
{
    begin();
    gate(3);
    FRAME(HEADERS, 5, 1, "\x88");
    memcpy(big, "abc", 3);
    CHECK(post(3, 9) == 200 && len == 0 && !core->dead);
    static const uint8_t request[] = "\x00\x00\x36\x01\x04\x00\x00\x00\x01"
                                     "\x20\x83\x87"
                                     "\x01\x09h.example"
                                     "\x04\x02/p"
                                     "\x0f\x2b\x10kitchen-magnet/1"
                                     "\x0f\x10\x03t/x"
                                     "\x0f\x0d\x01"
                                     "3"
                                     "\x10\x03x-t\x01s"
                                     "\x00\x00\x03\x00\x01\x00\x00\x00\x01"
                                     "abc";
    CHECK(f.n_sent == HELLO + (int)sizeof(request) - 1);
    CHECK(!memcmp(f.sent + HELLO, request, sizeof(request) - 1));

    // No body: the HEADERS frame is the end.
    begin();
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(post(0, 9) == 200 && !core->dead && f.ended && !f.reset);
    CHECK(count(HEADERS) == 1 && last[4] == 5 && count(DATA) == 0 && count(RST) == 0);
    CHECK(!memcmp(last ? last : f.sent + HELLO + 9 + 37 + 6, "\x0f\x0d\x01\x30", 4));

    for (int i = 0; i < (int)sizeof(big); i++) {
        big[i] = (uint8_t)(i * 31 + i / 253);
    }
}

static void test_post_sizes(void)
{
    static const int sizes[] = {1,     300,   4095,  4096,  4097,  16383,
                                16384, 16385, 65535, 65536, 65537, 91000};
    for (int i = 0; i < 12; i++) {
        const int n = sizes[i];
        for (int slow = 0; slow < 2; slow++) {
            begin();
            f.slow = slow;
            for (int at = 32768; at < n; at += 32768) {
                gate(at);
                window(0, 32768);
                window(1, 32768);
            }
            gate(n);
            FRAME(HEADERS, 4, 1, "\x88");
            FRAME(DATA, 1, 1, "saved");
            CHECK(post(n, 9) == 200 && body_is("saved") && !core->dead);
            CHECK(f.got == n && f.ended && !f.reset);
            CHECK(f.longest == (n < 4096 ? n : 4096) && f.parts == (n + 4095) / 4096);
            // Its length, in digits, after the type.
            char digits[12];
            const int k = snprintf(digits, sizeof(digits), "%d", n);
            CHECK(count(HEADERS) == 1 && last[4] == 4);
            const uint8_t *p = f.sent + HELLO + 9 + 37 + 6;
            CHECK(p[0] == 0x0f && p[1] == 0x0d && p[2] == k && !memcmp(p + 3, digits, (size_t)k));
        }
    }
}

static void test_post_windows(void)
{
    // Shut for ever: exactly what the window lets, then silence to the end.
    begin();
    f.stall = true;
    window(1, 1000000); // only the connection's is too small
    CHECK(post(91000, 9) == -1 && f.got == 65535 && !f.ended && f.clock == 6000 && core->dead);
    begin();
    f.stall = true;
    window(0, 1000000); // only the stream's
    CHECK(post(91000, 9) == -1 && f.got == 65535 && !f.ended && f.clock == 6000 && core->dead);

    // It opens little by little, and the whole body goes.
    for (int k = 0; k < 2; k++) {
        begin();
        window(k ? 0 : 1, 1000000);
        gate(65535);
        window(k ? 1 : 0, 1);
        gate(65536);
        window(k ? 1 : 0, 0x80000000u | 5000); // the first bit does not count
        gate(65536 + 5000);
        window(k ? 1 : 0, 91000);
        gate(91000);
        FRAME(HEADERS, 5, 1, "\x88");
        CHECK(post(91000, 9) == 200 && f.got == 91000 && f.ended && !core->dead);
    }

    // A small first window, said before the request or just after it.
    for (int k = 0; k < 2; k++) {
        begin();
        FIRST_WINDOW(100);
        f.open = k ? f.n : 0;
        for (int at = 100; at < 1000; at += 100) {
            gate(at);
            window(1, 100);
        }
        gate(1000);
        FRAME(HEADERS, 5, 1, "\x88");
        CHECK(post(1000, 9) == 200 && f.got == 1000 && f.parts == 10 && f.longest == 100);
        // The next stream starts with 100 again, and not with what was left.
        gate(100);
        window(3, 50);
        gate(150);
        FRAME(HEADERS, 5, 3, "\x88");
        CHECK(post(150, 9) == 200 && f.got == 150 && f.parts == 2);
    }
    begin();
    f.stall = true;
    FIRST_WINDOW(0);
    CHECK(post(10, 9) == -1 && f.got == 0 && count(DATA) == 0 && f.clock == 6000);
    // Only the last of two in one frame stays.
    begin();
    f.stall = true;
    FRAME(SETTINGS, 0, 0, "\0\4\0\0\0\x09\0\5\0\0\x40\0\0\4\0\0\0\x07");
    CHECK(post(10, 9) == -1 && f.got == 7);
    // Said during a GET, it holds for the POST after it.
    begin();
    f.stall = true;
    FIRST_WINDOW(7);
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(get(9) == 200 && post(10, 9) == -1 && f.got == 7);

    // It shrinks in the middle: 57,343 left becomes -8,092, then -92.
    for (int k = 0; k < 2; k++) {
        begin();
        f.stall = true;
        gate(8192);
        FIRST_WINDOW(100);
        window(1, 8000);
        if (k) {
            window(1, 192); // 100
            gate(8292);
            FIRST_WINDOW(50); // -50
            FIRST_WINDOW(150);
            gate(8342);
            FIRST_WINDOW(65535);
            gate(20000);
            FRAME(HEADERS, 5, 1, "\x88");
        }
        CHECK(post(20000, 9) == (k ? 200 : -1));
        CHECK(f.got == (k ? 20000 : 8192) && f.ended == k && (k || f.clock == 6000));
        CHECK(count(SETTINGS) == (k ? 5 : 2) && last[4] == 1);
    }

    // The connection's window goes from one body to the next.
    begin();
    f.stall = true;
    gate(65530);
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(post(65530, 9) == 200);
    window(1, 0); // late, and for a closed stream: nothing to us
    window(1, 0x7fffffff);
    FIRST_WINDOW(0x7fffffff);
    FIRST_WINDOW(65535);
    CHECK(post(10, 9) == -1 && f.got == 5 && be32(count(HEADERS) ? last + 5 : last) == 3);

    // A closed stream has no window any more: this one cannot overflow it.
    begin();
    f.stall = true;
    window(1, 1000000);
    gate(10);
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(post(10, 9) == 200);
    FIRST_WINDOW(0x7fffffff);
    f.open = f.n;
    gate(10);
    FRAME(HEADERS, 5, 3, "\x88");
    CHECK(post(10, 9) == 200 && !core->dead);
}

// What is wrong comes after 4,096 bytes of the body: not one more is sent.
#define STOPS(...)                                                                                 \
    do {                                                                                           \
        for (int slow_ = 0; slow_ < 2; slow_++) {                                                  \
            begin();                                                                               \
            f.stall = true;                                                                        \
            f.slow = slow_;                                                                        \
            FIRST_WINDOW(4096);                                                                    \
            f.open = f.n;                                                                          \
            gate(4096);                                                                            \
            __VA_ARGS__;                                                                           \
            window(1, 10);                                                                         \
            FRAME(HEADERS, 5, 1, "\x88");                                                          \
            CHECK(post(91000, 9) == -1 && core->dead && len == 0);                                 \
            CHECK(f.got == 4096 && !f.ended && f.clock < 6000);                                    \
            const int sent_ = f.n_sent;                                                            \
            CHECK(post(5, 9) == -1 && get(9) == -1 && f.n_sent == sent_);                          \
        }                                                                                          \
    } while (0)
// The same place, but nothing is wrong: the 10 bytes go, and more if `more`.
#define GOES_ON(...)                                                                               \
    do {                                                                                           \
        begin();                                                                                   \
        FIRST_WINDOW(4096);                                                                        \
        f.open = f.n;                                                                              \
        gate(4096);                                                                                \
        __VA_ARGS__;                                                                               \
        gate(4106);                                                                                \
        FRAME(HEADERS, 5, 1, "\x88");                                                              \
        CHECK(post(4106, 9) == 200 && !core->dead && f.got == 4106 && f.ended);                    \
    } while (0)

static void test_post_errors(void)
{
    STOPS(window(0, 0));
    STOPS(window(1, 0));
    STOPS(window(0, 0x80000000u)); // 0 too
    // The connection has 61,439 left, the stream nothing.
    STOPS(window(0, 0x7fffffff - 61439 + 1));
    GOES_ON(window(0, 0x7fffffff - 61439); window(1, 10));
    STOPS(window(0, 0x7fffffff));
    STOPS(window(1, 0x7fffffff); window(1, 1));
    GOES_ON(window(1, 0x7ffffffe); window(1, 1));
    STOPS(window(1, 0x7fffffff); FIRST_WINDOW(4097));
    GOES_ON(window(1, 0x7ffffffe); FIRST_WINDOW(4097));
    STOPS(FIRST_WINDOW(0x80000000u));
    STOPS(FIRST_WINDOW(0xffffffffu));
    GOES_ON(FIRST_WINDOW(0x7fffffff));
    STOPS(setting(5, 16383));
    STOPS(setting(5, 0));
    STOPS(setting(5, 16777216));
    STOPS(setting(5, 0xffffffffu));
    GOES_ON(setting(5, 16384); setting(5, 16777215); window(1, 10));
    STOPS(FRAME(WINDOW, 0, 0, "\0\0\1"));
    STOPS(FRAME(WINDOW, 0, 1, "\0\0\0\1\0"));
    STOPS(FRAME(WINDOW, 0, 7, ""));
    STOPS(FRAME(SETTINGS, 0, 0, "\0\4\0\0\1"));
    STOPS(FRAME(SETTINGS, 1, 0, "\0\4\0\0\1\0"));
    // An ack, another stream, a setting we do not know: they change nothing.
    GOES_ON(FRAME(SETTINGS, 1, 0, ""); window(7, 0); setting(0x99, 0xffffffffu); window(1, 10));

    // The request is refused, or was not looked at; the connection ends.
    STOPS(FRAME(RST, 0, 1, "\0\0\0\7"));
    STOPS(FRAME(RST, 0, 1, "\0\0\0\0"));
    STOPS(FRAME(GOAWAY, 0, 0, "\0\0\0\0\0\0\0\0"));
}

static void test_post_control(void)
{
    // The connection ends in the middle.
    begin();
    CHECK(post(91000, 9) == -1 && core->dead && f.got == 0);
    begin();
    f.slow = true;
    gate(8192);
    FRAME(PING, 0, 0, "12345678");
    CHECK(post(91000, 9) == -1 && core->dead && f.got < 65535 && count(PING) == 1);
    // GOAWAY, but for the requests after this one.
    begin();
    gate(8192);
    FRAME(GOAWAY, 0, 0, "\0\0\0\1\0\0\0\0");
    gate(20000);
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(DATA, 1, 1, "ok");
    CHECK(post(20000, 9) == 200 && body_is("ok") && f.got == 20000 && f.ended && core->dead);
    CHECK(post(1, 9) == -1 && count(HEADERS) == 1);
    // Questions in the middle are answered there, between two DATA frames.
    begin();
    f.chunk = 5;
    gate(8192);
    FRAME(PING, 0, 0, "12345678");
    FRAME(SETTINGS, 0, 0, "");
    FRAME(HEADERS, 4, 1,
          "\x48\x03"
          "103");
    gate(20000);
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(post(20000, 9) == 200 && f.got == 20000 && f.ended && !f.reset);
    CHECK(count(PING) == 1 && last[4] == 1 && !memcmp(last + 9, "12345678", 8));
    CHECK(last < f.sent + f.n_sent - 11808 && count(SETTINGS) == 2);
    // The connection takes no more bytes, at each place in turn.
    for (int k = HELLO + 1; k < HELLO + 9000; k += 97) {
        begin();
        f.deaf_after = k;
        gate(8000);
        FRAME(HEADERS, 5, 1, "\x88");
        CHECK(post(8000, 9) == (k < HELLO + 9 + 54 + 3 + 8000 + 18 ? -1 : 200));
        CHECK(core->dead == (f.got < 8000));
    }
}

static void test_early_answer(void)
{
    static const char no[] = "\x48\x03"
                             "413";
    for (int slow = 0; slow < 2; slow++) {
        for (int when = 0; when < 2; when++) {
            const int at = when ? 65535 : 8192; // with an open window, and a shut one
            begin();
            f.stall = true;
            f.slow = slow;
            gate(at);
            FRAME(HEADERS, 4, 1, no);
            FRAME(PING, 0, 0, "12345678");
            FRAME(DATA, 1, 1, "too big");
            CHECK(post(91000, 9) == 413 && body_is("too big") && !core->dead);
            CHECK(f.got == at && !f.ended && f.reset); // not one byte after the 413
            CHECK(count(RST) == 1 && last[2] == 4 && be32(last + 5) == 1 && be32(last + 9) == 8);
            // What was still on its way for the old request, then a GET.
            window(1, 0);
            window(1, 0x7fffffff);
            window(0, 65535);
            FRAME(RST, 0, 1, "\0\0\0\0");
            f.open = f.n;
            FRAME(HEADERS, 4, 3, "\x88");
            FRAME(DATA, 1, 3, "two");
            CHECK(get(9) == 200 && body_is("two") && !core->dead);
            CHECK(count(HEADERS) == 2 && be32(last + 5) == 3 && count(RST) == 1);
            gate(5000);
            FRAME(HEADERS, 5, 5, "\x88");
            CHECK(post(5000, 9) == 200 && f.got == 5000 && f.ended);
        }
    }
    // An answer with no body, and the RST_STREAM that a server may add to it.
    begin();
    f.stall = true;
    gate(4096);
    FRAME(HEADERS, 5, 1, "\x48\x82\x64\x02");
    FRAME(RST, 0, 1, "\0\0\0\0");
    CHECK(post(91000, 9) == 302 && f.got == 4096 && f.reset && !core->dead);
    FRAME(HEADERS, 5, 3, "\x88");
    CHECK(get(9) == 200);
    // The server ends the connection behind its answer.
    begin();
    gate(4096);
    FRAME(GOAWAY, 0, 0, "\0\0\0\1\0\0\0\0");
    FRAME(HEADERS, 4, 1, no);
    FRAME(DATA, 1, 1, "no");
    CHECK(post(91000, 9) == 413 && body_is("no") && core->dead);
    // Too long for us: one RST_STREAM, not two.
    begin();
    f.stall = true;
    gate(4096);
    FRAME(HEADERS, 4, 1, no);
    FRAME(DATA, 0, 1, "0123456789");
    CHECK(post(91000, 9) == -2 && len == 0 && count(RST) == 1 && f.got == 4096 && !core->dead);
    FRAME(HEADERS, 5, 3, "\x88");
    CHECK(get(9) == 200);
    // The RST_STREAM cannot be sent: the answer is whole all the same.
    begin();
    f.deaf_after = HELLO + 9 + 54 + 4 + 9 + 4096 + 5;
    gate(4096);
    FRAME(HEADERS, 5, 1, no);
    CHECK(post(91000, 9) == 413 && core->dead);

    // A 200 that begins early: the server still reads, and the body goes on.
    begin();
    f.slow = true;
    gate(4096);
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(DATA, 0, 1, "o");
    gate(20000);
    FRAME(DATA, 1, 1, "k");
    CHECK(post(20000, 9) == 200 && body_is("ok") && f.got == 20000 && f.ended && !f.reset);
    // One that is whole before the body: enough.
    begin();
    f.stall = true;
    gate(4096);
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(post(20000, 9) == 200 && f.got == 4096 && f.reset && !core->dead);
}

static void test_post_time(void)
{
    // Frames for ever, each whole in one read: with the window open, and shut.
    for (int shut = 0; shut < 2; shut++) {
        begin();
        f.step = 1;
        if (shut) {
            FIRST_WINDOW(0);
        }
        while (f.n < 390000) {
            frame(0x77, 0, 0, "", 0);
        }
        CHECK(post(91000, 9) == -1 && f.clock <= 6001 && f.at < f.n && core->dead);
    }
    // Writes that take long: no new frame after the deadline.
    begin();
    f.stall = true;
    f.write_ms = 400;
    CHECK(post(65535, 9) == -1 && !f.ended && f.clock <= 6000 + 2 * 400);
}

static void test_post_arguments(void)
{
    static const uint8_t b[4];
    static char path[3000];
    memset(path, 'a', sizeof(path) - 1);
    begin();
    f.stall = true;
    char none[1];
#define REFUSED(path, type, body, n)                                                               \
    do {                                                                                           \
        len = -99;                                                                                 \
        CHECK(h2core_post(core, path, "x-t", "s", type, body, n, none, 0, 5000, &len) == -1);      \
        CHECK(len == 0 && !core->dead && f.n_sent == HELLO);                                       \
    } while (0)
    REFUSED("/p", "t/x", b, -1);
    REFUSED("/p", "t/x", b, -2147483647 - 1);
    REFUSED("/p", "t/x", b, H2CORE_BODY_MAX + 1);
    REFUSED("/p", "t/x", b, 2147483647);
    REFUSED("/p", "t/x", NULL, 4);
    REFUSED("/p", NULL, b, 4);
    REFUSED("/p", NULL, NULL, 0);
    REFUSED(path, "t/x", b, 4);
    REFUSED("/p", path, b, 4);
    FRAME(HEADERS, 5, 1, "\x88"); // and the connection still works
    CHECK(get(9) == 200);
    // The longest body is not refused.
    begin();
    f.stall = true;
    f.body = big;
    CHECK(h2core_post(core, "/p", NULL, NULL, "t/x", big, H2CORE_BODY_MAX, none, 0, 5000, &len) ==
          -1);
    CHECK(f.got == 65535);
    f.body = NULL;
}

static void test_post_reuse(void)
{
    begin();
    f.stall = true;
    for (unsigned id = 1; id < 40; id += 2) {
        if (id % 4 == 1) {
            FRAME(HEADERS, 4, id, "\x8d");
            FRAME(DATA, 1, id, "got");
            CHECK(get(9) == 404 && body_is("got") && f.got == 0);
        } else {
            gate(9000);
            window(0, 9000);
            FRAME(HEADERS, 4, id, "\x88");
            FRAME(DATA, 1, id, "posted");
            CHECK(post(9000, 9) == 200 && body_is("posted") && f.got == 9000 && f.ended);
        }
        CHECK(count(HEADERS) == (int)(id + 1) / 2 && be32(last + 5) == id && !core->dead);
    }
    // A GET does not mind a step of 0 for its stream: it sends no body.
    begin();
    window(1, 0);
    FRAME(HEADERS, 5, 1, "\x88");
    CHECK(get(9) == 200 && !core->dead);
}

// An exchange cut at each byte, in the middle of the body.
static void test_post_cuts(void)
{
    static uint8_t whole[200];
    begin();
    FIRST_WINDOW(5000);
    FRAME(PING, 0, 0, "12345678");
    window(1, 4000);
    window(0, 4000);
    FRAME(HEADERS, 4, 1, "\x88");
    FRAME(DATA, 1, 1, "de");
    const int n = f.n;
    memcpy(whole, f.in, (size_t)n);
    static const int chunks[] = {1, 2, 5, 9, 1000};
    for (int cut = 0; cut <= n; cut++) {
        for (int i = 0; i < 20; i++) {
            begin();
            gate(i % 4 < 2 ? 0 : 4096);
            raw(whole, cut);
            f.chunk = chunks[i / 4];
            f.stall = i % 2;
            f.slow = i % 4 > 1;
            const int r = post(9000, 5);
            CHECK(cut == n ? r == 200 && body_is("de") : r == -1 && len == 0 && core->dead);
            CHECK(f.clock <= 1000 + 5000);
        }
    }
}

static uint32_t rng = 20261228;
static uint32_t rnd(uint32_t n)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng % n;
}

static void test_random(void)
{
    static uint8_t bytes[600];
    int answers = 0;
    for (int run = 0; run < 20000; run++) {
        begin();
        f.chunk = 1 + (int)rnd(40);
        f.stall = rnd(2);
        if (run % 2) { // frames that make sense, with random insides
            const int frames = 1 + (int)rnd(12);
            for (int i = 0; i < frames; i++) {
                const int n = (int)rnd(rnd(8) ? 20 : 600);
                for (int k = 0; k < n; k++) {
                    bytes[k] = (uint8_t)(rnd(3) ? rnd(256) : 0x88);
                }
                const int type = rnd(3) ? (int)rnd(2) : (int)rnd(11);
                if (type == WINDOW && rnd(2)) {
                    window(rnd(4), rnd(9) ? rnd(70000) : rnd(0xffffffffu));
                    continue;
                }
                if (type == SETTINGS && rnd(2)) {
                    FIRST_WINDOW(rnd(9) ? rnd(70000) : rnd(0xffffffffu));
                    continue;
                }
                frame(type, (int)rnd(256), rnd(4), bytes, n);
            }
        } else { // a good answer with some bytes changed
            FRAME(SETTINGS, 0, 0, "\x00\x03\x00\x00\x00\x64");
            FRAME(HEADERS, 0, 1,
                  "\x20\x48\x82\x64\x02\x5c\x01"
                  "5");
            FRAME(CONT, 4, 1, "\x00\x01n\x01v");
            FRAME(DATA, 8, 1,
                  "\x02"
                  "abc\0\0");
            FRAME(DATA, 1, 1, "de");
            for (uint32_t i = rnd(4); i > 0; i--) {
                f.in[rnd((uint32_t)f.n)] = (uint8_t)rnd(256);
            }
        }
        if (!rnd(4)) {
            f.open = (int)rnd((uint32_t)f.n + 1);
        }
        f.slow = rnd(2);
        const char *dir = seed_dir;
        seed_dir = NULL; // the fuzzer makes its own noise
        for (int i = 0; i < 2; i++) {
            const int cap = (int)rnd(40);
            const bool sends = !rnd(3);
            const int r = sends ? post((int)rnd(rnd(2) ? 300 : 91000), cap) : get(cap);
            CHECK(r < 0 || core->dead || f.ended || f.reset);
            CHECK(r == -1 || r == -2 || (r >= 200 && r <= 999));
            CHECK(len >= 0 && len <= cap && (r != -1 || len == 0));
            answers += r > 0;
        }
        seed_dir = dir;
        count(DATA); // what the client wrote is whole frames
    }
    CHECK(answers > 1000); // the noise does reach the inside
}

int main(int argc, char **argv)
{
    seed_dir = argc > 1 ? argv[1] : NULL;
    test_bytes();
    test_body();
    test_padding();
    test_continuation();
    test_cap();
    photo(16384, 0);
    photo(1000, 0);
    photo(4096, 255);
    photo(600, 255);
    test_control();
    test_reuse();
    test_time();
    test_post_bytes(); // the first of them: it fills the body
    test_post_sizes();
    test_post_windows();
    test_post_errors();
    test_post_control();
    test_early_answer();
    test_post_time();
    test_post_arguments();
    test_post_reuse();
    test_status();
    const char *dir = seed_dir;
    seed_dir = NULL; // thousands of almost the same input
    test_cuts();
    test_post_cuts();
    test_random();
    seed_dir = dir;
    free(core);
    free(out);
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    if (seed_dir) {
        printf("%d seeds written to %s\n", seeds, seed_dir);
    }
    printf("all checks passed\n");
    return 0;
}
