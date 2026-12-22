// Host unit tests for evo-06-video's sctp.c (one WebRTC data channel over SCTP, RFC
// 8831/8832/9260). A fake peer here does the handshake, opens the channel, sends whole and
// fragmented messages, and checks retransmission, then many mutated packets with a valid checksum
// reach the chunk parser. Run with scripts/test-host.sh (AddressSanitizer and
// UndefinedBehaviorSanitizer).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_random.h"
#include "esp_timer.h"
uint32_t shim_rand_state = 0x9e3779b9;
int64_t shim_now_us = 1000000;
#include "../../cores3-lite/evo-06-video/main/sctp.c"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

// --- What the board sends: kept for the test to read ---

#define OUTS 64
static uint8_t outs[OUTS][PKT];
static int out_n[OUTS], nouts;

static int out(const uint8_t *p, int n)
{
    CHECK(n <= PKT, "no packet over PKT");
    memcpy(outs[nouts % OUTS], p, n); // a ring: the last OUTS packets, nouts counts them all
    out_n[nouts++ % OUTS] = n;
    return 0;
}

static char got[MSG_MAX + 8];
static int got_n = -1, got_bin, nmsgs;

static void msg(uint8_t *m, int n, int binary)
{
    CHECK(m[n] == 0, "a message ends with a zero");
    if (n < (int)sizeof got)
        memcpy(got, m, n + 1);
    got_n = n;
    got_bin = binary;
    nmsgs++;
}

