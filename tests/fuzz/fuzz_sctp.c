// libFuzzer target for evo-06-video's sctp.c. Each run opens a fresh association with a fixed
// handshake, then feeds the input as packets: a 2-byte length, then the packet. The fuzzer's bytes
// become the chunks; the ports, verification tag and CRC32c are set right, so every packet reaches
// the chunk parser. Time moves on between packets, so retransmission runs too.
#include <stdlib.h>
#include <string.h>
#include "esp_random.h"
#include "esp_timer.h"
uint32_t shim_rand_state = 0x9e3779b9;
int64_t shim_now_us = 1000000;
#include "../../cores3-lite/evo-06-video/main/sctp.c"

static uint32_t board_tag;

static int out(const uint8_t *p, int n)
{
    if (n > 16 && p[12] == INIT)
        board_tag = (uint32_t)p[16] << 24 | (uint32_t)p[17] << 16 | (uint32_t)p[18] << 8 | p[19];
    return 0;
}
static void msg(uint8_t *m, int n, int binary)
{
    (void)m;
    (void)n;
    (void)binary;
}

static void f_deliver(uint8_t *p, int n)
{
    put16(p, PORT);
    put16(p + 2, PORT);
    put32(p + 4, board_tag);
    memset(p + 8, 0, 4);
    uint32_t c = crc32c(p, n);
    p[8] = (uint8_t)c;
    p[9] = (uint8_t)(c >> 8);
    p[10] = (uint8_t)(c >> 16);
    p[11] = (uint8_t)(c >> 24);
    sctp_input(p, n);
}

static void f_chunk(uint8_t *p, int *n, int type, const uint8_t *v, int len)
{
    p[*n] = (uint8_t)type;
    p[*n + 1] = 3;
    put16(p + *n + 2, 4 + len);
    if (len)
        memcpy(p + *n + 4, v, len);
    *n += (4 + len + 3) & ~3;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t p[1500];
    int n;
    sctp_start("oai-events", out, msg);
    uint8_t ia[16 + 20] = {0x11, 0x22, 0x33, 0x44, 0, 1,   0, 0, 4, 0,
                           4,    0,    0,    0,    3, 232, 0, 7, 0, 20};
    memcpy(ia + 20, "the peer cookie!", 16);
    n = 12;
    f_chunk(p, &n, INIT_ACK, ia, sizeof ia);
    f_deliver(p, n);
    n = 12;
    f_chunk(p, &n, COOKIE_ACK, NULL, 0);
    f_deliver(p, n);
    uint8_t ack[13] = {0, 0, 3, 232, 0, 0, 0, 0, 0, 0, 0, 50, 2};
    n = 12;
    f_chunk(p, &n, DATA, ack, sizeof ack);
    f_deliver(p, n);
    if (!sctp_open()) // the handshake must open the channel, or the run tests little
        __builtin_trap();

    while (size >= 2) {
        size_t len = (size_t)data[0] << 8 | data[1];
        data += 2;
        size -= 2;
        if (len > size)
            len = size;
        if (len > sizeof p - 12)
            len = sizeof p - 12;
        uint8_t *q = malloc(12 + len); // exactly the packet: any read past it is reported
        memcpy(q + 12, data, len);
        f_deliver(q, 12 + (int)len);
        free(q);
        data += len;
        size -= len;
        shim_now_us += 300 * 1000;
        sctp_tick();
    }
    sctp_stop();
    return 0;
}
