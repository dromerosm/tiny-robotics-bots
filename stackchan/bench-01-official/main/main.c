// bench-01: 20-sleep, plus two switches to compare our way of following a
// face and of looking for people with M5Stack's own (track.c, official.c):
//
//   POST /face?bench=official,home   the follow rule (ours, official) and the
//                               search with no face (watch, home, idle)
//                               (token needed)
//   POST /face?mark=1           a "mark" line in /track.csv (token needed)
//
// The rest of this file is 20-sleep's:
//
// 20-sleep: 19-watch, but on battery the robot sleeps after 2 minutes with
// no face, with Wi-Fi connected, and a touch on the head wakes it (see
// "Sleep" below).
//
// As in 19-watch: the look for movement is apart from the face find
// (watch.c). With no face the finder looks at a frame 10 times per second,
// not 2, compares it with the one from 0.4 s before, and the head turns only
// when 2 of the last 3 frames show movement at about the same place.
//
// As in 18-aim: the head keeps to one face and aims at where that face is
// now (aim.c). With no face in sight the head turns toward what moves in
// front of the camera (track.c). The light and proximity sensor (light.c)
// says when the room is too dark for that, and when something is right in
// front of the camera.
//
// The face finder and the echo canceller need the same core, a talk needs
// the internal RAM the camera uses, and motors make noise in the
// microphones. So they take turns:
// - with no talk and no recording, the camera and the face model run, the
//   head follows a face, and turns toward movement when there is none.
//   The eyes and mouth lead the head. The echo canceller rests;
// - when a talk or a recording starts, the finder stops, the camera and the
//   model give their memory back, and the servos lose their power. Then the
//   echo canceller works (talk.c). The head stays where it was: on you;
// - when it ends, the echo canceller rests and following starts again.
//
// The rest is 14-record. Tap the mouth on the screen to start a talk with
// GPT-Live, and tap it again to end it. So does POST /talk?start=1 or
// stop=1. A talk ends by itself after 5 minutes. Tap the right eye to record
// the room (rec.c), and tap it again to stop. No talk while it records.
//
// A touch on the head only changes the face: happy eyes (^ ^) for 1.5 s.
//
// The face's color: white off, yellow while a talk connects, blue while the
// robot listens, red while it records, orange if the uploads fall behind,
// pale red while the last pieces go up. The 12 side LEDs say where the talk
// is too: yellow, one more LED on each side every 200 ms, while it connects;
// all blue while the robot listens; off with no talk.
//
//   GET  /face                  the screen, the talk, the recording and the
//                               finder, in short. The page at /app makes
//                               its Face buttons from these lines
//   POST /face?blink=1          blink once (token needed)
//   POST /face?follow=0|1       stop or start following faces (token needed)
//   POST /face?view=face|status|track   change the screen (token needed)
//   POST /face?half=21,16.5&fix=1&kick=y15   compare follow settings (token needed)
//   POST /face?smooth=250,0.65,0.08   follow moves: shortest (ms), gain, where they
//                               stop (token needed)
//   POST /face?zoom=0|1&score=0.35,0.5   the crop off or on, the face models' scores
//                               (token needed)
//   POST /face?aim=1,0.5,0.1,300   which face and where it is now: on or off, the
//                               filter's alpha and beta, the longest look ahead in
//                               ms (token needed)
//   POST /face?motion=10,6,0.5,2500,30   movement: cell change, fewest cells, dark
//                               lux, wait after the torque goes off, near (token needed)
//   POST /face?watch=100,400,2   the look for movement: every so many ms, against
//                               the frame from so many ms before, frames of the
//                               last 3 that must agree (token needed)
//   GET  /talk, POST /talk      see talk.c
//   GET  /rec, POST /rec        see rec.c
//   GET  /track.csv             the record of finds and head moves (events.c)
//   GET  /cam, POST /cam        camera test and registers (see cam_get)
//
// Tap the left eye: the camera on the screen, 320 x 240, with a box on each
// face the finder sees, green for the one the head follows, and the center
// of the frame. It shows that following works. A tap closes it, and so does
// a talk or a recording, because the camera stops then.
//
// The StickS3 remote (remote.c, sticks3/02-remote): while the stick is in
// remote mode, following stops and the head goes where the stick tilts, as
// long as the stick's KEY1 is held. Not during a talk or a recording, and
// not while the camera view is open.
//
// Hold a hand right in front of the camera (the proximity sensor) for 1 s:
// the status screen (tr_screen), one section per page: battery, robot,
// network (with the update token), touch and motion, and the room. PREV and
// NEXT change the section. X closes it, and so does the hand again.
//
// Sleep: on battery, after 2 minutes with no face (and no touch, talk or
// recording) the robot sleeps: the finder, the camera, the servos, the
// screen and its touch chip, the speaker and the microphones stop, the
// robot no longer listens for the stick, and the CPU uses light sleep. Wi-Fi
// stays connected. A touch on the head wakes it (not the screen). A talk or
// a recording started from the page wakes it too. "Sleep now" on the page,
// or POST /sleep?now=1, still works.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "events.h"
#include "light.h"
#include "rec.h"
#include "remote.h"
#include "talk.h"
#include "track.h"
#include "tr_board.h"
#include "tr_ota.h"
#include "tr_screen.h"
#include "tr_web.h"

