// audio: the speaker and both microphones at 16 kHz, full duplex, with
// esp-sr's echo canceller. The same path as 04-talk (talk.c), without the
// network: live.c takes the cleaned sound from here and gives back the voice.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define AUDIO_RATE 16000

// Start the audio and the echo canceller. It runs from then on; with no
// voice to play, the speaker plays silence.
esp_err_t audio_start(void);

// True once audio_start() has worked; a talk needs it.
bool audio_ready(void);

// Test: what audio_play() gets goes to the cleaned microphone sound instead
// of the microphone, to check the way up without anyone speaking.
void audio_loopback(bool on);

// The last n samples of the cleaned microphone sound (at most 2 s), sent or
// not: for GET /video/mic.
int audio_clean_last(int16_t *dst, int n);
// The cleaned microphone sound, ready to send: how many samples are waiting,
// and take up to n of them (returns how many it took).
int audio_clean_available(void);
int audio_clean_read(int16_t *samples, int n);
// Drop what is waiting (no talk to send it to).
void audio_clean_flush(void);
// The voice to play (16 kHz mono), and drop what is still waiting.
void audio_play(const int16_t *samples, int n);
void audio_play_flush(void);
// The robot is speaking: its voice is playing, or played less than 700 ms ago.
bool audio_voice_active(void);
// Loudness now, 0 to 1, of the cleaned microphones.
float audio_mic_level(void);
// Speaker volume, 0 to 100.
void audio_volume(int percent);
// One block of numbers for GET /video.
void audio_stats(char *text, size_t size);
