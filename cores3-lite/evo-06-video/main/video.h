// video: the camera (GC0308, 256 x 192 YUYV from its own ISP, cam.c) encoded to H.264 in software (h264cam,
// on minih264) for the WebRTC video track: about 12 frames a second in a talk.
#pragma once

#include "esp_http_server.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// What we encode and send: the camera's own size (cam.h).
#define VIDEO_W 256
#define VIDEO_H 192

// One encoded frame (Annex B, with start codes) and the time it was taken (esp_timer, us).
typedef void (*video_sink_fn)(const uint8_t *h264, int len, int64_t ts_us);

// Power the camera, find the sensor and take the encoder's memory (internal RAM first, so call it early).
esp_err_t video_init(void);
// Start or stop the camera and the encoder. Frames go to sink while on.
void video_on(video_sink_fn sink);
void video_off(void);
// Frames per second to encode and send, 1 to 15 (the sensor gives up to 25).
void video_set_fps(int fps);
int video_get_fps(void);
// Quantizer, 20 (sharp, big) to 45 (blurred, small); 30 by default. For the next start.
void video_set_qp(int qp);
// The next frame is a key frame (SPS, PPS, IDR): the other side asked for one (RTCP PLI or FIR).
void video_key_frame(void);
// For the screen: camera frames and sent frames per second, last second.
float video_cam_fps(void);
float video_sent_fps(void);
int video_encode_ms(void);
// The last error (empty if none).
const char *video_error(void);
// One block of numbers for GET /video.
void video_stats(char *text, size_t size);

// GET /video/frame: the last frame as the encoder rebuilt it (VIDEO_W x VIDEO_H, I420, no header).
esp_err_t video_frame_get(httpd_req_t *req);

// For the screen: the last frame sent, w x h RGB565 in the screen's byte order, into dst. False when there is
// none yet. A new copy is made once this one is read: video_preview_count() changes with it.
bool video_preview(uint16_t *dst, int w, int h);
unsigned video_preview_count(void);

// Test: write (val >= 0) and read a GC0308 register on page 0 or 1; video_reg_text() tells the last result.
esp_err_t video_reg(int page, int reg, int val);
const char *video_reg_text(void);
