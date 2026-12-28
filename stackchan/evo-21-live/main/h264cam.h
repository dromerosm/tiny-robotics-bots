// H.264 encoder for the CoreS3 Lite camera, built on minih264 (CC0). Input: YUYV from the GC0308.
// The caller owns all memory: no allocation happens inside.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int width, height; // multiples of 16; 4:3 like the sensor: 128x96, 192x144, 256x192, 320x240
    int gop;           // key frame every gop frames; 0 = only the first
    int qp;            // fixed quantizer (10..51)
    int speed;         // 0 (best) .. 10 (fastest)
} h264cam_config_t;

typedef struct {
    h264cam_config_t cfg;
    void *enc, *scratch;    // minih264 persistent and scratch memory
    uint8_t *yuv;           // planar 4:2:0 frame (I420); after encode it holds the reconstruction
    uint8_t *uv;            // its two chroma planes: right after the luma, unless the caller moves
                            // them (after h264cam_init) to a block of width * height / 2 bytes
    volatile int force_key; // set by anyone (a receiver's PLI): the next frame is SPS+PPS+IDR
} h264cam_t;

// Bytes the caller must provide: persistent, scratch, and the I420 frame (w*h*3/2).
int h264cam_sizeof(const h264cam_config_t *cfg, int *persist, int *scratch, int *frame);

// Returns 0 on success, or a minih264 status code.
int h264cam_init(h264cam_t *h, const h264cam_config_t *cfg, void *persist, void *scratch,
                 uint8_t *frame);

// Packed YUYV (width x height) into h->yuv. To feed I420 instead, write it to h->yuv directly.
void h264cam_load_yuyv(h264cam_t *h, const uint8_t *yuyv);

// Encodes h->yuv. *out points into scratch memory, valid until the next call.
int h264cam_encode(h264cam_t *h, uint8_t **out, int *len);

#ifdef __cplusplus
}
#endif
