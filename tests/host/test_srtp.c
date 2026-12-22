// Host unit tests for evo-06-video's srtp.c (SRTP and SRTCP, AES_CM_128_HMAC_SHA1_80). Known
// answers from RFC 3711 (B.2 keystream, B.3 key derivation) and libsrtp's reference packet, then
// round trips, tampering, rollover, and many random and mutated packets. Run with
// scripts/test-host.sh, which builds it with AddressSanitizer and UndefinedBehaviorSanitizer.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "shim/psa_shim.c"
#include "../../cores3-lite/evo-06-video/main/srtp.c"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static int hex(const char *h, uint8_t *out)
{
    int n = 0;
    for (; h[0] && h[1]; h += 2) {
        while (*h == ' ')
            h++;
        unsigned v;
        sscanf(h, "%2x", &v);
        out[n++] = (uint8_t)v;
    }
    return n;
}

static int same(const uint8_t *a, const char *h)
{
    uint8_t b[256];
    int n = hex(h, b);
    return memcmp(a, b, n) == 0;
}

static uint32_t seed = 12345;
static uint32_t rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static void test_primitives(void)
{
    uint8_t k[16], in[16], out[20];
    hex("000102030405060708090a0b0c0d0e0f", k);
    hex("00112233445566778899aabbccddeeff", in);
    shim_aes128_block(k, in, out);
    CHECK(same(out, "69c4e0d86a7b0430d8cdb78070b4c55a"), "AES-128, FIPS-197 C.1");

    shim_sha1((const uint8_t *)"abc", 3, out);
    CHECK(same(out, "a9993e364706816aba3e25717850c26c9cd0d89d"), "SHA-1 of abc");

    uint8_t key[20];
    memset(key, 0x0b, 20);
    psa_key_id_t id =
        import(PSA_KEY_TYPE_HMAC, PSA_ALG_HMAC(PSA_ALG_SHA_1), PSA_KEY_USAGE_SIGN_MESSAGE, key, 20);
    CHECK(hmac(id, (const uint8_t *)"Hi There", 8, NULL, 0, out) == 0 &&
              same(out, "b617318655057264e28bc0b6fb378c8ef146be00"),
          "HMAC-SHA1, RFC 2202 case 1");
    psa_destroy_key(id);
    id = import(PSA_KEY_TYPE_HMAC, PSA_ALG_HMAC(PSA_ALG_SHA_1), PSA_KEY_USAGE_SIGN_MESSAGE,
                (const uint8_t *)"Jefe", 4);
    // The message split in two, as srtp.c sends the packet and then the ROC.
    CHECK(hmac(id, (const uint8_t *)"what do ya want ", 16, (const uint8_t *)"for nothing?", 12,
               out) == 0 &&
              same(out, "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79"),
          "HMAC-SHA1, RFC 2202 case 2, in two updates");
    psa_destroy_key(id);
}

// RFC 3711 B.2: the AES-CM keystream for the first three blocks.
static void test_keystream(void)
{
    uint8_t k[16], iv[16], z[48] = {0};
    hex("2B7E151628AED2A6ABF7158809CF4F3C", k);
    hex("F0F1F2F3F4F5F6F7F8F9FAFBFCFD0000", iv);
    psa_key_id_t id = import(PSA_KEY_TYPE_AES, PSA_ALG_CTR, PSA_KEY_USAGE_ENCRYPT, k, 16);
    CHECK(ctr(id, iv, z, 48) == 0, "ctr runs");
    CHECK(same(z, "E03EAD0935C95E80E166B16DD92B4EB4"
                  "D23513162B02D0F72A43A2FE4A5F97AB"
                  "41E95B3BB0A2E8DD477901E4FCA894C0"),
          "AES-CM keystream, RFC 3711 B.2");
    psa_destroy_key(id);
}

static const char *MASTER_KEY = "E1F97A0D3E018BE0D64FA32C06DE4139";
static const char *MASTER_SALT = "0EC675AD498AFEEBB6960B3AABE6";

