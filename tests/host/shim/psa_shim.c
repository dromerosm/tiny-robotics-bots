// Test-only PSA Crypto subset (see psa/crypto.h): AES-128 (FIPS-197), CTR mode with a 128-bit
// big-endian counter, SHA-1 (FIPS 180-4) and HMAC (RFC 2104). Written for clarity, not speed or
// side channels. Include it once in a host test.
#include "psa/crypto.h"
#include <string.h>

#define SHIM_KEYS 64
static struct {
    int live;
    psa_key_type_t type;
    uint8_t k[64];
    size_t n;
} shim_keys[SHIM_KEYS];

psa_status_t psa_crypto_init(void)
{
    return PSA_SUCCESS;
}
void psa_set_key_type(psa_key_attributes_t *a, psa_key_type_t t)
{
    a->type = t;
}
void psa_set_key_bits(psa_key_attributes_t *a, size_t bits)
{
    a->bits = bits;
}
void psa_set_key_usage_flags(psa_key_attributes_t *a, psa_key_usage_t u)
{
    a->usage = u;
}
void psa_set_key_algorithm(psa_key_attributes_t *a, psa_algorithm_t alg)
{
    a->alg = alg;
}

psa_status_t psa_import_key(const psa_key_attributes_t *a, const uint8_t *data, size_t n,
                            psa_key_id_t *id)
{
    if ((a->type == PSA_KEY_TYPE_AES && n != 16) || n > 64 || !n)
        return PSA_ERROR_INVALID_ARGUMENT;
    for (int i = 0; i < SHIM_KEYS; i++)
        if (!shim_keys[i].live) {
            shim_keys[i].live = 1;
            shim_keys[i].type = a->type;
            memcpy(shim_keys[i].k, data, n);
            shim_keys[i].n = n;
            *id = (psa_key_id_t)(i + 1);
            return PSA_SUCCESS;
        }
    return PSA_ERROR_GENERIC_ERROR;
}

psa_status_t psa_destroy_key(psa_key_id_t id)
{
    if (!id) // PSA: destroying key 0 is a no-op success
        return PSA_SUCCESS;
    if (id > SHIM_KEYS || !shim_keys[id - 1].live)
        return PSA_ERROR_INVALID_ARGUMENT;
    memset(&shim_keys[id - 1], 0, sizeof shim_keys[0]);
    return PSA_SUCCESS;
}

const uint8_t *shim_key_bytes(psa_key_id_t id, size_t *n)
{
    if (!id || id > SHIM_KEYS || !shim_keys[id - 1].live)
        return NULL;
    *n = shim_keys[id - 1].n;
    return shim_keys[id - 1].k;
}

int shim_live_keys(void)
{
    int c = 0;
    for (int i = 0; i < SHIM_KEYS; i++)
        c += shim_keys[i].live;
    return c;
}

// --- AES-128 ---

static const uint8_t sbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16};

static uint8_t xt(uint8_t x)
{
    return (uint8_t)(x << 1 ^ ((x >> 7) * 0x1b));
}

static void aes_expand(const uint8_t key[16], uint8_t rk[176])
{
    uint8_t rcon = 1;
    memcpy(rk, key, 16);
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4];
        memcpy(t, rk + i - 4, 4);
        if (i % 16 == 0) {
            uint8_t u = t[0];
            t[0] = sbox[t[1]] ^ rcon;
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[u];
            rcon = xt(rcon);
        }
        for (int j = 0; j < 4; j++)
            rk[i + j] = rk[i + j - 16] ^ t[j];
    }
}

static void aes_encrypt(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16];
    for (int i = 0; i < 16; i++)
        s[i] = in[i] ^ rk[i];
    for (int r = 1; r <= 10; r++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) // SubBytes and ShiftRows (column-major state)
            t[i] = sbox[s[(i + 4 * (i % 4)) % 16]];
        if (r < 10)
            for (int c = 0; c < 4; c++) { // MixColumns
                uint8_t *a = t + 4 * c, x = a[0] ^ a[1] ^ a[2] ^ a[3], a0 = a[0];
                a[0] ^= x ^ xt(a[0] ^ a[1]);
                a[1] ^= x ^ xt(a[1] ^ a[2]);
                a[2] ^= x ^ xt(a[2] ^ a[3]);
                a[3] ^= x ^ xt(a[3] ^ a0);
            }
        for (int i = 0; i < 16; i++)
            s[i] = t[i] ^ rk[16 * r + i];
    }
    memcpy(out, s, 16);
}

