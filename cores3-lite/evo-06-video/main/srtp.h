// SRTP with AES_CM_128_HMAC_SHA1_80 (RFC 3711), the profile every WebRTC peer accepts. One context
// per direction: protect RTP going out; unprotect RTP and SRTCP coming in. Keys come from DTLS-SRTP
// (RFC 5764).
#pragma once
#include "psa/crypto.h"
#include <stdint.h>

typedef struct {
    psa_key_id_t rtp_k, rtp_a, rtcp_k, rtcp_a; // AES-CM and HMAC-SHA1 session keys
    uint8_t rtp_s[14], rtcp_s[14];             // session salts
} srtp_t;

// master: 16-byte key and 14-byte salt. Returns 0 or a PSA error.
int srtp_init(srtp_t *s, const uint8_t key[16], const uint8_t salt[14]);
void srtp_free(srtp_t *s);
// Encrypts the payload of the RTP packet p (len bytes, header included) in place and appends the
// 10-byte tag. roc: the stream's rollover counter. Returns the new length or -1.
int srtp_protect(srtp_t *s, uint8_t *p, int len, uint32_t roc);
// Incoming RTP stream state for the rollover counter estimate (RFC 3711 3.3.1); start zeroed.
typedef struct {
    uint32_t roc;
    uint16_t s_l;
    int seen;
} srtp_rx_t;
// Checks and decrypts one SRTP packet in place. Returns the plain RTP length (header included) or
// -1.
int srtp_unprotect(srtp_t *s, srtp_rx_t *st, uint8_t *p, int len);
// Checks and decrypts one SRTCP packet in place. Returns the plain RTCP length or -1.
int srtcp_unprotect(srtp_t *s, uint8_t *p, int len);
