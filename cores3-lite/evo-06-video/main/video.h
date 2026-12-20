// video: the camera (GC0308, 320 x 240 YUV422) through Espressif's V4L2
// driver (esp_video), encoded to H.264 in software (esp_h264) a few times a
// second, for the WebRTC video track.
#pragma once

#include "esp_http_server.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// The camera's size, and the size we encode and send: every other pixel and
// line. At 320 x 240 the encoder slowed Opus too much in a talk.
#define CAM_W   320
#define CAM_H   240
#define VIDEO_W 160
#define VIDEO_H 120

// One encoded frame (Annex B, with start codes), its time in ms.
typedef void (*video_sink_fn)(const uint8_t *h264, int len, uint32_t pts_ms);

// Power the camera, find the sensor and open the video device. Call it
// before audio_start(): xiaozhi-esp32 sets the camera up before the audio
// on this board too.
esp_err_t video_init(void);
// Start or stop the camera and the encoder. Frames go to sink while on.
void video_on(video_sink_fn sink);
void video_off(void);
bool video_running(void);
// Frames per second to encode and send, 1 to 15 (the sensor gives 20).
void video_set_fps(int fps);
int video_get_fps(void);
// Target bitrate in kbit/s.
void video_set_kbps(int kbps);
// The next frame starts a new picture (an IDR frame): the other side asked
// for one (RTCP PLI). The software encoder cannot force one, so it restarts.
void video_key_frame(void);
// For the screen: camera frames and sent frames per second, last second.
float video_cam_fps(void);
float video_sent_fps(void);
int video_encode_ms(void);
// The last error (empty if none).
const char *video_error(void);
// One block of numbers for GET /video.
void video_stats(char *text, size_t size);

// GET /video/frame: the last frame encoded, as it went to the encoder
// (VIDEO_W x VIDEO_H, I420, no header), to see what the model sees.
esp_err_t video_frame_get(httpd_req_t *req);

// For the screen: the last frame sent, w x h RGB565 in the screen's byte
// order, into dst. False when there is none yet. video_preview_count()
// changes with each new frame.
bool video_preview(uint16_t *dst, int w, int h);
unsigned video_preview_count(void);

// Test: write (val >= 0) and read a GC0308 register on page 0 or 1;
// video_reg_text() tells the last result.
esp_err_t video_reg(int page, int reg, int val);
const char *video_reg_text(void);