static void init_ref(srtp_t *s)
{
    uint8_t k[16], salt[14];
    hex(MASTER_KEY, k);
    hex(MASTER_SALT, salt);
    CHECK(srtp_init(s, k, salt) == 0, "srtp_init");
}

// RFC 3711 B.3: the session keys from the master key.
static void test_kdf(void)
{
    srtp_t s;
    init_ref(&s);
    size_t n = 0;
    const uint8_t *k = shim_key_bytes(s.rtp_k, &n);
    CHECK(k && n == 16 && same(k, "C61E7A93744F39EE10734AFE3FF7A087"), "SRTP cipher key, B.3");
    CHECK(same(s.rtp_s, "30CBBC08863D8C85D49DB34A9AE1"), "SRTP cipher salt, B.3");
    const uint8_t *a = shim_key_bytes(s.rtp_a, &n);
    CHECK(a && n == 20 && same(a, "CEBE321F6FF7716B6FD4AB49AF256A156D38BAA4"),
          "SRTP auth key, B.3 (first 20 bytes)");
    CHECK(shim_live_keys() == 4, "four session keys, the master key destroyed");
    srtp_free(&s);
    CHECK(shim_live_keys() == 0, "srtp_free destroys every key");
}

// libsrtp's reference packet for AES_CM_128_HMAC_SHA1_80 with the same master key and salt.
static const char *PLAIN = "800f1234decafbadcafebabeabababababababababababababababab";
static const char *CIPHER = "800f1234decafbadcafebabe4e55dc4ce79978d88ca4d215949d2402"
                            "b78d6acc99ea179b8dbb";

static void test_reference_packet(void)
{
    srtp_t s;
    init_ref(&s);
    uint8_t p[64];
    int n = hex(PLAIN, p);
    int m = srtp_protect(&s, p, n, 0);
    CHECK(m == n + 10, "protect adds the 10-byte tag");
    CHECK(same(p, CIPHER), "protect matches libsrtp's reference ciphertext and tag");

    srtp_rx_t st = {0};
    int r = srtp_unprotect(&s, &st, p, m);
    CHECK(r == n && same(p, PLAIN), "unprotect gives the plain packet back");
    srtp_free(&s);
}

static void test_tamper_and_rollover(void)
{
    srtp_t s;
    init_ref(&s);
    uint8_t p[80], q[80];
    int n = hex(PLAIN, p);
    int m = srtp_protect(&s, p, n, 0);
    for (int i = 0; i < m; i++) { // any changed byte, header or payload or tag, is refused
        memcpy(q, p, m);
        q[i] ^= 0x01;
        srtp_rx_t st = {0};
        if (srtp_unprotect(&s, &st, q, m) != -1) {
            printf("  byte %d\n", i);
            CHECK(0, "a flipped bit must fail authentication");
        }
    }
    srtp_rx_t st = {0};
    CHECK(srtp_unprotect(&s, &st, p, m - 1) == -1, "a short tag is refused");

    // A stream that crosses 65535 -> 0: the receiver must guess ROC 1 for the packets after it.
    srtp_rx_t rx = {0};
    uint32_t roc = 0;
    for (int seq = 65530, i = 0; i < 12; i++, seq++) {
        if (seq == 65536) {
            seq = 0;
            roc = 1;
        }
        n = hex(PLAIN, p);
        p[2] = (uint8_t)(seq >> 8);
        p[3] = (uint8_t)seq;
        m = srtp_protect(&s, p, n, roc);
        int r = srtp_unprotect(&s, &rx, p, m);
        CHECK(r == n, "each packet across the rollover is accepted");
    }
    CHECK(rx.roc == 1 && rx.s_l == 5, "the receiver's ROC moved to 1");
    srtp_free(&s);
}

