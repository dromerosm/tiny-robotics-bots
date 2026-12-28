#include "sctp.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include <stdio.h>
#include <string.h>

#define PORT    5000
#define PKT     1200  // largest packet sent (fits the DTLS record and any path)
#define MSG_MAX 65536 // largest message taken (the SDP says so with a=max-message-size)
#define RX_SIZE                                                                                    \
    (MSG_MAX + 4)   // the reassembly area: one byte more for the zero after a message, aligned
#define QLEN    8   // DATA chunks sent and not yet acknowledged
#define RTO_MIN 400 // ms
#define RTO_MAX 4000

enum { CLOSED, COOKIE_WAIT, COOKIE_ECHOED, UP };
enum {
    DATA = 0,
    INIT = 1,
    INIT_ACK = 2,
    SACK = 3,
    HB = 4,
    HB_ACK = 5,
    ABORT = 6,
    SHUTDOWN = 7,
    SHUTDOWN_ACK = 8,
    COOKIE_ECHO = 10,
    COOKIE_ACK = 11,
    SHUTDOWN_DONE = 14
};
enum { PPID_DCEP = 50, PPID_TEXT = 51, PPID_BIN = 53, PPID_TEXT0 = 56, PPID_BIN0 = 57 };

static struct {
    int st, opened, sent_open;
    uint32_t my_tag, peer_tag, tsn, peer_cum;
    uint16_t ssn;
    uint8_t my_cookie[8], *cookie; // ours (checked in COOKIE-ECHO); theirs (echoed back)
    int cookie_n;
    int64_t t_rtx;
    int rto;
    char label[32];
    sctp_out_t out;
    sctp_msg_t msg;
    uint8_t *mem, *pkt, *rx; // one PSRAM block: packet being built, reassembly, queue
    int pn, rx_n, rx_drop;
    uint32_t rx_ppid;
    struct {
        uint32_t tsn;
        int n;
        uint8_t *c;
    } q[QLEN];
    int nq;
    int in_pkts, in_msgs, rtx, gaps, bad;
} s;

static uint32_t crc_tab[16]; // CRC32c (Castagnoli), a nibble at a time

static uint32_t crc32c(const uint8_t *p, int n)
{
    uint32_t c = 0xffffffff;
    while (n--) {
        c ^= *p++;
        c = c >> 4 ^ crc_tab[c & 15];
        c = c >> 4 ^ crc_tab[c & 15];
    }
    return ~c;
}

static void put16(uint8_t *p, int v)
{
    p[0] = v >> 8;
    p[1] = v;
}
static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}
static uint16_t g16(const uint8_t *p)
{
    return p[0] << 8 | p[1];
}
static uint32_t g32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}
static int after(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) > 0;
}

static void begin(uint32_t tag)
{
    put16(s.pkt, PORT);
    put16(s.pkt + 2, PORT);
    put32(s.pkt + 4, tag);
    s.pn = 12;
}

static int chunk(int type, int flags, const uint8_t *a, int na, const uint8_t *b, int nb)
{
    int len = 4 + na + nb, pad = (4 - len % 4) % 4;
    if (s.pn + len + pad > PKT)
        return -1;
    uint8_t *c = s.pkt + s.pn;
    c[0] = type;
    c[1] = flags;
    put16(c + 2, len);
    if (na)
        memcpy(c + 4, a, na);
    if (nb)
        memcpy(c + 4 + na, b, nb);
    memset(c + len, 0, pad);
    s.pn += len + pad;
    return 0;
}

static void flush(void)
{
    if (s.pn <= 12)
        return;
    memset(s.pkt + 8, 0, 4);
    uint32_t c = crc32c(s.pkt, s.pn);
    s.pkt[8] = c;
    s.pkt[9] = c >> 8;
    s.pkt[10] = c >> 16;
    s.pkt[11] = c >> 24; // little endian (RFC 9260 B)
    s.out(s.pkt, s.pn);
    s.pn = 12;
}

