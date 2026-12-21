// Call audio between the I2S port (16 kHz) and the network (G.711 u-law, 8 kHz), full duplex.
// Down: u-law from the peer goes through a jitter buffer to a playback task that feeds the speaker every 20 ms.
// Up: the left microphone and the echo reference (the amplifier output, sample-aligned) go to 8 kHz, an NLMS
// echo canceller removes what the speaker put into the microphone, and the result is coded to u-law.
#pragma once
#include <stdint.h>

int voice_start(int aec);                      // 0 or -1; aec 0 turns the echo canceller off (for comparison)
void voice_stop(void);
void voice_rx(const uint8_t *ulaw, int n);     // one RTP payload from the peer (any task, one producer)
void voice_rx_opus(const uint8_t *p, int n);   // one Opus RTP payload from the peer (the network task)
int voice_opus(void);                          // 1 when the last voice that came was Opus, 0 PCMU
// 20 ms at 16 kHz (frames = 320): lr = the microphones interleaved, ref = amplifier output. Writes frames / 2
// u-law bytes to out and returns that count.
int voice_tx(const int16_t *lr, const int16_t *ref, int frames, uint8_t *out);
void voice_stats(char *line, int size);
int voice_stack_free(void);                    // the playback task's unused stack (bytes), -1 if none        // since the last call: played, underruns, drops, echo removed (dB)
