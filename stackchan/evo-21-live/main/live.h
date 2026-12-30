// live: a talk with video, over WebRTC, with GPT-Live (gpt-live-1.2).
//
// The board makes the WebRTC offer itself (webrtc.c: PCMU audio out, Opus or
// PCMU in, H.264 video from the camera, and the oai-events data channel) and posts it
// to our Worker (workers/talk-key, POST /rtc) with the robot's token. The
// Worker adds the session with our API key and gives back OpenAI's answer;
// then the board talks to OpenAI directly.
#pragma once

#include <stdint.h>

#include <stdbool.h>
#include "esp_err.h"
#include "esp_http_server.h"

typedef enum { LIVE_OFF, LIVE_CONNECTING, LIVE_TALKING, LIVE_CLOSING } live_state_t;

// Note the free internal RAM after a boot step, for GET /video.
void live_mark(const char *step);
// Set up the tasks. audio_start() and video_init() come first.
esp_err_t live_init(void);
// A function to call before each talk takes the audio, the camera and the internal RAM. It
// returns when the rest of the robot has let go of them (track_quiet). Set once, at boot.
void live_set_quiet_hook(void (*hook)(void));
// Start or end a talk.
void live_start(void);
void live_stop(void);
// Opens the Worker's connection ahead of a talk. Only for tests (POST /video?warm=1): on the robot
// only a tap on the mouth opens a connection.
void live_prewarm(void);
// The check screen takes the audio and the camera (on) and gives them back (off). On fails while a
// talk runs or closes; while held, live_start() starts nothing.
bool live_hold(bool on);
live_state_t live_state(void);
// Send the camera during the talk (off at start: OpenAI bills video time).
// Off, the camera and the encoder stop; the video track stays in the
// session. On again, the video starts with a key frame.
void live_camera(bool on);
bool live_camera_on(void);
// True while the session is on standby (no speech for a while): cheaper,
// no video sent, and the next words wake it.
bool live_standby(void);
// Seconds since the session started (0 before), and seconds of standby
// left before the talk ends by itself.
int live_seconds(void);
int live_standby_left(void);
// The steps of a talk being set up, for the screen: 0 none, 1 the Worker
// answered, 2 the network path (ICE), 3 the secure link (DTLS), 4 live.
int live_step(void);
// The newest turn of the talk: its words into dst (the end, if long) and
// true if it is the bot's. False if nobody has said anything yet.
bool live_last_turn(char *dst, int size, bool *bot);
// The voice for the next talk (a name the Worker knows; it checks).
void live_set_voice(const char *name);
// For the screen: the last error, and the last words of each side.
const char *live_error(void);
// Counts the errors set: the screen hides the one it dismissed, not the ones after it.
uint32_t live_error_seq(void);
// The whole talk so far (cleared when it ends): turns that start with
// '\x01' (you) or '\x02' (the bot). Copies the newest size - 1 bytes into
// dst and returns how many; *version changes whenever the talk does.
int live_talk_copy(char *dst, int size, unsigned *version);
unsigned live_talk_version(void);
// For the screen: audio packets per second sent and received, last second.
// A talk went live since the boot. The camera and audio numbers keep the last talk's after it ends.
bool live_talked(void);
int live_audio_tx(void);
int live_audio_rx(void);
// GET /video: state and numbers. POST /video (token): start=1, stop=1,
// cam=0|1, fps=N, qp=N, volume=N, aec=0|1|2, voice=NAME, and with no talk
// test=cam|encode|off (the camera alone, or camera and encoder, no network).
esp_err_t live_get(httpd_req_t *req);
esp_err_t live_post(httpd_req_t *req);
