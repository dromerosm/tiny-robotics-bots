// h2core: see h2core.h.
#include "h2core.h"
#include <string.h>

#define USER_AGENT   "kitchen-magnet/1"
#define FRAME_MAX    16384 // the longest frame payload: we never allow more
#define WINDOW_CHUNK 16384 // give the window back each time this much was read
#define DRAIN_MS     2000  // for what came between two requests
#define WINDOW_START 65535 // of the connection, and of a stream until SETTINGS says more
#define WINDOW_MAX   0x7fffffff
// Our longest DATA frame. The server must take 16,384 and may never say less,
// so its SETTINGS_MAX_FRAME_SIZE needs no memory. Ours are shorter: one TLS
// record of the board each, and a look at what came after every one.
#define DATA_MAX 4096

enum {
    DATA,
    HEADERS,
    PRIORITY,
    RST_STREAM,
    SETTINGS,
    PUSH_PROMISE,
    PING,
    GOAWAY,
    WINDOW_UPDATE,
    CONTINUATION
};

// Frame flags. END_STREAM and ACK are the same bit, on different frames.
#define END_STREAM   0x01
#define ACK          0x01
#define END_HEADERS  0x04
#define PADDED       0x08
#define HAS_PRIORITY 0x20

#define ERROR_CANCEL 8

// The two SETTINGS of the server that matter to us.
#define INITIAL_WINDOW_SIZE 4
#define MAX_FRAME_SIZE      5

typedef struct {
    int len; // 0..FRAME_MAX once read_header took it
    uint8_t type, flags;
    uint32_t stream;
} frame_t;

// ---- bytes in and out ----

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

// A stream id or a window step: 31 bits, the first bit is not used.
static uint32_t get31(const uint8_t *p)
{
    return get32(p) & 0x7fffffff;
}

// Writes a frame's 9-byte header at p. Returns the place after it.
static uint8_t *put_header(uint8_t *p, int len, uint8_t type, uint8_t flags, uint32_t stream)
{
    put32(p, (uint32_t)len << 8 | type);
    p[4] = flags;
    put32(p + 5, stream);
    return p + 9;
}

static bool send_all(h2core_t *c, const uint8_t *p, int n)
{
    return c->io.write(c->io.io, p, n) >= 0;
}

// Reads exactly n bytes. Every wait of the client is here, and the deadline
// is looked at before each read: a server that sends a little for ever does
// not keep us for ever.
static bool take(h2core_t *c, void *to, int n)
{
    uint8_t *p = to;
    while (n > 0) {
        const int64_t left = c->until - c->io.now_ms(c->io.io);
        if (left <= 0) {
            return false;
        }
        const int r = c->io.read(c->io.io, p, n, (int)left);
        if (r < 0 || r > n) {
            return false;
        }
        p += r;
        n -= r;
    }
    return true;
}

// Reads n bytes and forgets them. Not into c->buf: a header block may be there.
static bool skip(h2core_t *c, int n)
{
    uint8_t junk[128];
    while (n > 0) {
        const int part = n < (int)sizeof(junk) ? n : (int)sizeof(junk);
        if (!take(c, junk, part)) {
            return false;
        }
        n -= part;
    }
    return true;
}

// Reads the rest of a frame's header, of which `have` bytes are in h.
static bool read_header(h2core_t *c, uint8_t h[9], int have, frame_t *f)
{
    if (!take(c, h + have, 9 - have)) {
        return false;
    }
    f->len = h[0] << 16 | h[1] << 8 | h[2];
    f->type = h[3];
    f->flags = h[4];
    f->stream = get31(h + 5);
    return f->len <= FRAME_MAX;
}

// ---- HPACK: only the way to :status ----