// INIT and INIT-ACK carry the same fields: our tag, window, streams, first TSN; INIT-ACK adds our
// cookie.
static void send_init(int type)
{
    uint8_t v[16 + 12];
    put32(v, s.my_tag);
    put32(v + 4, MSG_MAX); // a_rwnd: what one reassembled message can take
    put16(v + 8, 65535);
    put16(v + 10, 65535);
    put32(v + 12, s.tsn);
    int n = 16;
    if (type == INIT_ACK) { // State Cookie parameter
        put16(v + 16, 7);
        put16(v + 18, 12);
        memcpy(v + 20, s.my_cookie, 8);
        n += 12;
    }
    begin(type == INIT ? 0 : s.peer_tag);
    chunk(type, 0, v, n, NULL, 0);
    flush();
}

static void send_sack(void)
{
    uint8_t v[12];
    put32(v, s.peer_cum);
    put32(v + 4, MSG_MAX);
    put32(v + 8, 0); // no gap blocks, no duplicates
    begin(s.peer_tag);
    chunk(SACK, 0, v, 12, NULL, 0);
    flush();
}

// Queues and sends one DATA chunk (B and E: never fragmented on the way out).
static int send_data(uint32_t ppid, const uint8_t *m, int n)
{
    if (s.nq == QLEN || 16 + n + 12 + 4 > PKT)
        return -1;
    uint8_t *c = s.q[s.nq].c;
    int len = 16 + n;
    c[0] = DATA;
    c[1] = 0x03;
    put16(c + 2, len);
    put32(c + 4, s.tsn);
    put16(c + 8, 0); // stream 0
    put16(c + 10, s.ssn++);
    put32(c + 12, ppid);
    if (n)
        memcpy(c + 16, m, n);
    memset(c + len, 0, (4 - len % 4) % 4);
    s.q[s.nq].tsn = s.tsn++;
    s.q[s.nq].n = len + (4 - len % 4) % 4;
    if (!s.nq)
        s.t_rtx = esp_timer_get_time() + s.rto * 1000LL;
    s.nq++;
    begin(s.peer_tag);
    memcpy(s.pkt + 12, c, s.q[s.nq - 1].n);
    s.pn = 12 + s.q[s.nq - 1].n;
    flush();
    return 0;
}

static void up(void)
{
    s.st = UP;
    if (!s.sent_open) { // DATA_CHANNEL_OPEN: reliable, ordered, priority 256, no protocol
        uint8_t o[12 + sizeof s.label];
        int ln = strlen(s.label);
        o[0] = 0x03;
        o[1] = 0x00;
        put16(o + 2, 256);
        put32(o + 4, 0);
        put16(o + 8, ln);
        put16(o + 10, 0);
        memcpy(o + 12, s.label, ln);
        s.sent_open = send_data(PPID_DCEP, o, 12 + ln) == 0;
    }
}

static void deliver(void)
{
    s.in_msgs++;
    if (s.rx_ppid == PPID_DCEP) {
        if (s.rx_n >= 1 && s.rx[0] == 0x02)
            s.opened = 1;                          // DATA_CHANNEL_ACK
        else if (s.rx_n >= 1 && s.rx[0] == 0x03) { // the peer opened one: acknowledge it
            uint8_t ack = 0x02;
            send_data(PPID_DCEP, &ack, 1);
        }
        return;
    }
    int bin = s.rx_ppid == PPID_BIN || s.rx_ppid == PPID_BIN0;
    int n = s.rx_ppid == PPID_TEXT0 || s.rx_ppid == PPID_BIN0 ? 0 : s.rx_n;
    s.rx[n] = 0; // text ends with a zero in place: no copy to make a string
    s.msg(s.rx, n, bin);
}

static void data_in(const uint8_t *c, int len)
{
    if (len < 16)
        return;
    uint32_t tsn = g32(c + 4);
    if (tsn != s.peer_cum + 1) { // a duplicate (acknowledged again below) or a gap (dropped)
        if (after(tsn, s.peer_cum))
            s.gaps++;
        return;
    }
    s.peer_cum = tsn;
    int flags = c[1], n = len - 16;
    if (flags & 2) {
        s.rx_n = 0;
        s.rx_drop = 0;
        s.rx_ppid = g32(c + 12);
    }
    if (s.rx_n + n > MSG_MAX)
        s.rx_drop = 1;
    else {
        memcpy(s.rx + s.rx_n, c + 16, n);
        s.rx_n += n;
    }
    if ((flags & 1) && !s.rx_drop)
        deliver();
}