#define SLEEP_AFTER_S 120 // with no face, on battery

#define FRAME_MS 66 // about 15 frames per second
#define BG       TR_LCD_RGB(0, 0, 0)
#define FG       TR_LCD_RGB(255, 255, 255)
// The face's color says where the talk is: white off, yellow while it
// connects (3 to 4 s), blue once the robot listens.
#define CONNECTING   TR_LCD_RGB(255, 200, 0)
#define LISTENING    TR_LCD_RGB(80, 200, 255)
#define RECORDING    TR_LCD_RGB(255, 40, 40)   // red while it records
#define BEHIND       TR_LCD_RGB(255, 120, 0)   // orange: it records, but the uploads fall behind
#define UPLOADING    TR_LCD_RGB(255, 140, 140) // pale red: stopped, still uploading
#define BRIGHTNESS   20                        // screen backlight, in %
#define HAPPY_US     (1500 * 1000)             // happy eyes after a touch on the head
#define NEAR_HOLD_US (1000 * 1000)             // a hand this long in front: the status screen
#define LED_STEP_US  (200 * 1000)              // one more LED each step while a talk connects
#define EYE_FOLLOW_X 40.0f // pixels the eyes and mouth move with the face at the frame's edge
#define EYE_FOLLOW_Y 25.0f

typedef enum { VIEW_FACE, VIEW_STATUS, VIEW_TRACK, VIEW_COUNT } view_t;
static const char *view_names[] = {"face", "status", "track"};
static volatile view_t want_view = VIEW_FACE; // set by POST /face?view=..
static volatile bool view_request;
static volatile view_t shown = VIEW_FACE; // the view on the screen now, for GET /face
static volatile bool blink_now;
static volatile bool follow = true; // POST /face?follow=0 stops the finder

typedef struct {
    int dx, dy; // the eyes and mouth look at the face the head follows
    bool closed;
    bool happy; // after a touch on the head: eyes like ^ ^
    uint16_t color;
    int mouth; // extra mouth height in pixels, while the robot speaks
} face_t;

// The color of one pixel of the face: two eyes and a mouth on black.
static uint16_t face_pixel(int x, int y, void *ctx)
{
    const face_t *f = ctx;
    for (int i = 0; i < 2; i++) {
        const int cx = (i ? 225 : 95) + f->dx, cy = 95 + f->dy;
        if (f->closed) {
            if (abs(x - cx) <= 18 && abs(y - cy) <= 3) {
                return f->color;
            }
        } else if (f->happy) {
            // The top half of a ring, 5 pixels thick, a little lower than
            // the round eye.
            const int d2 = (x - cx) * (x - cx) + (y - cy - 6) * (y - cy - 6);
            if (y <= cy + 6 && d2 <= 18 * 18 && d2 >= 13 * 13) {
                return f->color;
            }
        } else if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 16 * 16) {
            return f->color;
        }
    }
    if (x >= 120 + f->dx && x < 200 + f->dx && y >= 160 + f->dy - f->mouth / 2 &&
        y < 165 + f->dy + f->mouth / 2) {
        return f->color;
    }
    return BG;
}

