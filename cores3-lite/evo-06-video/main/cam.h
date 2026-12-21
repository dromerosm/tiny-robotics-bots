// GC0308 camera on the CoreS3 Lite: 256x192 YUYV made by the sensor itself (a 512x384 window, 1/2 subsample and
// output crop in its ISP), captured by DMA into two PSRAM buffers in turn. No copy, no conversion on the chip.
// 256x192 was picked over 320x240 and 192x144 for internal RAM and encode time (see the README).
#pragma once
#include <stdint.h>
#include "driver/i2c_master.h"

int gcam_init(i2c_master_bus_handle_t bus);   // camera held in reset, buffers allocated
int gcam_start(void);                         // 0, or -1 (camera) / -2 (capture)
void gcam_stop(void);                         // capture off, camera in reset (call before any restart)
#define CAM_W 256
#define CAM_H 192

// Waits for the next whole frame and holds it: the DMA writes only the other buffer until the next call.
// Returns 0, or -1 without a capture / -2 on timeout. *ts is the time the frame ended (esp_timer, us);
// *seq counts every frame the sensor sent, so gaps are the frames skipped.
int gcam_next(const uint8_t **frame, int64_t *ts, uint32_t *seq);

// Bytes the DMA wrote into the next frame (checks the size the sensor really sends: w*h*2; slow, for tests).
int gcam_check(void);

int gcam_reg(int page, int reg, int val);     // val < 0: read; returns the value, or -1