static void sack_in(const uint8_t *c, int len)
{
    if (len < 16)
        return;
    uint32_t cum = g32(c + 4);
    int k = 0;
    for (int i = 0; i < s.nq; i++) {
        if (after(s.q[i].tsn, cum)) {
            if (k != i) {
                uint8_t *t = s.q[k].c;
                s.q[k] = s.q[i];
                s.q[i].c = t;
            }
            k++;
        }
    }
    if (k < s.nq) {
        s.rto = RTO_MIN;
        s.t_rtx = esp_timer_get_time() + s.rto * 1000LL;
    }
    s.nq = k;
}

// INIT or INIT-ACK from the peer: its tag, first TSN and (INIT-ACK) cookie. Taken only before the
// association is up: an INIT-ACK only in COOKIE_WAIT, an INIT only while not UP (a late copy must
// not rewind peer_cum). An INIT once UP (a restart, RFC 9260 5.2.2) is ignored: the channel lives
// as long as one call.
static void init_in(int type, const uint8_t *c, int len)
{
    if (len < 20)
        return;
    if (type == INIT) {
        if (s.st == UP)
            return;
        s.peer_tag = g32(c + 4);
        s.peer_cum = g32(c + 16) - 1;
        send_init(INIT_ACK);
        return;
    }
    if (s.st != COOKIE_WAIT)
        return;
    for (int i = 20; i + 4 <= len;) {
        int pt = g16(c + i), pl = g16(c + i + 2);
        if (pl < 4 || i + pl > len)
            break;
        if (pt == 7 && pl - 4 <= 512) {
            s.peer_tag = g32(c + 4);
            s.peer_cum = g32(c + 16) - 1;
            memcpy(s.cookie, c + i + 4, pl - 4);
            s.cookie_n = pl - 4;
            s.st = COOKIE_ECHOED;
            begin(s.peer_tag);
            chunk(COOKIE_ECHO, 0, s.cookie, s.cookie_n, NULL, 0);
            flush();
            s.t_rtx = esp_timer_get_time() + s.rto * 1000LL;
            return;
        }
        i += (pl + 3) & ~3;
    }
}

void sctp_input(const uint8_t *p, int n)
{
    if (!s.mem || n < 16 || g16(p) != PORT || g16(p + 2) != PORT) {
        s.bad++;
        return;
    }
    uint32_t got = p[8] | p[9] << 8 | p[10] << 16 | (uint32_t)p[11] << 24;
    uint8_t h[12];
    memcpy(h, p, 12);
    memset(h + 8, 0, 4);
    uint32_t c = ~0u; // CRC over the header with a zero checksum, then the chunks
    for (int i = 0; i < 12; i++) {
        c ^= h[i];
        c = c >> 4 ^ crc_tab[c & 15];
        c = c >> 4 ^ crc_tab[c & 15];
    }
    for (int i = 12; i < n; i++) {
        c ^= p[i];
        c = c >> 4 ^ crc_tab[c & 15];
        c = c >> 4 ^ crc_tab[c & 15];
    }
    if (~c != got) {
        s.bad++;
        return;
    }
    uint32_t tag = g32(p + 4);
    s.in_pkts++;
    int had_data = 0;
    for (int i = 12; i + 4 <= n;) {
        const uint8_t *k = p + i;
        int type = k[0], len = g16(k + 2);
        if (len < 4 || i + len > n)
            break;
        // Every chunk but INIT must carry our tag (ABORT may carry theirs, with its T flag).
        if (type == INIT ? tag != 0
                         : tag != s.my_tag && !(type == ABORT && (k[1] & 1) && tag == s.peer_tag)) {
            s.bad++;
            return;
        }
        switch (type) {
            case DATA:
                if (s.st == UP) {
                    data_in(k, len);
                    had_data = 1;
                }
                break;
            case INIT:
            case INIT_ACK:
                init_in(type, k, len);
                break;
            case COOKIE_ECHO:
                if (len - 4 == 8 && !memcmp(k + 4, s.my_cookie, 8)) {
                    begin(s.peer_tag);
                    chunk(COOKIE_ACK, 0, NULL, 0, NULL, 0);
                    flush();
                    if (s.st != UP)
                        up();
                }
                break;
            case COOKIE_ACK:
                if (s.st == COOKIE_ECHOED)
                    up();
                break;
            case SACK:
                sack_in(k, len);
                break;
            case HB:
                begin(s.peer_tag);
                chunk(HB_ACK, 0, k + 4, len - 4, NULL, 0);
                flush();
                break;
            case ABORT:
                s.st = CLOSED;
                s.opened = 0;
                return;
            case SHUTDOWN:
                begin(s.peer_tag);
                chunk(SHUTDOWN_ACK, 0, NULL, 0, NULL, 0);
                flush();
                s.st = CLOSED;
                s.opened = 0;
                return;
            default:
                break; // HEARTBEAT-ACK, ERROR, RE-CONFIG, FORWARD-TSN...: nothing to do here
        }
        i += (len + 3) & ~3;
    }
    if (had_data)
        send_sack();
}