// An integer whose first byte has `prefix` bits for it (RFC 7541, 5.1).
static bool hp_int(const uint8_t **p, const uint8_t *end, int prefix, uint32_t *out)
{
    if (*p >= end) {
        return false;
    }
    const uint32_t full = (1u << prefix) - 1;
    uint32_t v = *(*p)++ & full;
    if (v == full) {
        // Four more bytes at most: 2^28 is far more than any length we take.
        for (int shift = 0;; shift += 7) {
            if (*p >= end || shift > 21) {
                return false;
            }
            const uint8_t b = *(*p)++;
            v += (uint32_t)(b & 0x7f) << shift;
            if (!(b & 0x80)) {
                break;
            }
        }
    }
    *out = v;
    return true;
}

// A string: *s and *n are its bytes as sent. Moves *p past it.
static bool hp_string(const uint8_t **p, const uint8_t *end, bool *huffman, const uint8_t **s,
                      uint32_t *n)
{
    if (*p >= end) {
        return false;
    }
    *huffman = **p & 0x80;
    if (!hp_int(p, end, 7, n) || *n > (uint32_t)(end - *p)) {
        return false;
    }
    *s = *p;
    *p += *n;
    return true;
}

// The value of :status, which is three digits. -1 if it is not. Of the
// Huffman code only the digits are known here (RFC 7541, Appendix B): 0, 1
// and 2 are the 5-bit codes 0 to 2, and 3 to 9 the 6-bit codes 0x19 to 0x1f.
static int hp_status(const uint8_t *s, uint32_t n, bool huffman)
{
    int status = 0;
    if (!huffman) {
        if (n != 3) {
            return -1;
        }
        for (int i = 0; i < 3; i++) {
            if (s[i] < '0' || s[i] > '9') {
                return -1;
            }
            status = status * 10 + s[i] - '0';
        }
        return status >= 100 ? status : -1;
    }
    if (n < 2 || n > 3) { // three digits are 15 to 18 bits
        return -1;
    }
    uint32_t bits = 0;
    for (uint32_t i = 0; i < n; i++) {
        bits = bits << 8 | s[i];
    }
    int left = (int)n * 8;
    for (int i = 0; i < 3; i++) {
        if (left < 5) {
            return -1;
        }
        const uint32_t five = bits >> (left - 5) & 0x1f;
        if (five <= 2) {
            status = status * 10 + (int)five;
            left -= 5;
            continue;
        }
        const uint32_t six = left < 6 ? 0 : bits >> (left - 6) & 0x3f;
        if (six < 0x19 || six > 0x1f) {
            return -1;
        }
        status = status * 10 + (int)six - 0x19 + 3;
        left -= 6;
    }
    // What is left is padding: less than a byte, all ones.
    const uint32_t ones = (1u << left) - 1;
    return left < 8 && (bits & ones) == ones && status >= 100 ? status : -1;
}

// Finds :status in a header block, or in the first part of one. -1 if it is
// not there or the block is malformed. What comes after it is not looked at.
static int block_status(const uint8_t *p, int len)
{
    static const short known[] = {200, 204, 206, 304, 400, 404, 500};
    const uint8_t *const end = p + len;
    while (p < end) {
        const uint8_t b = *p;
        uint32_t index, n;
        if ((b & 0xe0) == 0x20) { // a new size for the table we do not keep
            if (!hp_int(&p, end, 5, &index)) {
                return -1;
            }
            continue;
        }
        const bool indexed = b & 0x80;
        // The three literal forms: "with indexing" has 6 bits of index,
        // "without" and "never" have 4. All mean the same to us.
        if (!hp_int(&p, end, indexed ? 7 : b & 0x40 ? 6 : 4, &index)) {
            return -1;
        }
        // After the 61 fixed entries comes the dynamic table, empty here.
        if (index > 61 || (indexed && index == 0)) {
            return -1;
        }
        const bool is_status = index >= 8 && index <= 14;
        if (indexed) {
            if (is_status) {
                return known[index - 8];
            }
            continue;
        }
        const uint8_t *s;
        bool huffman;
        // A name in letters is never :status in practice: every encoder uses
        // the fixed table for it. So it is skipped without a look.
        if (index == 0 && !hp_string(&p, end, &huffman, &s, &n)) {
            return -1;
        }
        if (!hp_string(&p, end, &huffman, &s, &n)) {
            return -1;
        }
        if (is_status) {
            return hp_status(s, n, huffman);
        }
    }
    return -1;
}

