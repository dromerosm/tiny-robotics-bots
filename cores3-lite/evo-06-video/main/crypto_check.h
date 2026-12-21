// crypto_check: a self-test of the crypto the Worker's certificate check uses (SHA-256 and SHA-384
// on the SHA hardware, ECDSA P-384 and RSA-2048 on the big-number hardware), against fixed answers.
// Run when that check fails, to tell a broken unit from a bad certificate. psa_crypto_init() first
// (webrtc_init does it).
#pragma once

#include <stdbool.h>
#include <stddef.h>

// ESP-IDF takes the DMA channel of the SHA and AES units on their first long input, and keeps it.
// Taken after the camera and the I2S port have let theirs go (Check before any talk), that channel
// hashes wrong until a restart: every certificate check fails (2026-12-21). Called at boot, before
// the camera, it takes a channel no one has used. Returns false if that first hash is already
// wrong.
bool crypto_claim_dma(void);

// 0 when all pass, else a mask (1 SHA-256, 2 SHA-384, 4 ECDSA, 8 RSA); text says which.
int crypto_check(char *text, size_t size);
