// STUN messages for ICE (RFC 5389, RFC 8445): attributes, MESSAGE-INTEGRITY (HMAC-SHA1) and
// FINGERPRINT (CRC-32). Pure functions over a buffer, so the host tests can run them
// (tests/host/test_stun.c).
#pragma once
#include "psa/crypto.h"
#include <stdint.h>

// Appends one attribute (type, len bytes of v, padded to 4) at offset n of b. Returns the new
// length. b must have room for n + 4 + len + 3 bytes.
int stun_attr(uint8_t *b, int n, int type, const void *v, int len);
// Appends MESSAGE-INTEGRITY with key, then FINGERPRINT, and sets the header's length field.
// Returns the new length. b must have room for n + 32 bytes.
int stun_seal(uint8_t *b, int n, psa_key_id_t key); // the new length, or -1 if the MAC failed
// 1 when the message's MESSAGE-INTEGRITY matches key, else 0. n is the datagram's length.
int stun_ok(const uint8_t *b, int n, psa_key_id_t key);
// CRC-32 (IEEE), as FINGERPRINT uses it before the XOR.
uint32_t stun_crc32(const uint8_t *p, int n);