void shim_aes128_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    uint8_t rk[176];
    aes_expand(key, rk);
    aes_encrypt(rk, in, out);
}

psa_status_t psa_cipher_encrypt_setup(psa_cipher_operation_t *op, psa_key_id_t key,
                                      psa_algorithm_t alg)
{
    size_t n;
    const uint8_t *k = shim_key_bytes(key, &n);
    if (op->live)
        return PSA_ERROR_BAD_STATE;
    if (!k || n != 16 || alg != PSA_ALG_CTR || shim_keys[key - 1].type != PSA_KEY_TYPE_AES)
        return PSA_ERROR_INVALID_ARGUMENT;
    memset(op, 0, sizeof *op);
    aes_expand(k, op->rk);
    op->live = 1;
    op->ks_used = 16;
    return PSA_SUCCESS;
}

psa_status_t psa_cipher_set_iv(psa_cipher_operation_t *op, const uint8_t *iv, size_t n)
{
    if (!op->live || op->have_iv || n != 16)
        return PSA_ERROR_BAD_STATE;
    memcpy(op->ctr, iv, 16);
    op->have_iv = 1;
    return PSA_SUCCESS;
}

psa_status_t psa_cipher_update(psa_cipher_operation_t *op, const uint8_t *in, size_t n,
                               uint8_t *out, size_t size, size_t *out_n)
{
    if (!op->live || !op->have_iv || size < n)
        return PSA_ERROR_BAD_STATE;
    for (size_t i = 0; i < n; i++) {
        if (op->ks_used == 16) {
            aes_encrypt(op->rk, op->ctr, op->ks);
            for (int j = 15; j >= 0 && !++op->ctr[j]; j--)
                ;
            op->ks_used = 0;
        }
        out[i] = in[i] ^ op->ks[op->ks_used++];
    }
    *out_n = n;
    return PSA_SUCCESS;
}

psa_status_t psa_cipher_finish(psa_cipher_operation_t *op, uint8_t *out, size_t size,
                               size_t *out_n)
{
    (void)out;
    (void)size;
    if (!op->live)
        return PSA_ERROR_BAD_STATE;
    *out_n = 0;
    memset(op, 0, sizeof *op);
    return PSA_SUCCESS;
}

psa_status_t psa_cipher_abort(psa_cipher_operation_t *op)
{
    memset(op, 0, sizeof *op);
    return PSA_SUCCESS;
}

// --- SHA-1 and HMAC ---

static uint32_t rol(uint32_t x, int n)
{
    return x << n | x >> (32 - n);
}

static void sha1_block(uint32_t h[5], const uint8_t b[64])
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)b[4 * i] << 24 | (uint32_t)b[4 * i + 1] << 16 |
               (uint32_t)b[4 * i + 2] << 8 | b[4 * i + 3];
    for (int i = 16; i < 80; i++)
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)
            f = (bb & c) | (~bb & d), k = 0x5a827999;
        else if (i < 40)
            f = bb ^ c ^ d, k = 0x6ed9eba1;
        else if (i < 60)
            f = (bb & c) | (bb & d) | (c & d), k = 0x8f1bbcdc;
        else
            f = bb ^ c ^ d, k = 0xca62c1d6;
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol(bb, 30);
        bb = a;
        a = t;
    }
    h[0] += a;
    h[1] += bb;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