// The left eye, with room for a finger.
static bool on_left_eye(int x, int y)
{
    return x >= 40 && x < 160 && y >= 45 && y < 135;
}

// The right eye (on the screen's right), with room for a finger.
static bool on_right_eye(int x, int y)
{
    return x >= 185 && x < 265 && y >= 55 && y < 135;
}

// The mouth, with some room around it for a finger.
static bool on_mouth(int x, int y)
{
    return x >= 90 && x < 230 && y >= 135 && y < 200;
}

// The side LEDs say where the talk is: off, connecting (yellow, filling up
// from one LED to six on each side, again and again) or listening (blue).
// Only a change goes over I2C. With a battery under 3.6 V tr_led_show()
// refuses, and the LEDs stay off.
static void leds_step(int64_t now, bool off)
{
    static int shown = -1; // 0 off, 1 to 6 yellow LEDs on each side, 7 all blue
    static int64_t next_step;
    int want = 0;
    if (off) {
        want = 0;
    } else if (talk_live()) {
        want = 7;
    } else if (talk_active()) {
        if (shown < 1 || shown > 6) {
            want = 1;
            next_step = now + LED_STEP_US;
        } else if (now >= next_step) {
            want = shown % 6 + 1;
            next_step = now + LED_STEP_US;
        } else {
            want = shown;
        }
    }
    if (want == shown) {
        return;
    }
    for (int i = 0; i < TR_LED_COUNT / 2; i++) {
        uint8_t r = 0, g = 0, b = 0;
        if (want == 7) {
            g = 40, b = 120;
        } else if (i < want) {
            r = 120, g = 90;
        }
        // 0 to 5 on the left and 6 to 11 on the right: both fill the same way.
        tr_led_set(i, r, g, b);
        tr_led_set(i + TR_LED_COUNT / 2, r, g, b);
    }
    // One try per change: a low battery refuses every time, so no retry.
    tr_led_show();
    shown = want;
}