void sctp_tick(void)
{
    if (!s.mem || s.st == CLOSED || (s.st == UP && !s.nq))
        return;
    int64_t now = esp_timer_get_time();
    if (now < s.t_rtx)
        return;
    if (s.st == COOKIE_WAIT)
        send_init(INIT);
    else if (s.st == COOKIE_ECHOED) {
        begin(s.peer_tag);
        chunk(COOKIE_ECHO, 0, s.cookie, s.cookie_n, NULL, 0);
        flush();
    } else { // resend what is not acknowledged, one chunk per packet
        for (int i = 0; i < s.nq; i++) {
            begin(s.peer_tag);
            memcpy(s.pkt + 12, s.q[i].c, s.q[i].n);
            s.pn = 12 + s.q[i].n;
            flush();
            s.rtx++;
        }
    }
    s.rto = s.rto * 2 > RTO_MAX ? RTO_MAX : s.rto * 2;
    s.t_rtx = now + s.rto * 1000LL;
}

int sctp_send(const char *m, int n)
{
    if (!s.mem || s.st != UP || !s.sent_open)
        return -1;
    return n ? send_data(PPID_TEXT, (const uint8_t *)m, n)
             : send_data(PPID_TEXT0, (const uint8_t *)" ", 1);
}

int sctp_open(void)
{
    return s.mem && s.st == UP && s.opened;
}

void sctp_stats(char *line, int size)
{
    snprintf(line, size, "dc=%s in=%d msgs=%d rtx=%d gap=%d bad=%d",
             !s.mem       ? "off"
             : s.opened   ? "open"
             : s.st == UP ? "up"
             : s.st       ? "connecting"
                          : "closed",
             s.in_pkts, s.in_msgs, s.rtx, s.gaps, s.bad);
}

int sctp_start(const char *label, sctp_out_t out, sctp_msg_t msg)
{
    sctp_stop();
    for (int i = 0; i < 16; i++) {
        uint32_t c = i;
        for (int k = 0; k < 4; k++)
            c = c >> 1 ^ (0x82f63b78 & -(c & 1));
        crc_tab[i] = c;
    }
    s.mem = heap_caps_malloc(PKT + RX_SIZE + QLEN * PKT + 512, MALLOC_CAP_SPIRAM);
    if (!s.mem)
        return -1;
    s.pkt = s.mem;
    s.rx = s.mem + PKT;
    for (int i = 0; i < QLEN; i++)
        s.q[i].c = s.rx + RX_SIZE + i * PKT;
    s.cookie = s.rx + RX_SIZE + QLEN * PKT;
    strlcpy(s.label, label, sizeof s.label);
    s.out = out;
    s.msg = msg;
    do
        s.my_tag = esp_random();
    while (!s.my_tag);
    s.tsn = esp_random();
    esp_fill_random(s.my_cookie, sizeof s.my_cookie);
    s.rto = RTO_MIN;
    s.st = COOKIE_WAIT;
    send_init(INIT);
    s.t_rtx = esp_timer_get_time() + s.rto * 1000LL;
    return 0;
}

void sctp_stop(void)
{
    if (s.mem && s.st == UP) { // tell the peer, without waiting
        begin(s.peer_tag);
        chunk(ABORT, 0, NULL, 0, NULL, 0);
        flush();
    }
    heap_caps_free(s.mem);
    memset(&s, 0, sizeof s);
}