// ---- the frames that come ----

// Adds n bytes of a header block to c->buf. What does not fit is dropped: the
// status is at the start.
static bool take_block(h2core_t *c, int *have, int n)
{
    const int room = H2CORE_BUF - *have;
    const int keep = n < room ? n : room;
    if (!take(c, c->buf + *have, keep)) {
        return false;
    }
    *have += keep;
    return skip(c, n - keep);
}

// Reads the length of the padding, if the frame has it. *n is what the frame
// has left without it.
static bool take_padding(h2core_t *c, const frame_t *f, int *n, int *pad)
{
    uint8_t b = 0;
    *n = f->len;
    if (f->flags & PADDED) {
        if (f->len < 1 || !take(c, &b, 1)) {
            return false;
        }
        *n -= 1 + b;
    }
    *pad = b;
    return *n >= 0;
}

static bool on_headers(h2core_t *c, const frame_t *f)
{
    int n, pad, have = 0;
    if (f->stream == 0 || !take_padding(c, f, &n, &pad)) {
        return false;
    }
    if (f->flags & HAS_PRIORITY) {
        n -= 5;
        if (n < 0 || !skip(c, 5)) {
            return false;
        }
    }
    if (!take_block(c, &have, n) || !skip(c, pad)) {
        return false;
    }
    // The rest of the block, with no other frame in between.
    for (uint8_t flags = f->flags; !(flags & END_HEADERS);) {
        uint8_t h[9];
        frame_t more;
        if (!read_header(c, h, 0, &more) || more.type != CONTINUATION || more.stream != f->stream ||
            !take_block(c, &have, more.len)) {
            return false;
        }
        flags = more.flags;
    }
    if (f->stream != c->stream) {
        return true; // an old request, cancelled
    }
    const bool last = f->flags & END_STREAM;
    if (c->status) { // the trailers: they can only be the end
        c->done = last;
        return last;
    }
    const int status = block_status(c->buf, have);
    if (status < 0) {
        return false;
    }
    if (status < 200) { // 103 and the like: the answer is still to come
        return !last;
    }
    c->status = status;
    c->done = last;
    return true;
}

static bool send_cancel(h2core_t *c)
{
    uint8_t rst[13];
    put32(put_header(rst, 4, RST_STREAM, 0, c->stream), ERROR_CANCEL);
    c->unsent = 0; // nothing may follow it on this stream
    return send_all(c, rst, sizeof(rst));
}

static uint8_t *put_window_update(uint8_t *p, uint32_t stream, int *owed)
{
    p = put_header(p, 4, WINDOW_UPDATE, 0, stream);
    put32(p, (uint32_t)*owed);
    *owed = 0;
    return p + 4;
}

static bool on_data(h2core_t *c, const frame_t *f)
{
    int n, pad;
    if (f->stream == 0 || !take_padding(c, f, &n, &pad)) {
        return false;
    }
    const bool ours = f->stream == c->stream;
    if (ours && !c->status) {
        return false; // a body before its headers
    }
    if (ours && n > c->cap - c->len) {
        // It does not fit: the rest is not wanted.
        c->too_long = c->done = true;
        if (!send_cancel(c) || !skip(c, n)) {
            return false;
        }
    } else if (ours) {
        if (!take(c, c->out + c->len, n)) {
            return false;
        }
        c->len += n;
        c->done = f->flags & END_STREAM;
    } else if (!skip(c, n)) {
        return false;
    }
    if (!skip(c, pad)) {
        return false;
    }
    // The padding counts too, and so does the DATA of a cancelled request.
    uint8_t up[26], *p = up;
    c->conn_owed += f->len;
    if (c->conn_owed >= WINDOW_CHUNK) {
        p = put_window_update(p, 0, &c->conn_owed);
    }
    if (ours && !c->done) {
        c->stream_owed += f->len;
        if (c->stream_owed >= WINDOW_CHUNK) {
            p = put_window_update(p, c->stream, &c->stream_owed);
        }
    }
    return p == up || send_all(c, up, (int)(p - up));
}