static void sha1_init(psa_mac_operation_t *m)
{
    static const uint32_t iv[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    memcpy(m->h, iv, sizeof iv);
    m->total = 0;
}

static void sha1_update(psa_mac_operation_t *m, const uint8_t *p, size_t n)
{
    while (n--) {
        m->buf[m->total++ % 64] = *p++;
        if (m->total % 64 == 0)
            sha1_block(m->h, m->buf);
    }
}

static void sha1_final(psa_mac_operation_t *m, uint8_t out[20])
{
    uint64_t bits = m->total * 8;
    uint8_t one = 0x80, zero = 0, len[8];
    sha1_update(m, &one, 1);
    while (m->total % 64 != 56)
        sha1_update(m, &zero, 1);
    for (int i = 0; i < 8; i++)
        len[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha1_update(m, len, 8);
    for (int i = 0; i < 20; i++)
        out[i] = (uint8_t)(m->h[i / 4] >> (24 - 8 * (i % 4)));
}

void shim_sha1(const uint8_t *p, size_t n, uint8_t out[20])
{
    psa_mac_operation_t m;
    sha1_init(&m);
    sha1_update(&m, p, n);
    sha1_final(&m, out);
}

psa_status_t psa_mac_sign_setup(psa_mac_operation_t *op, psa_key_id_t key, psa_algorithm_t alg)
{
    size_t n;
    const uint8_t *k = shim_key_bytes(key, &n);
    if (op->live)
        return PSA_ERROR_BAD_STATE;
    if (!k || alg != PSA_ALG_HMAC(PSA_ALG_SHA_1) || shim_keys[key - 1].type != PSA_KEY_TYPE_HMAC)
        return PSA_ERROR_INVALID_ARGUMENT;
    uint8_t kb[64] = {0}, ip[64];
    memcpy(kb, k, n); // keys longer than 64 bytes are refused at import
    for (int i = 0; i < 64; i++) {
        ip[i] = kb[i] ^ 0x36;
        op->okey[i] = kb[i] ^ 0x5c;
    }
    sha1_init(op);
    sha1_update(op, ip, 64);
    op->live = 1;
    return PSA_SUCCESS;
}

psa_status_t psa_mac_update(psa_mac_operation_t *op, const uint8_t *in, size_t n)
{
    if (!op->live)
        return PSA_ERROR_BAD_STATE;
    sha1_update(op, in, n);
    return PSA_SUCCESS;
}

psa_status_t psa_mac_sign_finish(psa_mac_operation_t *op, uint8_t *mac, size_t size,
                                 size_t *mac_n)
{
    if (!op->live || size < 20)
        return PSA_ERROR_BAD_STATE;
    uint8_t inner[20];
    sha1_final(op, inner);
    psa_mac_operation_t o;
    sha1_init(&o);
    sha1_update(&o, op->okey, 64);
    sha1_update(&o, inner, 20);
    sha1_final(&o, mac);
    *mac_n = 20;
    memset(op, 0, sizeof *op);
    return PSA_SUCCESS;
}

psa_status_t psa_mac_abort(psa_mac_operation_t *op)
{
    memset(op, 0, sizeof *op);
    return PSA_SUCCESS;
}

psa_status_t psa_mac_compute(psa_key_id_t key, psa_algorithm_t alg, const uint8_t *in, size_t n,
                             uint8_t *mac, size_t size, size_t *mac_n)
{
    psa_mac_operation_t op = PSA_MAC_OPERATION_INIT;
    psa_status_t e = psa_mac_sign_setup(&op, key, alg);
    if (!e)
        e = psa_mac_update(&op, in, n);
    if (!e)
        e = psa_mac_sign_finish(&op, mac, size, mac_n);
    psa_mac_abort(&op);
    return e;
}

psa_status_t psa_mac_verify(psa_key_id_t key, psa_algorithm_t alg, const uint8_t *in, size_t n,
                            const uint8_t *mac, size_t mac_n)
{
    uint8_t m[20];
    size_t ml;
    psa_status_t e = psa_mac_compute(key, alg, in, n, m, sizeof m, &ml);
    if (e)
        return e;
    if (mac_n != 20)
        return PSA_ERROR_INVALID_SIGNATURE;
    uint8_t d = 0;
    for (int i = 0; i < 20; i++)
        d |= m[i] ^ mac[i];
    return d ? PSA_ERROR_INVALID_SIGNATURE : PSA_SUCCESS;
}
