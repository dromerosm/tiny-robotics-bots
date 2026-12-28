// audio: the speaker and the two microphones in a talk, full duplex, with our own echo canceller
// (voice.c).
//
// The I2S port runs only during a talk: audio_talk_start() turns the ES7210, the AW88298 and the
// port on (codec.c), starts the playback of their voice and a task that, every 20 ms, takes the
// microphones and the echo reference, cancels the echo and gives 160 bytes of u-law (8 kHz) to
// send. Out of a talk the audio is off: no current, no CPU, nothing for the sleep to stop.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define AUDIO_RATE 16000

// At boot: takes tr_board's I2C bus. The chips are set up at each talk.
esp_err_t audio_start(void);
// True once audio_start() has worked; a talk needs it.
bool audio_ready(void);

typedef void (*audio_send_fn)(const uint8_t *ulaw, int n);
// The talk's audio on: send gets each 20 ms of cleaned microphone sound. ESP_OK,
// ESP_ERR_INVALID_STATE if the audio is already in use (one talk or Check at a time), or an error
// (the codec, no memory, no Opus decoder).
esp_err_t audio_talk_start(audio_send_fn send);
// Stops the sending task only: nothing calls send after it returns. Their voice still plays. Any
// task.
void audio_send_stop(void);
// Everything off (calls audio_send_stop() first). Any task, any number of times: it returns once
// all is off. Nothing may call audio_rx() or audio_rx_opus() any more (see voice.h).
void audio_talk_stop(void);
// Their voice (one RTP payload of u-law), from the network task.
void audio_rx(const uint8_t *ulaw, int n);
// Their voice as Opus (one RTP payload): decoded to 16 kHz on core 0. Twice the bandwidth of PCMU.
void audio_rx_opus(const uint8_t *p, int n);
// True when the last of their voice came as Opus.
bool audio_rx_is_opus(void);
// Loudness now, 0 to 1, of the microphone sound we send (after the echo canceller).
float audio_mic_level(void);
// Loudness now, 0 to 1, of what the speaker plays (their voice).
float audio_speaker_level(void);
// The microphones muted: we send silence. Off at each talk's start.
void audio_mute(bool on);
bool audio_muted(void);
// Speaker volume, 0 to 100 (also during a talk).
void audio_volume(int percent);
int audio_get_volume(void);
// The echo canceller: 0 off, 1 linear, 2 linear and residual suppression (the default). For the
// next talk.
void audio_aec(int mode);
// One block of numbers for GET /video.
void audio_stats(char *text, size_t size);
