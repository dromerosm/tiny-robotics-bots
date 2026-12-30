// record: a guided recording of the accelerometer, to teach door_nn.c.
//
// The screen asks for one thing at a time ("Open the door"), and every
// reading goes to memory with the time of each request. When the session
// ends, net.c sends it to the kitchen Worker, which keeps it in a private
// bucket. tools/door-nn takes the recordings from there and turns them into
// the model (door_model.h). The file format (.kdr) is in that tool's README.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// What a request asks for: the "kind" in the file.
enum {
    REC_OPEN = 1,
    REC_CLOSE,
    REC_NOTHING,
    REC_KNOCK,
    REC_OTHER,    // shut a drawer or another door
    REC_TAKE_OFF, // take the board off and put it back
    REC_END
};

// Where the last recording is on its way to the Worker.
typedef enum {
    REC_UP_NONE,    // nothing to send: no recording, or this build has no Worker
    REC_UP_WAITING, // not sent yet, or the last try failed and another comes
    REC_UP_SENDING,
    REC_UP_SAVED,
    REC_UP_FAILED, // the Worker said no: it is not tried again
} record_upload_t;

typedef struct {
    bool on;          // a recording runs
    int step, steps;  // which request, of how many
    int kind;         // REC_...
    const char *text; // the request, and a second line or ""
    const char *hint;
    int left_s;  // seconds left for this request
    int samples; // readings so far, or in the last recording
    record_upload_t upload;
    char why[16]; // the last failure: "no answer", "HTTP 507"
} record_state_t;

// Starts a session: false if there is no memory for it, or while the last
// one is being sent. It ends by itself after the last request, or with
// record_stop(). What it took stays in memory, until the next session or a
// restart, for GET /record.
bool record_start(void);
void record_stop(void);
// From the ui task while a session runs: moves on to the next request when
// its time is over. True when the request changed.
bool record_tick(record_state_t *out);
void record_get(record_state_t *out);
// How long a whole session takes.
int record_seconds(void);
// From fridge.c, for each reading while a session runs: its time in ms.
void record_sample(const int16_t xyz[3], int64_t ms);

// For net.c. record_upload_take() gives the last recording as a whole .kdr
// file and its id (16 hex digits), if it still has to go to the Worker; the
// file does not change until record_upload_done() says how it went: the
// HTTP status, or -1 with no answer.
bool record_upload_take(const uint8_t **file, int *len, char id[17]);
void record_upload_done(int status);

// GET /record (token): the last session as a .kdr file; 404 if there is
// none, 409 while one runs. POST /record?start=1 or ?stop=1 (token).
esp_err_t record_http_start(void);
