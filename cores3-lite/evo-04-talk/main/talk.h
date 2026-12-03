// talk: a spoken conversation with OpenAI's Realtime API, full duplex, with
// echo cancelling on both microphones (esp-sr). See talk.c.
#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "esp_http_server.h"

// Start the audio (speaker and microphones) and the echo canceller. It
// runs from then on; with no talk, the speaker plays silence.
esp_err_t talk_start(void);
// Start or end a talk (a session with the Realtime API).
void talk_open(void);
void talk_close(void);
// 03-apps: end any talk and stop the audio, or start it again. talk_start()
// leaves it running.
void talk_suspend(void);
void talk_resume(void);
// True while a talk is open or opening.
bool talk_active(void);
// True once the server listens (the session has started).
bool talk_live(void);
// 03-apps: the last error (empty if none), for the screen.
const char *talk_error(void);
// The loudness of the robot's voice now, 0 to 1, for the mouth.
float talk_level(void);
// 04-talk: true while you speak (the cleaned microphones are loud), and
// while gpt-6-luna works on a task (from its start to the first words).
bool talk_hearing(void);
bool talk_thinking(void);
// 04-talk: true while it takes a picture for gpt-6-luna (the look tool).
bool talk_looking(void);
// 04-talk: the GPT-Live voice for the next talk (a name from voices.c). The
// voice cannot change during a talk.
void talk_set_voice(const char *name);
// GET /talk and POST /talk?start=1|stop=1|test=lanes|test=aec (see talk.c).
esp_err_t talk_get(httpd_req_t *req);
esp_err_t talk_post(httpd_req_t *req);