static bool on_settings(h2core_t *c, const frame_t *f)
{
    if (f->stream != 0 || f->len % 6 || ((f->flags & ACK) && f->len)) {
        return false;
    }
    if (f->flags & ACK) {
        return true;
    }
    for (int n = f->len; n > 0; n -= 6) {
        uint8_t p[6];
        if (!take(c, p, 6)) {
            return false;
        }
        const int id = p[0] << 8 | p[1];
        const uint32_t v = get32(p + 2);
        if (id == INITIAL_WINDOW_SIZE) {
            if (v > WINDOW_MAX) {
                return false;
            }
            // The window of a body under way moves by the difference, even
            // below 0. That of a closed stream is of no use any more.
            if (c->unsent) {
                c->stream_window += (int64_t)v - c->first_window;
                if (c->stream_window > WINDOW_MAX) {
                    return false;
                }
            }
            c->first_window = v;
        } else if (id == MAX_FRAME_SIZE && (v < 16384 || v > 16777215)) {
            return false;
        }
        // The others change nothing for us: see request() for the table.
    }
    uint8_t answer[9];
    put_header(answer, 0, SETTINGS, ACK, 0);
    return send_all(c, answer, sizeof(answer));
}

static bool on_window_update(h2core_t *c, const frame_t *f)
{
    uint8_t p[4];
    if (f->len != 4 || !take(c, p, 4)) {
        return false;
    }
    if (f->stream != 0 && (f->stream != c->stream || c->unsent == 0)) {
        return true; // for a stream on which we have nothing more to send
    }
    int64_t *const window = f->stream ? &c->stream_window : &c->conn_window;
    const uint32_t step = get31(p);
    *window += step;
    return step > 0 && *window <= WINDOW_MAX;
}

// Reads the payload of a frame and does what it asks. False when the
// connection is of no more use, or our request failed.
static bool on_frame(h2core_t *c, const frame_t *f)
{
    uint8_t p[8], answer[17];
    switch (f->type) {
        case DATA:
            return on_data(c, f);
        case HEADERS:
            return on_headers(c, f);
        case RST_STREAM:
            return f->stream != 0 && f->len == 4 && skip(c, 4) && f->stream != c->stream;
        case SETTINGS:
            return on_settings(c, f);
        case WINDOW_UPDATE:
            return on_window_update(c, f);
        case PING:
            if (f->stream != 0 || f->len != 8 || !take(c, p, 8)) {
                return false;
            }
            memcpy(put_header(answer, 8, PING, ACK, 0), p, 8);
            return (f->flags & ACK) || send_all(c, answer, 17);
        case GOAWAY:
            if (f->stream != 0 || f->len < 8 || !take(c, p, 8) || !skip(c, f->len - 8)) {
                return false;
            }
            c->goaway = true;
            return c->stream <= get31(p); // else our request was not looked at
        case PUSH_PROMISE:                // we said no push
        case CONTINUATION:                // with no HEADERS before it
            return false;
        default: // PRIORITY and unknown ones
            return skip(c, f->len);
    }
}

static bool in_time(h2core_t *c)
{
    return c->io.now_ms(c->io.io) < c->until;
}

