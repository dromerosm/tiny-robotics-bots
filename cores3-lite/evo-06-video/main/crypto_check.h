// crypto_check: a self-test of the crypto the Worker's certificate check uses (SHA-256 and SHA-384
// on the SHA hardware, ECDSA P-384 and RSA-2048 on the big-number hardware), against fixed answers.
// Run when that check fails, to tell a broken unit from a bad certificate. psa_crypto_init() first
// (webrtc_init does it).
#pragma once

#include <stdbool.h>
#include <stddef.h>

// ESP-IDF takes the DMA channel of the SHA and AES units on their first long input, and keeps it.
// On v6.1, taken after the I2S port had let it go (Check before any talk), its TX FIFO still held
// I2S data and every hash by DMA was wrong until a restart (esp-idf#18640; v6.1.1 resets the FIFO).
// Called at boot, before the I2S port, it takes a channel no one has used: a second guard.
// Returns false if that first hash is already wrong.
bool crypto_claim_dma(void);

#include "sdkconfig.h"
#if CONFIG_EVO06_DEBUG
// Debug build: the next boot (one only) skips crypto_claim_dma(), to see the failure again.
void crypto_skip_claim_once(void);
// The 5 GDMA channel pairs' peripheral, configuration, priority and FIFO registers, as text.
void crypto_gdma_dump(char *text, size_t size);
// Every GDMA register, one word a line (offset, value).
void crypto_gdma_raw(char *text, size_t size);
// Gives back the crypto units' DMA channel: the next long hash takes one again.
void crypto_dma_release(void);
// Resets the crypto units' TX channel (out_rst); returns its number, or -1.
int crypto_tx_reset(void);
#endif

// 0 when all pass, else a mask (1 SHA-256, 2 SHA-384, 4 ECDSA, 8 RSA); text says which.
int crypto_check(char *text, size_t size);
