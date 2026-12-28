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
    bool deaf;           // writes fail
    uint8_t sent[70000]; // what the client wrote
    int n_sent, biggest;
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

static int fake_write(void *io, const uint8_t *buf, int n)
{
    (void)io;
    if (f.deaf) {
        return -1;
    }
    if (f.n_sent + n > (int)sizeof(f.sent)) {
        printf("FAIL: the client writes too much\n");
        exit(1);
    }
    memcpy(f.sent + f.n_sent, buf, (size_t)n);
    f.n_sent += n;
    f.biggest = n > f.biggest ? n : f.biggest;
    if (n > 9 && buf[0] != 'P' && buf[3] == HEADERS) {
        f.open = f.n;
    }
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

// The script as a fuzzer input: see fuzz_h2.c for the first two bytes.
static void seed(int cap)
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
    fputc((f.open ? 2 : 3) | 7 << 2, o);
    fputc(k, o);
    fwrite(f.in, 1, (size_t)f.n, o);
    fclose(o);
}

static char *out; // exactly cap bytes: the sanitizer sees the next one
static int len;

static int get(int cap)
{
    seed(cap);
    free(out);
    out = malloc(cap ? (size_t)cap : 1);
    len = -99;
    return h2core_get(core, "/p", "x-t", "s", out, cap, 5000, &len);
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

static unsigned be32(const uint8_t *p)
{
    return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3];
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
        const char *dir = seed_dir;
        seed_dir = NULL; // the fuzzer makes its own noise
        for (int i = 0; i < 2; i++) {
            const int cap = (int)rnd(40);
            const int r = get(cap);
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
    test_status();
    const char *dir = seed_dir;
    seed_dir = NULL; // thousands of almost the same input
    test_cuts();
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