static void face_task(void *arg)
{
    const bool screen = tr_lcd_init() == ESP_OK;
    if (screen) {
        tr_lcd_brightness(BRIGHTNESS);
    }
    int64_t next_blink = esp_timer_get_time() + 2000000, blink_end = 0, next_update = 0;
    face_t drawn = {.mouth = -1};
    view_t open = VIEW_FACE;
    bool was_down = false;
    int tap_x = 0, tap_y = 0;
    float mouth = 0, eye_x = 0, eye_y = 0;
    int64_t touch_ok_at = 0, happy_end = 0, near_since = 0;
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        shown = open;
        // Asleep: nothing to draw and nobody to follow. Wait, then draw the
        // face again. The touch that wakes the robot does nothing else.
        if (tr_sleep_asleep()) {
            track_show(false); // the camera view closes too
            leds_step(0, true);
            tr_sleep_wait_awake();
            open = VIEW_FACE;
            was_down = false;
            drawn.mouth = -1;
            touch_ok_at = esp_timer_get_time() + 500000;
            wake = xTaskGetTickCount();
            continue;
        }
        const int64_t now = esp_timer_get_time();

        // The light sensor, every 200 ms.
        light_poll(now);
        static bool near_was;
        const bool near = light_near();
        if (near && !near_was) {
            events_note('N');
            near_since = now;
        } else if (!near && near_was) {
            // The hand goes away: the frames with it and without it differ,
            // but that is not movement in the room.
            track_settle(now);
        }
        near_was = near;
        // A hand held in front for NEAR_HOLD_US opens or closes the status
        // screen, once: it must go away before it counts again.
        const bool hand = near && near_since && now - near_since >= NEAR_HOLD_US;
        if (hand) {
            near_since = 0;
        }

        // A touch on the head only changes the face: happy eyes. One stroke
        // gives many touches (12 in a second); each one makes them last.
        if (tr_head_touch() && now >= touch_ok_at) {
            happy_end = now + HAPPY_US;
        }
        leds_step(now, false);

        // The head follows a face, but not during a talk or a recording.
        // The camera runs while the head follows, or the camera view is
        // open. When neither wants it any more, it stops and gives its
        // memory back.
        const bool quiet = talk_quiet() || rec_active();
        // The remote moves the head itself: no camera and no finder then.
        const bool remote = remote_active(now) && !quiet && open != VIEW_TRACK;
        const bool camera = (follow && !remote) || open == VIEW_TRACK;
        static bool camera_was, remote_was;
        if (camera_was && !camera && !quiet) {
            track_quiet();
        }
        camera_was = camera;
        track_step(now, quiet || !camera, follow);
        if (remote) {
            remote_step(now);
        } else if (remote_was && !camera && !quiet) {
            tr_web_head_off(); // nobody follows: no torque and no servo power
        }
        remote_was = remote;

        // A tap is a touch that ends: act on where the finger was last.
        int x, y;
        const bool down = screen && tr_touch_read(&x, &y);
        if (down) {
            tap_x = x;
            tap_y = y;
        }
        const bool tap = was_down && !down;
        was_down = down;
        // The camera view: every frame the finder took, with a box on each
        // face. A tap closes it. So does a talk or a recording, because the
        // camera stops then.
        if (open == VIEW_TRACK && !view_request) {
            if (tap || quiet) {
                ESP_LOGI("face", "camera view closed");
                track_show(false);
                open = VIEW_FACE;
                drawn.mouth = -1; // draw the face again
            } else {
                track_frame();
                vTaskDelay(1); // one tick for the tasks below ours
            }
            wake = xTaskGetTickCount();
            continue;
        }
        if (view_request) {
            view_request = false;
            track_show(false);
            open = want_view;
            drawn.mouth = -1;
            if (open == VIEW_STATUS) {
                tr_status_open();
                next_update = now + 1000000;
            }
        }
        if (open == VIEW_FACE && tap && on_left_eye(tap_x, tap_y) && !quiet) {
            open = VIEW_TRACK;
        }
        if (open == VIEW_TRACK) { // from the tap, or from the page
            if (quiet) {
                open = VIEW_FACE; // no camera now
            } else {
                ESP_LOGI("face", "camera view open");
                track_show(true);
            }
            continue;
        }
        if (tap && open == VIEW_FACE && on_right_eye(tap_x, tap_y)) {
            if (rec_listening()) {
                ESP_LOGI("face", "right eye: stop recording");
                rec_stop();
            } else if (!talk_active()) {
                ESP_LOGI("face", "right eye: record");
                rec_start();
            }
        } else if (tap && open == VIEW_FACE && on_mouth(tap_x, tap_y)) {
            if (rec_active()) {
                ESP_LOGI("face", "mouth: recording, no talk");
            } else if (talk_live()) {
                ESP_LOGI("face", "mouth: end the talk");
                talk_close();
            } else if (talk_active()) {
                ESP_LOGI("face", "mouth: still connecting, the talk stays");
            } else {
                ESP_LOGI("face", "mouth: start a talk");
                talk_open();
            }
        } else if (hand && open == VIEW_FACE) {
            ESP_LOGI("face", "hand in front: status screen");
            open = VIEW_STATUS;
            tr_status_open();
            next_update = now + 1000000;
        } else if (hand && open == VIEW_STATUS) {
            open = VIEW_FACE;
            drawn.mouth = -1; // draw the face again
        } else if (tap && open == VIEW_STATUS) {
            if (tr_screen_on_bar(tap_y)) {
                open = VIEW_FACE;
                drawn.mouth = -1; // draw the face again
            } else {
                tr_status_tap(tap_x, tap_y); // PREV or NEXT
                next_update = now + 1000000;
            }
        }
        if (open == VIEW_STATUS) {
            if (now >= next_update) { // new numbers every second
                tr_status_update();
                next_update = now + 1000000;
            }
            vTaskDelayUntil(&wake, pdMS_TO_TICKS(FRAME_MS));
            continue;
        }

        if (blink_now || now >= next_blink) {
            blink_now = false;
            blink_end = now + 150000;
            next_blink = now + 2500000 + esp_random() % 3000000;
        }
        mouth += (talk_level() * 30.0f - mouth) * 0.5f;
        // The eyes and mouth look at the face, and come back to the center
        // as the head catches up. Halfway each frame: smooth, but quick.
        float to_x, to_y;
        track_eyes(&to_x, &to_y);
        eye_x += (to_x * EYE_FOLLOW_X - eye_x) * 0.5f;
        eye_y += (to_y * EYE_FOLLOW_Y - eye_y) * 0.5f;
        const face_t f = {
            .dx = (int)lroundf(eye_x),
            .dy = (int)lroundf(eye_y),
            // Something right in front of the camera: the eyes close.
            .closed = now < blink_end || near,
            .happy = now < happy_end,
            .color = rec_behind()      ? BEHIND
                     : rec_listening() ? RECORDING
                     : rec_active()    ? UPLOADING
                     : talk_live()     ? LISTENING
                     : talk_active()   ? CONNECTING
                                       : FG,
            .mouth = (int)lroundf(mouth) & ~1,
        };
        if (screen &&
            (f.dx != drawn.dx || f.dy != drawn.dy || f.closed != drawn.closed ||
             f.happy != drawn.happy || f.color != drawn.color || f.mouth != drawn.mouth)) {
            tr_lcd_render(face_pixel, (void *)&f);
            drawn = f;
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(FRAME_MS));
    }
}

