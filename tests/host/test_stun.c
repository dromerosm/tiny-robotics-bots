// Host unit tests for evo-06-video's stun.c (STUN attributes, MESSAGE-INTEGRITY and FINGERPRINT).
// Known answer: RFC 5769's sample request. Then round trips, tampering, and many random messages.
// Run with scripts/test-host.sh (AddressSanitizer and UndefinedBehaviorSanitizer).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "shim/psa_shim.c"
#include "../../cores3-lite/evo-06-video/main/stun.c"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static psa_key_id_t key_of(const char *k)
{
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t id = 0;
    psa_set_key_type(&a, PSA_KEY_TYPE_HMAC);
    psa_set_key_bits(&a, strlen(k) * 8);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_VERIFY_MESSAGE);
    psa_set_key_algorithm(&a, PSA_ALG_HMAC(PSA_ALG_SHA_1));
    psa_import_key(&a, (const uint8_t *)k, strlen(k), &id);
    return id;
}

// RFC 5769 2.1: sample request, short-term credentials, password "VOkJxbRl1RmTxUk/WvJxBt".
static const uint8_t SAMPLE[108] = {
    0x00, 0x01, 0x00, 0x58, 0x21, 0x12, 0xa4, 0x42, 0xb7, 0xe7, 0xa7, 0x01, 0xbc, 0x34, 0xd6, 0x86,
    0xfa, 0x87, 0xdf, 0xae, 0x80, 0x22, 0x00, 0x10, 0x53, 0x54, 0x55, 0x4e, 0x20, 0x74, 0x65, 0x73,
    0x74, 0x20, 0x63, 0x6c, 0x69, 0x65, 0x6e, 0x74, 0x00, 0x24, 0x00, 0x04, 0x6e, 0x00, 0x01, 0xff,
    0x80, 0x29, 0x00, 0x08, 0x93, 0x2f, 0xf9, 0xb1, 0x51, 0x26, 0x3b, 0x36, 0x00, 0x06, 0x00, 0x09,
    0x65, 0x76, 0x74, 0x6a, 0x3a, 0x68, 0x36, 0x76, 0x59, 0x20, 0x20, 0x20, 0x00, 0x08, 0x00, 0x14,
    0x9a, 0xea, 0xa7, 0x0c, 0xbf, 0xd8, 0xcb, 0x56, 0x78, 0x1e, 0xf2, 0xb5, 0xb2, 0xd3, 0xf2, 0x49,
    0xc1, 0xb5, 0x71, 0xa2, 0x80, 0x28, 0x00, 0x04, 0xe5, 0x7a, 0x3b, 0xcf};

static void test_rfc5769(void)
{
    CHECK(stun_crc32((const uint8_t *)"123456789", 9) == 0xcbf43926, "CRC-32 check value");
    psa_key_id_t k = key_of("VOkJxbRl1RmTxUk/WvJxBt");
    CHECK(stun_ok(SAMPLE, sizeof SAMPLE, k), "RFC 5769 sample request: MESSAGE-INTEGRITY matches");

    uint8_t b[160];
    memcpy(b, SAMPLE, 76); // everything before MESSAGE-INTEGRITY
    int n = stun_seal(b, 76, k);
    CHECK(n == 108 && !memcmp(b, SAMPLE, 108),
          "stun_seal makes RFC 5769's MESSAGE-INTEGRITY and FINGERPRINT byte for byte");
    memcpy(b, SAMPLE, 76);
    CHECK(stun_seal(b, 76, 0) == -1, "stun_seal refuses to seal when the MAC cannot be made");

    psa_key_id_t wrong = key_of("VOkJxbRl1RmTxUk/WvJxBu");
    CHECK(!stun_ok(SAMPLE, sizeof SAMPLE, wrong), "a wrong password fails");
    for (int i = 0; i < 76; i++) { // any change before MESSAGE-INTEGRITY breaks it
        memcpy(b, SAMPLE, sizeof SAMPLE);
        b[i] ^= 0x40;
        if (i >= 2 && i < 4)
            continue; // the length field: stun_ok sets its own value, by design
        CHECK(!stun_ok(b, sizeof SAMPLE, k), "a changed byte fails MESSAGE-INTEGRITY");
    }
    psa_destroy_key(k);
    psa_destroy_key(wrong);
}

static void test_attr(void)
{
    uint8_t b[64];
    memset(b, 0xee, sizeof b);
    int n = stun_attr(b, 20, 0x0006, "abcde", 5);
    CHECK(n == 20 + 4 + 8, "an attribute is padded to 4 bytes");
    CHECK(b[20] == 0x00 && b[21] == 0x06 && b[22] == 0 && b[23] == 5, "type and length");
    CHECK(!memcmp(b + 24, "abcde\0\0\0", 8), "value then zero padding");
    n = stun_attr(b, n, 0x0025, NULL, 0);
    CHECK(n == 36 && b[32] == 0 && b[33] == 0x25 && b[35] == 0, "an empty attribute");
}

static uint32_t seed = 4242;
static uint32_t rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

// Random messages, and RFC 5769's with random changes, each in a buffer of exactly its size.
static void test_robustness(void)
{
    psa_key_id_t k = key_of("VOkJxbRl1RmTxUk/WvJxBt");
    int ok = 0;
    for (int i = 0; i < 200000; i++) {
        int n = (int)(rnd() % 700);
        uint8_t *b = malloc(n ? n : 1);
        for (int j = 0; j < n; j++)
            b[j] = j < (int)sizeof SAMPLE && i % 2 ? SAMPLE[j] : (uint8_t)rnd();
        if (n > 24 && i % 3 == 0) { // a MESSAGE-INTEGRITY header somewhere, maybe past the end
            int at = 20 + 4 * (int)(rnd() % ((n - 20) / 4));
            b[at] = 0;
            b[at + 1] = 8;
            if (at + 3 < n) {
                b[at + 2] = 0;
                b[at + 3] = rnd() % 2 ? 20 : (uint8_t)rnd();
            }
        }
        if (stun_ok(b, n, k)) { // only an intact copy of the sample may pass
            ok++;
            CHECK(n >= 96 && !memcmp(b, SAMPLE, 2) && !memcmp(b + 4, SAMPLE + 4, 92),
                  "only messages equal to the sample up to MESSAGE-INTEGRITY pass");
        }
        free(b);
    }
    CHECK(ok > 0, "intact copies of the sample still pass");
    psa_destroy_key(k);
}

int main(void)
{
    printf("test_stun\n");
    test_rfc5769();
    test_attr();
    test_robustness();
    if (failures) {
        printf("test_stun: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_stun: ok\n");
    return 0;
}
