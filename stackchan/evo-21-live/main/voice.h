// Call audio between the I2S port (16 kHz) and the network (G.711 u-law, 8 kHz), full duplex.
// Down: u-law from the peer goes through a jitter buffer to a playback task that feeds the speaker
// every 20 ms. Up: the left microphone and the echo reference (the amplifier output,
// sample-aligned) go to 8 kHz, an NLMS echo canceller removes what the speaker put into the
// microphone, and the result is coded to u-law.
//
// Threading rules (voice.c takes no locks):
// - voice_start and voice_stop come from one task at a time (audio.c serialises them).
// - The downlink ring has one producer: voice_rx (PCMU, the network task or the Check screen's
// task) or the
//   opus task (fed by voice_rx_opus from the network task). A peer sends one codec, so only one
//   writes.
// - voice_rx and voice_rx_opus may already run while voice_start is starting (they do nothing until
// it is done),
//   but they must have stopped for good before voice_stop: it frees what they write. session_end
//   guarantees it by closing the network (and clearing the sinks) before audio_talk_stop; the Check
//   screen calls voice_rx (audio_rx) from the same task that stops it.
// - voice_tx runs on the audio task, which audio.c stops before voice_stop.
// - voice_stats and voice_stack_free may run on any task at any time: they read counters only, no
// task handles.
#pragma once
#include <stdint.h>

int voice_start(int aec); // 0 or -1 (no memory, or no Opus decoder); aec 0: no echo canceller
void voice_stop(void);    // idempotent; never from two tasks at once
void voice_rx(const uint8_t *ulaw, int n); // one RTP payload from the peer (see the rules above)
// One Opus RTP payload from the peer (the network task). p NULL: n packets were lost, and the
// decoder conceals up to PLC_MAX of them (packet loss concealment) so the voice has no hole.
void voice_rx_opus(const uint8_t *p, int n);
int voice_opus(void); // 1 when the last voice that came was Opus, 0 PCMU
// 20 ms at 16 kHz (frames = 320): lr = the microphones interleaved, ref = amplifier output. Writes
// frames / 2 u-law bytes to out and returns that count.
int voice_tx(const int16_t *lr, const int16_t *ref, int frames, uint8_t *out);
// Since the last call: played, underruns, drops, echo removed (dB), the decoder's numbers.
void voice_stats(char *line, int size);
int voice_stack_free(void); // the playback task's least unused stack (bytes), -1 before any

// G.711 u-law, one sample.
static inline int ulaw_dec(uint8_t u)
{
    u = ~u;
    const int t = (((u & 0x0f) << 3) + 0x84) << ((u & 0x70) >> 4);
    return (u & 0x80) ? 0x84 - t : t - 0x84;
}

static inline uint8_t ulaw_enc(int s)
{
    const int sign = s < 0 ? 0x80 : 0;
    int v = s < 0 ? -s : s, exp = 7;
    v = (v > 32635 ? 32635 : v) + 0x84;
    for (int k = 0x4000; !(v & k) && exp; k >>= 1)
        exp--;
    return (uint8_t) ~(sign | exp << 4 | (v >> (exp + 3) & 15));
}