// Handles one frame if there is one, without waiting for it to begin. Returns
// 1 if there was, 0 if not, -1 as the false of on_frame. The caller looks at
// the deadline first.
static int poll_frame(h2core_t *c)
{
    uint8_t h[9];
    frame_t f;
    const int r = c->io.read(c->io.io, h, sizeof(h), 0);
    if (r == 0) {
        return 0;
    }
    const bool ok = r > 0 && r <= (int)sizeof(h) && read_header(c, h, r, &f) && on_frame(c, &f);
    return ok ? 1 : -1;
}

// Handles what came while nobody asked, without waiting for more.
static bool drain(h2core_t *c)
{
    int came = 1;
    while (came > 0 && in_time(c)) {
        came = poll_frame(c);
    }
    return came >= 0;
}

// ---- the body we send ----

// How many bytes of it can go now. 0: none are left, or a window is shut, or
// the server said no (a 413 and the like) before it had them all. After a 2xx
// it may still be reading, and may need the rest to end its answer.
static int may_send(const h2core_t *c)
{
    int64_t n = c->unsent < DATA_MAX ? c->unsent : DATA_MAX;
    n = n < c->conn_window ? n : c->conn_window;
    n = n < c->stream_window ? n : c->stream_window;
    return n > 0 && c->status < 300 ? (int)n : 0;
}

// Sends the next n bytes of it as one DATA frame. `end` is where the body ends.
static bool send_data(h2core_t *c, const uint8_t *end, int n)
{
    const uint8_t *const from = end - c->unsent;
    c->unsent -= n;
    c->conn_window -= n;
    c->stream_window -= n;
    uint8_t h[9];
    put_header(h, n, DATA, c->unsent ? 0 : END_STREAM, c->stream);
    return send_all(c, h, sizeof(h)) && send_all(c, from, n);
}

// ---- the request ----

typedef struct {
    uint8_t *p, *end;
    bool ok;
} out_t;

static void put_byte(out_t *o, uint8_t b)
{
    if (o->p < o->end) {
        *o->p++ = b;
    } else {
        o->ok = false;
    }
}

// An HPACK integer. `first` has the bits above the prefix.
static void put_int(out_t *o, uint8_t first, int prefix, size_t v)
{
    const size_t full = (1u << prefix) - 1;
    if (v < full) {
        put_byte(o, (uint8_t)(first | v));
        return;
    }
    put_byte(o, (uint8_t)(first | full));
    for (v -= full; v >= 128; v >>= 7) {
        put_byte(o, (uint8_t)(v | 0x80));
    }
    put_byte(o, (uint8_t)v);
}

static void put_string(out_t *o, const char *s)
{
    const size_t n = strlen(s);
    put_int(o, 0, 7, n); // not Huffman-coded
    if (!o->ok || n > (size_t)(o->end - o->p)) {
        o->ok = false;
        return;
    }
    memcpy(o->p, s, n);
    o->p += n;
}

// A field the server must not index, with its name from the fixed table.
static void put_field(out_t *o, int name, const char *value)
{
    put_int(o, 0x00, 4, (size_t)name);
    put_string(o, value);
}

static void put_length(out_t *o, int name, int v)
{
    char s[12];
    char *p = s + sizeof(s) - 1;
    *p = 0;
    do {
        *--p = (char)('0' + v % 10);
        v /= 10;
    } while (v > 0);
    put_field(o, name, p);
}

