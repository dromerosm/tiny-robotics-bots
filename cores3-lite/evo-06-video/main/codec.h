// Microphones and speaker of the CoreS3 Lite, full duplex on one I2S port in 16-bit TDM, 4 slots (64 bit clocks
// per sample), the ESP32-S3 as clock master (MCLK G0 = 256 fs, BCLK G34, WS G33).
// In: ES7210 on G14. Inputs 0 and 2 are the microphones; input 1 is the speaker amplifier's output, read here as
// the level of what is playing and the echo reference.
// Out: AW88298 amplifier on G13: it reads the frame as 64 fs I2S and plays slot 0.
#pragma once
#include <stdint.h>
#include "driver/i2c_master.h"

// 0, or -1 (I2S), -2 (ES7210 or AW9523), -3 (AW88298). vol_db: speaker attenuation, 0 (loudest) to 60.
int codec_start(i2c_master_bus_handle_t bus, int rate, int gain_db, int vol_db);
// The two microphones interleaved, and (if ref is not NULL) the amplifier output in the same frames: the echo
// reference, sample-aligned with the microphones. Returns frames or -1.
int codec_read(int16_t *lr, int16_t *ref, int frames);
int codec_play(const int16_t *mono, int frames);   // blocks while the DMA is full (paces the caller); frames or -1
int codec_out_level(void);                     // RMS of the amplifier output (input 1) since the last call
int codec_volume(int vol_db);                 // speaker attenuation now, 0 to 60 dB; 0 or -1
void codec_stop(void);