// Before sleep, in the sleep task: the finder stops the camera, so the sleep
// step can cut its power, and the servos stay off. track_step() starts it
// all again after the robot wakes.
static void on_sleep(bool going_to_sleep)
{
    if (going_to_sleep) {
        track_quiet();
    }
    remote_sleep(going_to_sleep);
}

static esp_err_t face_get(httpd_req_t *req)
{
    // The page (tr_web) shows a pair of buttons for each of the lines
    // "talk:", "recording:" and "following:", and fills the button of the
    // mode the robot is in. "view:" is the screen now, also after a tap.
    static char text[1280];
    int n = snprintf(text, sizeof(text),
                           "views: face status track\nview: %s\ntalk: %s\nrecording: %s\n"
                           "following: %s\n",
                           view_names[shown],
                           talk_live()     ? "on, the robot listens"
                           : talk_active() ? "connecting"
                                           : "off",
                           rec_behind()      ? "on, the uploads are behind"
                           : rec_listening() ? "on"
                           : rec_active()    ? "stopped, the last pieces go up"
                                             : "off",
                           follow ? "on" : "off");
    n += track_bench_status(text + n, sizeof(text) - n);
    const int t = track_status(text + n, sizeof(text) - n);
    if (t >= 0 && n + t < (int)sizeof(text)) {
        light_status(text + n + t, sizeof(text) - n - t);
    }
    return httpd_resp_sendstr(req, text);
}

