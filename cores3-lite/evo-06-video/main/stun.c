#include "stun.h"
#include <string.h>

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

uint32_t stun_crc32(const uint8_t *p, int n)
{
    uint32_t c = 0xffffffff;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = c >> 1 ^ (0xedb88320 & -(c & 1));
    }
    return ~c;
}

int stun_attr(uint8_t *b, int n, int type, const void *v, int len)
{
    put16(b + n, type);
    put16(b + n + 2, len);
    if (len)
        memcpy(b + n + 4, v, len);
    int pad = (4 - len % 4) % 4;
    memset(b + n + 4 + len, 0, pad);
    return n + 4 + len + pad;
}

// The length field counts each attribute as it is computed (RFC 5389 15.4 and 15.5).
int stun_seal(uint8_t *b, int n, psa_key_id_t key)
{
    uint8_t mac[20];
    size_t ml;
    put16(b + 2, n - 20 + 24);
    if (psa_mac_compute(key, PSA_ALG_HMAC(PSA_ALG_SHA_1), b, n, mac, sizeof mac, &ml) !=
            PSA_SUCCESS ||
        ml != 20)
        return -1; // never a message with a MAC that was not made
    n = stun_attr(b, n, 0x0008, mac, 20);
    put16(b + 2, n - 20 + 8);
    uint8_t f[4];
    put32(f, stun_crc32(b, n) ^ 0x5354554e);
    return stun_attr(b, n, 0x8028, f, 4);
}

int stun_ok(const uint8_t *b, int n, psa_key_id_t key)
{
    for (int i = 20; i + 4 <= n;) {
        int t = b[i] << 8 | b[i + 1], l = b[i + 2] << 8 | b[i + 3];
        if (t == 0x0008 && l == 20 && i + 24 <= n) {
            uint8_t c[20 + 512];
            if (i > (int)sizeof c)
                return 0;
            memcpy(c, b, i);
            put16(c + 2, i - 20 + 24);
            return psa_mac_verify(key, PSA_ALG_HMAC(PSA_ALG_SHA_1), c, i, b + i + 4, 20) ==
                   PSA_SUCCESS;
        }
        i += 4 + l + (4 - l % 4) % 4;
    }
    return 0;
}
