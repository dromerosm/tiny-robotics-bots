#include "srtp.h"
#include <string.h>

#define TAG 10

static psa_key_id_t import(psa_key_type_t type, psa_algorithm_t alg, psa_key_usage_t use,
                           const uint8_t *k, int n)
{
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t id = 0;
    psa_set_key_type(&a, type);
    psa_set_key_bits(&a, n * 8);
    psa_set_key_usage_flags(&a, use);
    psa_set_key_algorithm(&a, alg);
    return psa_import_key(&a, k, n, &id) == PSA_SUCCESS ? id : 0;
}

// AES counter mode with a 16-byte initial counter, in place.
static int ctr(psa_key_id_t k, const uint8_t iv[16], uint8_t *p, int n)
{
    psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
    size_t o1 = 0, o2 = 0;
    int e = psa_cipher_encrypt_setup(&op, k, PSA_ALG_CTR) || psa_cipher_set_iv(&op, iv, 16) ||
            psa_cipher_update(&op, p, n, p, n, &o1) || psa_cipher_finish(&op, p + o1, n - o1, &o2);
    if (e)
        psa_cipher_abort(&op);
    return e ? -1 : 0;
}

static int hmac(psa_key_id_t k, const uint8_t *p, int n, const uint8_t *extra, int ne,
                uint8_t out[20])
{
    psa_mac_operation_t op = PSA_MAC_OPERATION_INIT;
    size_t ol;
    int e = psa_mac_sign_setup(&op, k, PSA_ALG_HMAC(PSA_ALG_SHA_1)) || psa_mac_update(&op, p, n) ||
            (ne && psa_mac_update(&op, extra, ne)) || psa_mac_sign_finish(&op, out, 20, &ol);
    if (e)
        psa_mac_abort(&op);
    return e ? -1 : 0;
}

// Key derivation (RFC 3711 4.3.1, key derivation rate 0): AES-CM keystream from the master key with
// IV = (salt XOR label at byte 7) * 2^16.
static int kdf(psa_key_id_t mk, const uint8_t salt[14], int label, uint8_t *out, int n)
{
    uint8_t iv[16] = {0};
    memcpy(iv, salt, 14);
    iv[7] ^= label;
    memset(out, 0, n);
    return ctr(mk, iv, out, n);
}

int srtp_init(srtp_t *s, const uint8_t key[16], const uint8_t salt[14])
{
    memset(s, 0, sizeof *s);
    psa_key_id_t mk = import(PSA_KEY_TYPE_AES, PSA_ALG_CTR, PSA_KEY_USAGE_ENCRYPT, key, 16);
    if (!mk)
        return -1;
    uint8_t k[16], a[20];
    int e = 0;
    for (int rtcp = 0; rtcp < 2 && !e; rtcp++) {
        e = kdf(mk, salt, 3 * rtcp + 0, k, 16) || kdf(mk, salt, 3 * rtcp + 1, a, 20) ||
            kdf(mk, salt, 3 * rtcp + 2, rtcp ? s->rtcp_s : s->rtp_s, 14);
        psa_key_id_t ek = import(PSA_KEY_TYPE_AES, PSA_ALG_CTR,
                                 PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT, k, 16);
        psa_key_id_t ak = import(PSA_KEY_TYPE_HMAC, PSA_ALG_HMAC(PSA_ALG_SHA_1),
                                 PSA_KEY_USAGE_SIGN_MESSAGE, a, 20);
        if (rtcp) {
            s->rtcp_k = ek;
            s->rtcp_a = ak;
        } else {
            s->rtp_k = ek;
            s->rtp_a = ak;
        }
        e = e || !ek || !ak;
    }
    psa_destroy_key(mk);
    memset(k, 0, sizeof k);
    memset(a, 0, sizeof a);
    if (e)
        srtp_free(s);
    return e ? -1 : 0;
}

void srtp_free(srtp_t *s)
{
    psa_destroy_key(s->rtp_k);
    psa_destroy_key(s->rtp_a);
    psa_destroy_key(s->rtcp_k);
    psa_destroy_key(s->rtcp_a);
    memset(s, 0, sizeof *s);
}

