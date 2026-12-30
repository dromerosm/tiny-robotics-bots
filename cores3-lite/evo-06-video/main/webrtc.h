// WebRTC sender, our own: the board is the offerer and sends H.264 video and PCMU audio over one
// UDP socket (BUNDLE, rtcp-mux). Signalling is one HTTPS POST of the SDP offer (WHIP style); ICE
// with host candidates, the board controlling and nominating at once; DTLS 1.2 client (mbedTLS)
// checked against the answer's fingerprint; SRTP AES_CM_128_HMAC_SHA1_80. Incoming RTCP is read
// only for PLI/FIR, which ask for a key frame; incoming audio (PCMU or Opus) goes to the audio
// sink; one data channel ("oai-events", SCTP over the same DTLS) carries text both ways.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"

// Generates the DTLS key and certificate (once; kept until reboot).
int webrtc_init(void);
// Opens the connection to the Worker (url: the talk's https:// URL; token: as for the talk) in the
// background, so the next talk skips the TLS handshake. Used within 50 s, else dropped. Any task.
void webrtc_prewarm(const char *url, const char *token);
#if CONFIG_EVO06_DEBUG
// Debug: https_post of body to url with no token (the Worker answers 404), as a talk's POST.
int webrtc_https_test(const char *url, const char *body, bool *prewarmed, bool *whole, int *len);
extern bool webrtc_warm_dead;
// Debug: drop every nth incoming audio packet, as if the network lost it (0: none).
extern int webrtc_drop_audio;
// Debug: line i of the record of waits over 60 ms and gaps in the incoming audio; -1 past the end.
int webrtc_holds(int i, char *line, int size);
#endif
// Offer to url, connectivity checks and DTLS. 0 when media can flow, or a negative step:
// -1 network (no IP, socket), -2 HTTP, -3 answer, -4 ICE, -5 DTLS, -6 SRTP, -7 cancelled, -8 this
// board (identity, memory, the network task). why gets a short reason. url: https://... only (the
// Worker: certificate checked against the CA bundle, token sent as X-Robot-Token).
int webrtc_connect(const char *url, const char *token, char *why, int why_size);
// The steps webrtc_connect() has passed so far: 0 none, 1 the answer (HTTP), 2 ICE, 3 DTLS.
int webrtc_step(void);
// Cancel (on) a webrtc_connect() going on, from another task: it gives up within about 50 ms,
// except while it waits for the Worker's answer (esp_http_client cannot be cut), and returns -7
// ("cancelled"). Off before the next connect.
void webrtc_cancel(int on);
// ts_us: capture time of the frame. au: one H.264 access unit in Annex B.
void webrtc_video(int64_t ts_us, const uint8_t *au, int len);
// One RTP packet of PCMU (n samples at 8 kHz).
void webrtc_audio(const uint8_t *ulaw, int n);
// Where incoming audio and data channel text go; both are called on the network task.
// One audio payload from the peer: PCMU (u-law, 8 kHz) or, when opus, Opus. p NULL: n packets
// were lost just before the next one (a gap in the sequence numbers), so the sink can conceal them.
typedef void (*webrtc_audio_cb)(const uint8_t *p, int n, bool opus);
// One text message from the data channel: n bytes, ended by a zero (s[n] == 0). s is writable, and
// valid only during the call.
typedef void (*webrtc_text_cb)(char *s, int n);
void webrtc_sinks(webrtc_audio_cb audio, webrtc_text_cb text);
// A text message on the data channel (any task; up to 1023 bytes). 0, or -1 (no call, busy, too
// big).
int webrtc_send_text(const char *s);
int webrtc_channel_open(void); // 1 once the data channel is open
// 1 once after the receiver asked for a key frame (PLI or FIR).
int webrtc_want_key(void);
// Packets and bytes sent, and RTCP received, since connect; 0 while the peer is alive (consent).
int webrtc_stats(char *line, int size);
// 1 while the peer answers our consent checks, 0 once it has not for 30 s (RFC 7675). Cheap: call
// it often.
int webrtc_alive(void);
// The last connect failed at the Worker's certificate check (not the network, not the Worker).
bool webrtc_cert_failed(void);
// The network task's unused stack (bytes) as that task last measured it (each second and as it
// ends); -1 before the first talk.
int webrtc_stack_free(void);
void webrtc_close(void);
