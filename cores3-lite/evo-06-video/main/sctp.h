// One WebRTC data channel (RFC 8831): SCTP over DTLS (RFC 8261), the least of RFC 9260 that a reliable, ordered
// channel needs, and DCEP (RFC 8832) to open it. The board is the DTLS client, so it sends INIT and uses stream 0
// (even ids); an INIT from the peer (collision) is answered too. Received DATA is taken in TSN order only (a gap
// is dropped and left to the sender's retransmission); messages are reassembled up to a fixed size and handed
// over in place, followed by a zero. Not thread-safe: everything runs on the task that reads the DTLS records.
#pragma once
#include <stdint.h>

typedef int (*sctp_out_t)(const uint8_t *pkt, int n);              // one SCTP packet into a DTLS record
// One whole message from the peer: m[n] == 0, m writable and valid only during the call.
typedef void (*sctp_msg_t)(uint8_t *m, int n, int binary);

int sctp_start(const char *label, sctp_out_t out, sctp_msg_t msg);  // 0, or -1 (memory); sends INIT
void sctp_input(const uint8_t *p, int n);      // one SCTP packet from the peer
void sctp_tick(void);                          // retransmissions; call at least every 50 ms
int sctp_send(const char *s, int n);           // a text message: 0, or -1 (channel not open, too big, queue full)
int sctp_open(void);                           // 1 once the association is up and the channel opened
void sctp_stats(char *line, int size);
void sctp_stop(void);
