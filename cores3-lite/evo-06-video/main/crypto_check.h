// crypto_check: a self-test of the crypto the Worker's certificate check uses (SHA-256 and SHA-384
// on the SHA hardware, ECDSA P-384 and RSA-2048 on the big-number hardware), against fixed answers.
// Run when that check fails, to tell a broken unit from a bad certificate. psa_crypto_init() first
// (webrtc_init does it).
#pragma once

#include <stdbool.h>
#include <stddef.h>

// 0 when all pass, else a mask (1 SHA-256, 2 SHA-384, 4 ECDSA, 8 RSA); text says which.
int crypto_check(char *text, size_t size);
