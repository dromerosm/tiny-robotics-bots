// Test-only stand-in for the few PSA Crypto calls evo-06-video's srtp.c and stun.c make: AES-128 in
// CTR mode and HMAC-SHA1. The code is in ../psa_shim.c and is checked against FIPS-197 and RFC 2202
// in test_srtp.c. Never built into firmware: the board uses Mbed TLS.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef int32_t psa_status_t;
typedef uint32_t psa_key_id_t;
typedef uint32_t psa_algorithm_t;
typedef uint16_t psa_key_type_t;
typedef uint32_t psa_key_usage_t;

#define PSA_SUCCESS                 ((psa_status_t)0)
#define PSA_ERROR_GENERIC_ERROR     ((psa_status_t)-132)
#define PSA_ERROR_INVALID_ARGUMENT  ((psa_status_t)-135)
#define PSA_ERROR_INVALID_SIGNATURE ((psa_status_t)-149)
#define PSA_ERROR_BAD_STATE         ((psa_status_t)-137)

#define PSA_KEY_TYPE_AES  ((psa_key_type_t)0x2400)
#define PSA_KEY_TYPE_HMAC ((psa_key_type_t)0x1100)

#define PSA_ALG_SHA_1   ((psa_algorithm_t)0x02000005)
#define PSA_ALG_HMAC(h) ((psa_algorithm_t)(0x03800000 | ((h) & 0xff)))
#define PSA_ALG_CTR     ((psa_algorithm_t)0x04c01000)

#define PSA_KEY_USAGE_ENCRYPT      ((psa_key_usage_t)0x0100)
#define PSA_KEY_USAGE_DECRYPT      ((psa_key_usage_t)0x0200)
#define PSA_KEY_USAGE_SIGN_MESSAGE ((psa_key_usage_t)0x0400)
#define PSA_KEY_USAGE_VERIFY_MESSAGE ((psa_key_usage_t)0x0800)

typedef struct {
    psa_key_type_t type;
    size_t bits;
    psa_key_usage_t usage;
    psa_algorithm_t alg;
} psa_key_attributes_t;
#define PSA_KEY_ATTRIBUTES_INIT {0}

typedef struct {
    int live;
    uint8_t rk[176]; // AES-128 round keys
    uint8_t ctr[16], ks[16];
    int ks_used, have_iv;
} psa_cipher_operation_t;
#define PSA_CIPHER_OPERATION_INIT {0}

typedef struct {
    int live;
    uint8_t okey[64];
    uint32_t h[5];
    uint8_t buf[64];
    uint64_t total;
} psa_mac_operation_t;
#define PSA_MAC_OPERATION_INIT {0}

psa_status_t psa_crypto_init(void);
void psa_set_key_type(psa_key_attributes_t *a, psa_key_type_t t);
void psa_set_key_bits(psa_key_attributes_t *a, size_t bits);
void psa_set_key_usage_flags(psa_key_attributes_t *a, psa_key_usage_t u);
void psa_set_key_algorithm(psa_key_attributes_t *a, psa_algorithm_t alg);
psa_status_t psa_import_key(const psa_key_attributes_t *a, const uint8_t *data, size_t n,
                            psa_key_id_t *id);
psa_status_t psa_destroy_key(psa_key_id_t id);

psa_status_t psa_cipher_encrypt_setup(psa_cipher_operation_t *op, psa_key_id_t key,
                                      psa_algorithm_t alg);
psa_status_t psa_cipher_set_iv(psa_cipher_operation_t *op, const uint8_t *iv, size_t n);
psa_status_t psa_cipher_update(psa_cipher_operation_t *op, const uint8_t *in, size_t n,
                               uint8_t *out, size_t size, size_t *out_n);
psa_status_t psa_cipher_finish(psa_cipher_operation_t *op, uint8_t *out, size_t size,
                               size_t *out_n);
psa_status_t psa_cipher_abort(psa_cipher_operation_t *op);

psa_status_t psa_mac_sign_setup(psa_mac_operation_t *op, psa_key_id_t key, psa_algorithm_t alg);
psa_status_t psa_mac_update(psa_mac_operation_t *op, const uint8_t *in, size_t n);
psa_status_t psa_mac_sign_finish(psa_mac_operation_t *op, uint8_t *mac, size_t size,
                                 size_t *mac_n);
psa_status_t psa_mac_abort(psa_mac_operation_t *op);
psa_status_t psa_mac_compute(psa_key_id_t key, psa_algorithm_t alg, const uint8_t *in, size_t n,
                             uint8_t *mac, size_t size, size_t *mac_n);
psa_status_t psa_mac_verify(psa_key_id_t key, psa_algorithm_t alg, const uint8_t *in, size_t n,
                            const uint8_t *mac, size_t mac_n);

// Test helpers: the bytes of a live key (NULL if none), and how many keys are live.
const uint8_t *shim_key_bytes(psa_key_id_t id, size_t *n);
int shim_live_keys(void);
// Plain primitives, for the known-answer tests.
void shim_aes128_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
void shim_sha1(const uint8_t *p, size_t n, uint8_t out[20]);