static esp_err_t face_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char query[64], value[8];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        if (httpd_query_key_value(query, "blink", value, sizeof(value)) == ESP_OK) {
            blink_now = true;
        }
        if (httpd_query_key_value(query, "follow", value, sizeof(value)) == ESP_OK) {
            follow = value[0] != '0'; // the face task stops the camera if nobody needs it
        }
        // To compare settings: half=21,16.5 (degrees from the center to the
        // frame's edge, yaw and pitch), fix=0|1 (the delay fix), kick=y15 or
        // p-10 (turn the head away; following brings it back).
        char tune[24];
        if (httpd_query_key_value(query, "half", tune, sizeof(tune)) == ESP_OK) {
            float y = 0, p = 0;
            sscanf(tune, "%f,%f", &y, &p);
            track_tune(y, p, -1);
        }
        if (httpd_query_key_value(query, "fix", value, sizeof(value)) == ESP_OK) {
            track_tune(0, 0, value[0] != '0');
        }
        // motion=10,6,0.5,2500,30: the brightness change that makes a cell
        // count, the fewest cells that count as movement, the lux below which
        // the room is too dark for it, the wait in ms after the torque goes
        // off, and the proximity above the empty reading that counts as near.
        if (httpd_query_key_value(query, "motion", tune, sizeof(tune)) == ESP_OK) {
            int diff = 0, min = 0, settle = 0, near = 0;
            float dark = -1;
            sscanf(tune, "%d,%d,%f,%d,%d", &diff, &min, &dark, &settle, &near);
            track_motion_tune(diff, min, settle);
            light_set(dark, near);
        }
        // watch=100,400,2: how often the finder looks for movement (ms), how
        // old the frame it compares with is (ms), and how many of the last 3
        // frames must agree.
        if (httpd_query_key_value(query, "watch", tune, sizeof(tune)) == ESP_OK) {
            int ms = 0, ref_ms = 0, need = 0;
            sscanf(tune, "%d,%d,%d", &ms, &ref_ms, &need);
            track_watch(ms, ref_ms, need);
        }
        // zoom=0|1 turns the crop off or on. score=0.35,0.5 sets the score
        // the two face models need (MSR, MNP).
        if (httpd_query_key_value(query, "zoom", value, sizeof(value)) == ESP_OK) {
            track_zoom(value[0] != '0', 0, 0);
        }
        if (httpd_query_key_value(query, "score", tune, sizeof(tune)) == ESP_OK) {
            float msr = 0, mnp = 0;
            sscanf(tune, "%f,%f", &msr, &mnp);
            track_zoom(-1, msr, mnp);
        }
        // aim=1,0.5,0.1,300: the aim on or off, the filter's alpha and beta, and
        // how far ahead it looks at most (ms).
        if (httpd_query_key_value(query, "aim", tune, sizeof(tune)) == ESP_OK) {
            int on = -1, lead_ms = -1;
            float alpha = 0, beta = 0;
            sscanf(tune, "%d,%f,%f,%d", &on, &alpha, &beta, &lead_ms);
            track_aim(on, alpha, beta, lead_ms);
        }
        // smooth=250,0.65,0.08: the shortest follow move (ms), the part of the
        // way to the face each move goes, and where following stops.
        if (httpd_query_key_value(query, "smooth", tune, sizeof(tune)) == ESP_OK) {
            int min_ms = 0;
            float gain = 0, out = 0;
            sscanf(tune, "%d,%f,%f", &min_ms, &gain, &out);
            track_smooth(min_ms, gain, out);
        }
        // bench-01. bench=official,home: the follow rule (ours or official)
        // and the search with no face (watch, home or idle). One name alone
        // changes only that one. mark=1: a "mark" line in /track.csv.
        if (httpd_query_key_value(query, "bench", tune, sizeof(tune)) == ESP_OK) {
            static const char *const follows[] = {"ours", "official"};
            static const char *const searches[] = {"watch", "home", "idle"};
            int f = -1, s = -1;
            for (char *word = strtok(tune, ","); word; word = strtok(NULL, ",")) {
                for (int i = 0; i < 2; i++) {
                    if (strcmp(word, follows[i]) == 0) {
                        f = i;
                    }
                }
                for (int i = 0; i < 3; i++) {
                    if (strcmp(word, searches[i]) == 0) {
                        s = i;
                    }
                }
            }
            track_bench(f, s);
        }
        if (httpd_query_key_value(query, "mark", value, sizeof(value)) == ESP_OK) {
            static int marks;
            events_mark(++marks);
        }
        if (httpd_query_key_value(query, "kick", value, sizeof(value)) == ESP_OK) {
            track_kick(value[0], strtof(value + 1, NULL));
        }
        if (httpd_query_key_value(query, "view", value, sizeof(value)) == ESP_OK) {
            for (int v = 0; v < VIEW_COUNT; v++) {
                if (strcmp(value, view_names[v]) == 0) {
                    want_view = v;
                    view_request = true;
                }
            }
        }
    }
    return face_get(req);
}

// GET /cam: the camera test (frames per second, brightness) and the GC0308
// registers that set the frame time and the exposure. POST /cam?reg=0x01&val=0x40
// (token needed) writes one, to try a setting without a new build.
static esp_err_t cam_get(httpd_req_t *req)
{
    static const uint8_t regs[] = {0x01, 0x02, 0x03, 0x04, 0x0f, 0x12, 0xd2, 0xd3, 0xe2, 0xe3,
                                   0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xfa};
    static char text[512];
    int at = track_cam_test(text, sizeof(text));
    for (size_t i = 0; i < sizeof(regs) && at < (int)sizeof(text) - 16; i++) {
        at += snprintf(text + at, sizeof(text) - at, "0x%02X=0x%02X%s", regs[i] & 0xFF,
                       track_cam_reg(regs[i], -1) & 0xFF, i % 8 == 7 ? "\n" : " ");
    }
    snprintf(text + at, sizeof(text) - at, "\n");
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, text);
}

