// video: the camera (GC0308, 256 x 192 YUYV from its own ISP, cam.c) encoded to H.264 in software
// (h264cam, on minih264) for the WebRTC video track: about 12 frames a second in a talk.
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

// Set up the video task, and take the one part of the encoder's memory that is kept in internal
// RAM: call it early, before Wi-Fi. Nothing holds the camera or the rest of the encoder's memory
// until video_on().
esp_err_t video_init(void);
// Test: which part to keep from the next boot on, until a power cycle: 0 the persistent state, 2
// the frame, any other none.
void video_keep(int part);
// Start or stop the camera and the encoder. Frames go to sink while on. The caller makes sure
// nothing else uses the camera (the finder's driver, track.c) from video_on() until video_off()
// returns.
void video_on(video_sink_fn sink);
void video_off(void);
// Frames per second to encode and send, 1 to 15 (the sensor gives up to 25).
void video_set_fps(int fps);
int video_get_fps(void);
// Quantizer, 20 (sharp, big) to 45 (blurred, small); 30 by default. For the next start.
void video_set_qp(int qp);
// The next frame is a key frame (SPS, PPS, IDR): the other side asked for one (RTCP PLI or FIR).
void video_key_frame(void);
// Camera frames and sent frames per second, last second.
float video_cam_fps(void);
float video_sent_fps(void);
int video_encode_ms(void);
// The last error (empty if none).
const char *video_error(void);
// One block of numbers for GET /video.
void video_stats(char *text, size_t size);

// GET /video/frame: the last frame as the encoder rebuilt it (VIDEO_W x VIDEO_H, I420, no header).
esp_err_t video_frame_get(httpd_req_t *req);

// Test: write (val >= 0) and read a GC0308 register on page 0 or 1; video_reg_text() tells the last
// result.
esp_err_t video_reg(int page, int reg, int val);
const char *video_reg_text(void);