// The last packet out and its first chunk.
static const uint8_t *last(void)
{
    return nouts ? outs[(nouts - 1) % OUTS] : NULL;
}
static int last_type(void)
{
    return nouts && out_n[(nouts - 1) % OUTS] > 12 ? last()[12] : -1;
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int crc_ok(const uint8_t *p, int n)
{
    uint8_t c[PKT];
    memcpy(c, p, n);
    memset(c + 8, 0, 4);
    uint32_t v = crc32c(c, n);
    return p[8] == (uint8_t)v && p[9] == (uint8_t)(v >> 8) && p[10] == (uint8_t)(v >> 16) &&
           p[11] == (uint8_t)(v >> 24);
}

// --- The fake peer ---

static uint8_t pk[70000];
static int pn;
static uint32_t peer_tag = 0x11223344, peer_tsn = 1000, board_tag, board_tsn;

static void p_begin(uint32_t tag)
{
    put16(pk, PORT);
    put16(pk + 2, PORT);
    put32(pk + 4, tag);
    put32(pk + 8, 0);
    pn = 12;
}

static void p_chunk(int type, int flags, const uint8_t *v, int n)
{
    pk[pn] = (uint8_t)type;
    pk[pn + 1] = (uint8_t)flags;
    put16(pk + pn + 2, 4 + n);
    if (n)
        memcpy(pk + pn + 4, v, n);
    int len = 4 + n;
    memset(pk + pn + len, 0, (4 - len % 4) % 4);
    pn += len + (4 - len % 4) % 4;
}

static void p_send(void)
{
    uint32_t c = crc32c(pk, pn);
    pk[8] = (uint8_t)c;
    pk[9] = (uint8_t)(c >> 8);
    pk[10] = (uint8_t)(c >> 16);
    pk[11] = (uint8_t)(c >> 24);
    sctp_input(pk, pn);
}

static void p_data(uint32_t tsn, int flags, uint32_t ppid, const void *m, int n)
{
    uint8_t v[16 + 1200];
    put32(v, tsn);
    put16(v + 4, 0);
    put16(v + 6, 0);
    put32(v + 8, ppid);
    memcpy(v + 12, m, n);
    p_begin(board_tag);
    p_chunk(DATA, flags, v, 12 + n);
    p_send();
}

static void p_sack(uint32_t cum)
{
    uint8_t v[12];
    put32(v, cum);
    put32(v + 4, 65536);
    put32(v + 8, 0);
    p_begin(board_tag);
    p_chunk(SACK, 0, v, 12);
    p_send();
}

// The handshake up to an open channel. Returns 1 when every step was as expected.
static int connect(void)
{
    nouts = 0;
    CHECK(sctp_start("oai-events", out, msg) == 0, "start");
    CHECK(last_type() == INIT && rd32(last() + 4) == 0, "INIT goes out with tag 0");
    CHECK(crc_ok(last(), out_n[(nouts - 1) % OUTS]), "INIT has a valid CRC32c");
    board_tag = rd32(last() + 16);
    board_tsn = rd32(last() + 28);

    uint8_t v[16 + 4 + 16];
    put32(v, peer_tag);
    put32(v + 4, 65536);
    put16(v + 8, 1024);
    put16(v + 10, 1024);
    put32(v + 12, peer_tsn);
    put16(v + 16, 7); // State Cookie
    put16(v + 18, 4 + 16);
    memcpy(v + 20, "the peer cookie!", 16);
    p_begin(board_tag);
    p_chunk(INIT_ACK, 0, v, sizeof v);
    p_send();
    CHECK(last_type() == COOKIE_ECHO && rd32(last() + 4) == peer_tag &&
              !memcmp(last() + 16, "the peer cookie!", 16),
          "COOKIE-ECHO carries the peer's cookie and tag");

    p_begin(board_tag);
    p_chunk(COOKIE_ACK, 0, NULL, 0);
    p_send();
    const uint8_t *d = last();
    CHECK(last_type() == DATA && rd32(d + 12 + 4) == board_tsn && rd32(d + 12 + 12) == PPID_DCEP &&
              d[12 + 16] == 0x03 && !memcmp(d + 12 + 16 + 12, "oai-events", 10),
          "DATA_CHANNEL_OPEN with the label goes out");
    CHECK(!sctp_open(), "not open before the peer's ACK");

    p_sack(board_tsn);
    uint8_t ack = 0x02;
    p_data(peer_tsn, 3, PPID_DCEP, &ack, 1);
    CHECK(last_type() == SACK && rd32(last() + 16) == peer_tsn,
          "the board acknowledges the DCEP ACK");
    CHECK(sctp_open(), "the channel is open");
    return sctp_open();
}

static void test_handshake_and_messages(void)
{
    if (!connect())
        return;
    uint32_t tsn = peer_tsn + 1;
    p_data(tsn++, 3, PPID_TEXT, "hello", 5);
    CHECK(nmsgs == 1 && got_n == 5 && !strcmp(got, "hello") && !got_bin, "a text message");

    p_data(tsn++, 2, PPID_TEXT, "one ", 4);  // B
    p_data(tsn++, 0, PPID_TEXT, "two ", 4);  // middle
    p_data(tsn++, 1, PPID_TEXT, "three", 5); // E
    CHECK(nmsgs == 2 && !strcmp(got, "one two three"), "a message in three fragments");

    p_data(tsn + 1, 3, PPID_TEXT, "later", 5); // a gap: dropped, left to the peer to resend
    CHECK(nmsgs == 2 && s.gaps == 1, "a packet after a gap is dropped");
    p_data(tsn - 1, 3, PPID_TEXT, "again", 5); // a duplicate: acknowledged, not delivered twice
    CHECK(nmsgs == 2, "a duplicate is not delivered");
    p_data(tsn++, 3, PPID_TEXT0, " ", 1);
    CHECK(nmsgs == 3 && got_n == 0, "an empty text message (PPID 56)");
    p_data(tsn++, 3, PPID_BIN, "\x01\x02", 2);
    CHECK(nmsgs == 4 && got_bin && got_n == 2, "a binary message");

    int before = nouts;
    CHECK(sctp_send("hi", 2) == 0, "the board sends a message");
    const uint8_t *d = last();
    CHECK(nouts == before + 1 && last_type() == DATA && rd32(d + 12 + 12) == PPID_TEXT &&
              !memcmp(d + 12 + 16, "hi", 2),
          "a DATA chunk with PPID 51");
    uint32_t sent_tsn = rd32(d + 12 + 4);

    // Not acknowledged: resent after the RTO, then the timer doubles.
    before = nouts;
    shim_now_us += 300 * 1000;
    sctp_tick();
    CHECK(nouts == before, "nothing resent before the RTO");
    shim_now_us += 200 * 1000;
    sctp_tick();
    CHECK(nouts == before + 1 && rd32(last() + 12 + 4) == sent_tsn && s.rtx == 1,
          "resent once after the RTO");
    p_sack(sent_tsn);
    shim_now_us += 10 * 1000 * 1000;
    before = nouts;
    sctp_tick();
    CHECK(nouts == before && s.nq == 0, "acknowledged: nothing left to resend");

    // HEARTBEAT: echoed back as HEARTBEAT-ACK with the same info.
    uint8_t hb[12] = {0, 1, 0, 12, 'p', 'i', 'n', 'g', '1', '2', '3', '4'};
    p_begin(board_tag);
    p_chunk(HB, 0, hb, sizeof hb);
    p_send();
    CHECK(last_type() == HB_ACK && !memcmp(last() + 16, hb, sizeof hb), "HEARTBEAT is echoed");

    // A bad CRC or a wrong tag is ignored.
    int bad = s.bad;
    p_begin(board_tag);
    p_chunk(HB, 0, hb, sizeof hb);
    uint32_t c = crc32c(pk, pn) ^ 1;
    put32(pk + 8, c);
    before = nouts;
    sctp_input(pk, pn);
    CHECK(nouts == before && s.bad == bad + 1, "a wrong CRC32c is dropped");
    p_begin(board_tag ^ 1);
    p_chunk(HB, 0, hb, sizeof hb);
    p_send();
    CHECK(nouts == before && s.bad == bad + 2, "a wrong verification tag is dropped");

    // A message over MSG_MAX is dropped whole, and the next one still arrives.
    static uint8_t big[1200];
    memset(big, 'x', sizeof big);
    p_data(tsn++, 2, PPID_TEXT, big, 1000);
    for (int i = 0; i < 66; i++)
        p_data(tsn++, 0, PPID_TEXT, big, 1000);
    p_data(tsn++, 1, PPID_TEXT, big, 1000);
    CHECK(nmsgs == 4, "a 68 KB message is dropped");
    p_data(tsn++, 3, PPID_TEXT, "ok", 2);
    CHECK(nmsgs == 5 && !strcmp(got, "ok"), "the next message arrives");

    // ABORT from the peer closes it; SHUTDOWN is answered.
    p_begin(board_tag);
    p_chunk(SHUTDOWN, 0, (const uint8_t *)"\0\0\0\0", 4);
    p_send();
    CHECK(last_type() == SHUTDOWN_ACK && !sctp_open(), "SHUTDOWN is answered and closes it");
    CHECK(sctp_send("x", 1) == -1, "no send once closed");
    sctp_stop();
}

static void test_stop_sends_abort(void)
{
    if (!connect())
        return;
    int before = nouts;
    sctp_stop();
    CHECK(nouts == before + 1 && last_type() == ABORT, "stop while up sends ABORT");
    char line[96];
    sctp_stats(line, sizeof line);
    CHECK(!strncmp(line, "dc=off", 6), "stats after stop");
}

// Packets from a peer that knows the tag and the checksum but sends nonsense: random chunk types,
// lengths and fields, and mutations of real packets. Nothing may read or write out of bounds.
static uint32_t seed = 777;
static uint32_t rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static void test_robustness(void)
{
    int rounds = 0;
    for (int conn = 0; conn < 40; conn++) {
        if (!connect())
            return;
        uint32_t tsn = peer_tsn + 1;
        for (int i = 0; i < 5000; i++, rounds++) {
            int n = 12 + (int)(rnd() % 1400);
            uint8_t *p = malloc(n);
            put16(p, PORT);
            put16(p + 2, PORT);
            put32(p + 4, rnd() % 8 ? board_tag : (rnd() % 2 ? 0 : peer_tag));
            for (int k = 12; k < n; k++)
                p[k] = (uint8_t)rnd();
            // Make most of them look like chunks, so the parser goes deep.
            for (int at = 12; at + 4 <= n && rnd() % 4;) {
                static const uint8_t types[] = {DATA,       INIT,  INIT_ACK, SACK, HB,  COOKIE_ECHO,
                                                COOKIE_ACK, ABORT, SHUTDOWN, 0xc0, 0x82};
                p[at] = types[rnd() % sizeof types];
                int left = n - at, cl = (int)(rnd() % 3 ? 4 + rnd() % (left - 3) : rnd() % 70000);
                put16(p + at + 2, cl);
                if (p[at] == DATA && at + 8 <= n && rnd() % 2)
                    put32(p + at + 4, tsn++); // in order, so it is taken and reassembled
                at += (cl + 3) & ~3;
                if (cl < 4)
                    break;
            }
            memset(p + 8, 0, 4);
            uint32_t c = crc32c(p, n);
            p[8] = (uint8_t)c;
            p[9] = (uint8_t)(c >> 8);
            p[10] = (uint8_t)(c >> 16);
            p[11] = (uint8_t)(c >> 24);
            sctp_input(p, n);
            if (rnd() % 16 == 0)
                sctp_send("x", 1);
            if (rnd() % 32 == 0) {
                shim_now_us += 5 * 1000 * 1000;
                sctp_tick();
            }
            free(p);
        }
        sctp_stop();
    }
    // Short and odd packets, each in a buffer of exactly its size.
    connect();
    for (int n = 0; n < 40; n++) {
        uint8_t *p = malloc(n ? n : 1);
        for (int k = 0; k < n; k++)
            p[k] = (uint8_t)rnd();
        sctp_input(p, n);
        free(p);
    }
    sctp_stop();
    CHECK(rounds == 200000, "200,000 random packets parsed");
}

int main(void)
{
    printf("test_sctp\n");
    test_handshake_and_messages();
    test_stop_sends_abort();
    test_robustness();
    if (failures) {
        printf("test_sctp: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_sctp: ok\n");
    return 0;
}
