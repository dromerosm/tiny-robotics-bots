// The peer's SDP answer: what our ICE and DTLS need from it. A pure parser, so the host tests can
// run it (tests/host/test_sdp.c).
#pragma once
#include <stdint.h>
#ifdef ESP_PLATFORM
#include "lwip/sockets.h"
#else
#include <netinet/in.h>
#endif

#define SDP_MAX_CAND 8

typedef struct {
    char ufrag[64], pwd[128]; // a=ice-ufrag, a=ice-pwd (the first of each)
    uint8_t fp[32];           // a=fingerprint:sha-256
    char audio[40];           // the m=audio line after "m=audio " ("9 UDP/TLS/RTP/SAVPF 111 0")
    struct sockaddr_in cand[SDP_MAX_CAND]; // IPv4 UDP host candidates of component 1
    int ncand;
} sdp_answer_t;

// Reads the answer in sdp (changed in place: strtok). Returns 0, or -1 with the reason in why.
// Needs ICE credentials, a SHA-256 fingerprint, a=setup:passive on every a=setup line, and at
// least one IPv4 UDP candidate.
int sdp_answer(char *sdp, sdp_answer_t *a, char *why, int ws);