// IV = (salt * 2^16) XOR (SSRC * 2^64) XOR (index * 2^16), index 48 bits.
static void iv_of(uint8_t iv[16], const uint8_t salt[14], const uint8_t ssrc[4], uint64_t index)
{
    memcpy(iv, salt, 14);
    iv[14] = iv[15] = 0;
    for (int i = 0; i < 4; i++)
        iv[4 + i] ^= ssrc[i];
    for (int i = 0; i < 6; i++)
        iv[13 - i] ^= index >> (8 * i);
}

int srtp_protect(srtp_t *s, uint8_t *p, int len, uint32_t roc)
{
    if (len < 12)
        return -1;
    int h = 12 + 4 * (p[0] & 15);
    if (p[0] & 0x10) {
        if (h + 4 > len) // the extension's length is past the end (found by test_srtp)
            return -1;
        h += 4 + 4 * (p[h + 2] << 8 | p[h + 3]);
    }
    if (len < h)
        return -1;
    uint64_t index = (uint64_t)roc << 16 | p[2] << 8 | p[3];
    uint8_t iv[16], t[20], r[4] = {roc >> 24, roc >> 16, roc >> 8, roc};
    iv_of(iv, s->rtp_s, p + 8, index);
    if (ctr(s->rtp_k, iv, p + h, len - h) || hmac(s->rtp_a, p, len, r, 4, t))
        return -1;
    memcpy(p + len, t, TAG);
    return len + TAG;
}

int srtp_unprotect(srtp_t *s, srtp_rx_t *st, uint8_t *p, int len)
{
    if (len < 12 + TAG)
        return -1;
    int n = len - TAG;
    int h = 12 + 4 * (p[0] & 15);
    if ((p[0] & 0x10) && h + 4 <= n)
        h += 4 + 4 * (p[h + 2] << 8 | p[h + 3]);
    if (h > n)
        return -1;
    uint16_t seq = p[2] << 8 | p[3];
    uint32_t v = st->roc; // guess the ROC from the highest sequence number seen
    if (st->seen) {
        if (st->s_l < 32768) {
            if (seq - st->s_l > 32768)
                v = st->roc - 1;
        } else if (st->s_l - 32768 > seq)
            v = st->roc + 1;
    }
    uint8_t t[20], r[4] = {v >> 24, v >> 16, v >> 8, v};
    if (hmac(s->rtp_a, p, n, r, 4, t))
        return -1;
    uint8_t d = 0;
    for (int i = 0; i < TAG; i++)
        d |= t[i] ^ p[n + i];
    if (d)
        return -1;
    uint8_t iv[16];
    iv_of(iv, s->rtp_s, p + 8, (uint64_t)v << 16 | seq);
    if (ctr(s->rtp_k, iv, p + h, n - h))
        return -1;
    if (!st->seen) {
        st->seen = 1;
        st->roc = v;
        st->s_l = seq;
    } else if (v == st->roc + 1) {
        st->roc = v;
        st->s_l = seq;
    } else if (v == st->roc && seq > st->s_l)
        st->s_l = seq;
    return n;
}

int srtcp_unprotect(srtp_t *s, uint8_t *p, int len)
{
    if (len < 8 + 4 + TAG)
        return -1;
    int n = len - TAG; // authenticated part: header, payload, E flag and index
    uint8_t t[20];
    if (hmac(s->rtcp_a, p, n, NULL, 0, t))
        return -1;
    uint8_t d = 0;
    for (int i = 0; i < TAG; i++)
        d |= t[i] ^ p[n + i];
    if (d)
        return -1;
    n -= 4;
    uint32_t ei = (uint32_t)p[n] << 24 | p[n + 1] << 16 | p[n + 2] << 8 | p[n + 3];
    if (ei & 0x80000000u) {
        uint8_t iv[16];
        iv_of(iv, s->rtcp_s, p + 4, ei & 0x7fffffff);
        if (ctr(s->rtcp_k, iv, p + 8, n - 8))
            return -1;
    }
    return n;
}