bool h2core_start(h2core_t *c, const h2_io_t *io, const char *host)
{
    memset(c, 0, sizeof(*c));
    c->io = *io;
    c->next_stream = 1;
    c->conn_window = c->first_window = WINDOW_START;
    const size_t n = strlen(host);
    if (n >= sizeof(c->host)) {
        c->dead = true;
        return false;
    }
    memcpy(c->host, host, n);
    // The preface, then SETTINGS: HEADER_TABLE_SIZE = 0 and ENABLE_PUSH = 0.
    static const uint8_t hello[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n"
                                   "\x00\x00\x0c\x04\x00\x00\x00\x00\x00"
                                   "\x00\x01\x00\x00\x00\x00"
                                   "\x00\x02\x00\x00\x00\x00";
    c->dead = !send_all(c, hello, sizeof(hello) - 1);
    return !c->dead;
}

// A GET if `type` is NULL, else a POST.
static int request(h2core_t *c, const char *path, const char *header, const char *value,
                   const char *type, const uint8_t *body, int body_len, char *out, int cap,
                   int timeout_ms, int *len)
{
    if (c->dead) {
        return -1;
    }
    // Little time for the old frames: a kept connection that stopped in the
    // middle of one must not use up the time of the request.
    const int64_t start = c->io.now_ms(c->io.io);
    c->until = start + (timeout_ms < DRAIN_MS ? timeout_ms : DRAIN_MS);
    if (!drain(c) || c->goaway || c->next_stream > 0x7fffffff) {
        c->dead = true;
        return -1;
    }
    out_t o = {c->buf + 9, c->buf + sizeof(c->buf), true};
    // Our table has size 0 too. Said in each request, because a server that
    // lowers the size may insist on hearing it (RFC 9113, 4.3.1), and this
    // way its SETTINGS need no look.
    put_byte(&o, 0x20);
    put_byte(&o, type ? 0x83 : 0x82); // :method POST or GET
    put_byte(&o, 0x87);               // :scheme https
    put_field(&o, 1, c->host);
    put_field(&o, 4, path);
    put_field(&o, 58, USER_AGENT);
    if (type) {
        put_field(&o, 31, type);
        put_length(&o, 28, body_len);
    }
    if (header) {
        put_byte(&o, 0x10); // never indexed, by anybody: it carries a secret
        put_string(&o, header);
        put_string(&o, value);
    }
    if (!o.ok) {
        return -1; // too long, and nothing was sent
    }
    const int size = (int)(o.p - c->buf);
    put_header(c->buf, size - 9, HEADERS, END_HEADERS | (body_len ? 0 : END_STREAM),
               c->next_stream);
    c->stream = c->next_stream;
    c->next_stream += 2;
    c->status = c->len = c->stream_owed = 0;
    c->stream_window = c->first_window;
    c->unsent = body_len;
    c->out = out;
    c->cap = cap;
    c->done = c->too_long = false;
    c->until = start + timeout_ms;
    bool ok = send_all(c, c->buf, size);
    while (ok && !c->done) {
        const int n = may_send(c);
        if (n > 0) { // but first what came: it can change the windows, or be the answer
            const int came = in_time(c) ? poll_frame(c) : -1;
            ok = came > 0 || (came == 0 && send_data(c, body + body_len, n));
            continue;
        }
        uint8_t h[9];
        frame_t f;
        ok = read_header(c, h, 0, &f) && on_frame(c, &f);
    }
    if (ok && c->unsent) {
        ok = send_cancel(c); // the whole answer came before the whole body went
    }
    c->stream = 0;
    c->dead = !ok || c->goaway;
    // The whole answer may be here even if the connection broke just after:
    // done says so.
    if (!c->done) {
        return -1;
    }
    *len = c->len;
    return c->too_long ? -2 : c->status;
}

int h2core_get(h2core_t *c, const char *path, const char *header, const char *value, char *out,
               int cap, int timeout_ms, int *len)
{
    *len = 0;
    return request(c, path, header, value, NULL, NULL, 0, out, cap, timeout_ms, len);
}

int h2core_post(h2core_t *c, const char *path, const char *header, const char *value,
                const char *type, const uint8_t *body, int body_len, char *out, int cap,
                int timeout_ms, int *len)
{
    *len = 0;
    if (!type || body_len < 0 || body_len > H2CORE_BODY_MAX || (body_len > 0 && !body)) {
        return -1;
    }
    return request(c, path, header, value, type, body, body_len, out, cap, timeout_ms, len);
}