// An SRTCP packet built here with srtp.c's own primitives (RFC 3711 3.4), then opened.
static void test_srtcp(void)
{
    srtp_t s;
    init_ref(&s);
    uint8_t p[128], plain[64];
    int n = hex("81c90007deadbeef" // RR from SSRC deadbeef, one report block
                "0102030411121314212223243132333441424344515253546162636471727374",
                plain);
    memcpy(p, plain, n);
    uint32_t index = 0x12345;
    uint8_t iv[16];
    iv_of(iv, s.rtcp_s, p + 4, index);
    CHECK(ctr(s.rtcp_k, iv, p + 8, n - 8) == 0, "encrypt the RTCP payload");
    uint32_t ei = 0x80000000u | index;
    p[n] = ei >> 24;
    p[n + 1] = ei >> 16;
    p[n + 2] = ei >> 8;
    p[n + 3] = ei;
    uint8_t t[20];
    CHECK(hmac(s.rtcp_a, p, n + 4, NULL, 0, t) == 0, "tag the SRTCP packet");
    memcpy(p + n + 4, t, 10);
    int len = n + 14;

    uint8_t q[128];
    memcpy(q, p, len);
    int r = srtcp_unprotect(&s, q, len);
    CHECK(r == n && !memcmp(q, plain, n), "srtcp_unprotect gives the RTCP back");
    CHECK(((uint32_t)q[r] << 24 | q[r + 1] << 16 | q[r + 2] << 8 | q[r + 3]) == ei,
          "the E flag and index stay after it, for the replay check");
    for (int i = 0; i < len; i++) {
        memcpy(q, p, len);
        q[i] ^= 0x80;
        CHECK(srtcp_unprotect(&s, q, len) == -1, "a flipped bit in SRTCP is refused");
    }
    srtp_free(&s);
}

// Garbage and mutated packets of every length, each in a buffer of exactly its size, so that
// AddressSanitizer reports any read or write outside it.
static void test_robustness(void)
{
    srtp_t s;
    init_ref(&s);
    uint8_t ref[80];
    int rn = hex(PLAIN, ref);
    int rm = srtp_protect(&s, ref, rn, 0);
    int accepted = 0;
    for (int i = 0; i < 200000; i++) {
        int len = (int)(rnd() % 1500);
        uint8_t *p = malloc(len ? len : 1);
        if (i % 2) {
            for (int k = 0; k < len; k++)
                p[k] = (uint8_t)rnd();
        } else { // a valid packet, cut or grown, with a few bytes changed
            for (int k = 0; k < len; k++)
                p[k] = k < rm ? ref[k] : (uint8_t)rnd();
            for (int f = (int)(rnd() % 4); f > 0 && len; f--)
                p[rnd() % len] ^= (uint8_t)(1 + rnd() % 255);
        }
        if (i % 3 == 0 && len)
            p[0] = (uint8_t)(0x80 | (rnd() & 0x3f)); // version 2, any CSRC count and X bit
        srtp_rx_t st = {0};
        accepted += srtp_unprotect(&s, &st, p, len) >= 0;
        srtcp_unprotect(&s, p, len);
        free(p);
    }
    CHECK(accepted < 50, "almost no random packet passes the 80-bit tag (only intact copies)");

    // srtp_protect on a header that claims more than the packet holds.
    for (int len = 0; len < 40; len++) {
        uint8_t *p = malloc(len + 10 + 1);
        memset(p, 0, len + 11);
        if (len)
            p[0] = 0x9f; // X bit and 15 CSRCs: a 72-byte header before any extension
        int r = srtp_protect(&s, p, len, 0);
        CHECK(r == -1, "protect refuses a packet shorter than its header");
        free(p);
    }
    srtp_free(&s);
}

int main(void)
{
    printf("test_srtp\n");
    test_primitives();
    test_keystream();
    test_kdf();
    test_reference_packet();
    test_tamper_and_rollover();
    test_srtcp();
    test_robustness();
    if (failures) {
        printf("test_srtp: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_srtp: ok\n");
    return 0;
}