static esp_err_t cam_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char query[48], reg[8], val[8], text[32];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "reg", reg, sizeof(reg)) != ESP_OK ||
        httpd_query_key_value(query, "val", val, sizeof(val)) != ESP_OK) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "need reg and val\n");
    }
    const int r = (int)strtoul(reg, NULL, 0), v = (int)strtoul(val, NULL, 0);
    ESP_LOGW("track", "camera: write 0x%02X=0x%02X", r & 0xFF, v & 0xFF);
    const int got = track_cam_reg(r, v);
    snprintf(text, sizeof(text), got < 0 ? "failed\n" : "0x%02X=0x%02X\n", r & 0xFF, got);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, text);
}

void app_main(void)
{
    ESP_ERROR_CHECK(tr_ota_add_status(tr_board_status));
    ESP_ERROR_CHECK(tr_ota_add_status(remote_status));
    ESP_ERROR_CHECK(tr_ota_start());
    ESP_ERROR_CHECK(tr_web_start());
    if (light_start() != ESP_OK) {
        ESP_LOGW("light", "no light sensor: movement counts in any light");
    }
    if (remote_start() != ESP_OK) {
        ESP_LOGW("remote", "no ESP-NOW: the StickS3 remote does not work");
    }
    const httpd_uri_t get = {.uri = "/face", .method = HTTP_GET, .handler = face_get};
    const httpd_uri_t post = {.uri = "/face", .method = HTTP_POST, .handler = face_post};
    const httpd_uri_t talk_g = {.uri = "/talk", .method = HTTP_GET, .handler = talk_get};
    const httpd_uri_t talk_p = {.uri = "/talk", .method = HTTP_POST, .handler = talk_post};
    ESP_ERROR_CHECK(tr_ota_add_uri(&get));
    ESP_ERROR_CHECK(tr_ota_add_uri(&post));
    ESP_ERROR_CHECK(tr_ota_add_uri(&talk_g));
    ESP_ERROR_CHECK(tr_ota_add_uri(&talk_p));
    const httpd_uri_t rec_g = {.uri = "/rec", .method = HTTP_GET, .handler = rec_get};
    const httpd_uri_t rec_p = {.uri = "/rec", .method = HTTP_POST, .handler = rec_post};
    ESP_ERROR_CHECK(tr_ota_add_uri(&rec_g));
    ESP_ERROR_CHECK(tr_ota_add_uri(&rec_p));
    const httpd_uri_t csv = {.uri = "/track.csv", .method = HTTP_GET, .handler = events_csv};
    ESP_ERROR_CHECK(tr_ota_add_uri(&csv));
    const httpd_uri_t cam_g = {.uri = "/cam", .method = HTTP_GET, .handler = cam_get};
    const httpd_uri_t cam_p = {.uri = "/cam", .method = HTTP_POST, .handler = cam_post};
    ESP_ERROR_CHECK(tr_ota_add_uri(&cam_g));
    ESP_ERROR_CHECK(tr_ota_add_uri(&cam_p));
    if (events_start() != ESP_OK) {
        ESP_LOGW("track", "no PSRAM for the record: GET /track.csv stays empty");
    }
    if (track_init() == ESP_OK) {
        talk_set_quiet_hook(track_quiet);
        tr_sleep_add_hook(on_sleep);
    } else {
        ESP_LOGW("track", "no memory for the finder task: the head does not follow");
    }
    if (talk_start() != ESP_OK) {
        ESP_LOGW("talk", "no talk (no audio, as in the emulator)");
    }
    tr_sleep_set_after(SLEEP_AFTER_S);
    tr_sleep_head_only(true);
    // The face task's stack in PSRAM too (see track.c).
    xTaskCreatePinnedToCoreWithCaps(face_task, "face", 6144, NULL, 5, NULL, tskNO_AFFINITY,
                                    MALLOC_CAP_SPIRAM);
}
