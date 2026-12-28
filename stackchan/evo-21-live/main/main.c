// 21-live: the StackChan follows a face, and talks with GPT-Live (gpt-live-1.2) over our own
// WebRTC, with the camera as live video when you ask for it.
//
// Two robots in one, and they take turns. Out of a talk it is 20-sleep: the camera and the face
// model run, the head follows one face (track.c, aim.c) and turns toward movement when there is
// none (watch.c). In a talk it is cores3-lite/evo-06-video: Opus from OpenAI, our echo canceller,
// and H.264 video from the camera.
//
// - A talk stops everything else first (track_quiet): the finder stops, the camera and the face
//   model give their memory back, and the servos lose their power. The head stays where it was:
//   on you. Nothing moves and nothing looks for faces or movement during a talk.
// - In the talk the camera is free. Tap the camera icon under the mouth and the model sees what
//   the robot sees; tap it again and the video stops. It is off at the start of every talk:
//   OpenAI bills video by the minute.
// - When the talk ends, following starts again.
//
// Tap the head twice to start a talk (two short taps, not a stroke). Tap the mouth on the screen
// to end it, or to cancel it while it connects. So does POST /talk?start=1 or stop=1. A talk ends
// by itself after 5 minutes, and after 2 minutes on standby (nobody speaks).
//
// The face's color: white off, yellow while a talk connects, blue while the robot listens, dark
// blue on standby. The 12 side LEDs: yellow, one more LED on each side every 200 ms, while it
// connects; all blue while the robot listens; off with no talk and on standby. An error shows at
// the top of the screen for 8 s.
//
// Any touch on the head also changes the face: happy eyes (^ ^) for 1.5 s.
//
//   GET  /face                  the screen, the talk and the finder, in short. The page at /app
//                               makes its Face buttons from these lines
//   POST /face?blink=1          blink once (token needed)
//   POST /face?follow=0|1       stop or start following faces (token needed)
//   POST /face?tap=600,450      the double tap: its two times in ms (token needed)
//   POST /face?view=face|status|track   change the screen (token needed)
//   POST /face?half=..&fix=..&kick=..&smooth=..&zoom=..&score=..&aim=..&motion=..&watch=..
//                               compare follow settings, as in 20-sleep (token needed)
//   GET  /video, POST /video    the talk and its numbers (live.c); POST /talk is the same, for
//                               the page at /app
//   GET  /track.csv             the record of finds and head moves (events.c)
//   GET  /cam, POST /cam        camera test and registers (see cam_get)
//
// Tap the left eye: the camera on the screen, 320 x 240, with a box on each face the finder sees,
// green for the one the head follows, and the center of the frame. A tap closes it, and so does a
// talk, because the finder's camera stops then.
//
// Hold a hand right in front of the camera (the proximity sensor) for 1 s: the status screen
// (tr_screen). PREV and NEXT change the section. X closes it, and so does the hand again.
//
// Sleep: on battery, after 2 minutes with no face (and no touch or talk) the robot sleeps, as in
// 20-sleep. A touch on the head wakes it, and so does a talk started from the page.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#include "crash.h"
#include "crypto_check.h"
#include "esp_attr.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "events.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "light.h"
#include "live.h"
#include "sdkconfig.h"
#include "tr_board.h"
#include "tr_ota.h"
#include "tr_screen.h"
#include "tr_web.h"
#include "track.h"
#include "video.h"

static const char *TAG = "main";

#define SLEEP_AFTER_S 120 // with no face, on battery

#define FRAME_MS 66 // about 15 frames per second
#define BG       TR_LCD_RGB(0, 0, 0)
#define FG       TR_LCD_RGB(255, 255, 255)
// The face's color says where the talk is: white off, yellow while it connects (3 to 5 s), blue
// once the robot listens, dark blue on standby.
#define CONNECTING   TR_LCD_RGB(255, 200, 0)
#define LISTENING    TR_LCD_RGB(80, 200, 255)
#define STANDBY      TR_LCD_RGB(30, 80, 130)
#define ERROR_FG     TR_LCD_RGB(255, 90, 90)
#define CAM_OFF      TR_LCD_RGB(110, 110, 110) // the camera icon: an outline while the video is off,
#define CAM_ON       TR_LCD_RGB(255, 60, 60)   // filled red while the model sees,
#define CAM_PAUSED   TR_LCD_RGB(120, 50, 50) // dark red while it is asked for but paused (standby)
#define BRIGHTNESS   20                      // screen backlight, in %
#define HAPPY_US     (1500 * 1000)           // happy eyes after a touch on the head
#define NEAR_HOLD_US (1000 * 1000)           // a hand this long in front: the status screen
#define LED_STEP_US  (200 * 1000)            // one more LED each step while a talk connects
#define ERROR_US     (8 * 1000000)           // an error stays on the screen this long
#define HEAD_BOOT_US (20 * 1000000) // the head sensor finds its levels: no touch counts yet
#define CANCEL_US    (1000 * 1000)  // a tap on the mouth this soon: no Cancel
#define EYE_FOLLOW_X 40.0f // pixels the eyes and mouth move with the face at the frame's edge
#define EYE_FOLLOW_Y 25.0f
// The screen in three bands. The face keeps to the middle one, so it is the only one drawn at
// each change. Above it: an error. Below it: the camera icon, in a talk.
#define FACE_Y0 40
#define FACE_Y1 210

// A double tap on the head starts a talk, and ends it. The sensor gives a level (0 to 3) for each
// of its three zones. A tap is a short touch: a zone that was at 0 gets stronger, and soon all the
// zones are back where they were. A double tap is two taps close together, and then nothing. A
// hand that stays, a stroke, three taps, or taps with a hand already on the head are not one.
// Measured on the robot: a quick tap lasts 80 to 250 ms, a slow one 500 ms and more, and the next
// one starts 80 to 350 ms later. So the sensor is read every HEAD_MS in its own small task: the
// face's 15 frames a second miss taps, and in a talk the face task waits for the voice.
// POST /face?tap= changes the two times until a restart.
#define HEAD_MS 20
static volatile int tap_max_ms = 600;   // a touch longer than this is not a tap
static volatile int tap_after_ms = 450; // no new touch for this long ends the gesture
static volatile int double_taps;        // how many were seen, for GET /face
static volatile bool head_rose;         // a touch on the head the face task has not seen yet
static volatile bool head_tapped;       // a double tap the face task has not seen yet

// Some zone of now is stronger than in rest; from_zero: only zones that rest at 0 count.
static bool head_above(int now, int rest, bool from_zero)
{
    for (int z = 0; z < 3; z++) {
        const int n = now >> 2 * z & 3, r = rest >> 2 * z & 3;
        if (n > r && (!from_zero || r == 0)) {
            return true;
        }
    }
    return false;
}

// Every HEAD_MS, with the zones' levels (2 bits each; below 0: not read). True once, when a
// double tap ends.
static bool double_tap(int64_t now, int levels)
{
    static int rest = -1; // the levels with no touch going on
    static int taps;      // touches in this gesture so far
    static bool down, spoiled;
    static int64_t t_down, t_up;
#if CONFIG_EVO06_DEBUG
    // What the zones did in this gesture, to tune the times: each change, as ms:levels.
    static char seen[160];
    static int seen_at, levels_before = -1;
    static int64_t first;
#endif
    if (levels < 0) {
        return false;
    }
    if (rest < 0) {
        rest = levels;
    }
    bool ended = false;
    if (!down) {
        if (head_above(levels, rest, true)) { // a touch begins
            down = true;
            t_down = now;
            if (!taps) {
                // With a hand on the head already (two zones or more at 2 or 3), its small
                // changes look like taps. A zone at 1 is no hand: zones stay there for a while
                // after a touch.
                int on = 0;
                for (int z = 0; z < 3; z++) {
                    on += (rest >> 2 * z & 3) >= 2;
                }
                spoiled = on >= 2;
#if CONFIG_EVO06_DEBUG
                first = now;
                seen_at = snprintf(seen, sizeof(seen), "from %02x", rest);
                levels_before = rest;
#endif
            }
        } else {
            rest = levels; // no zone that rests at 0 is up: the rest follows the levels
            ended = taps && now - t_up >= tap_after_ms * 1000LL;
        }
    } else if (!head_above(levels, rest, false)) { // the touch ends
        down = false;
        t_up = now;
        taps++;
        spoiled |= now - t_down > tap_max_ms * 1000LL;
        rest = levels;
    } else if (now - t_down > 3000000) {
        // Up for 3 s: a hand that stays, or a zone that stays at a level with no hand on it
        // (ours did, for minutes). Either way this is the rest now.
        down = false;
        t_up = now;
        taps++;
        spoiled = true;
        rest = levels;
    }
#if CONFIG_EVO06_DEBUG
    if ((down || taps) && levels != levels_before && seen_at < (int)sizeof(seen) - 12) {
        seen_at += snprintf(seen + seen_at, sizeof(seen) - seen_at, " %d:%02x",
                            (int)((now - first) / 1000), levels);
    }
    levels_before = levels;
#endif
    if (!ended) {
        return false;
    }
    const bool yes = taps == 2 && !spoiled;
#if CONFIG_EVO06_DEBUG
    ESP_LOGI("face", "head: %d touch%s%s (%s)", taps, taps == 1 ? "" : "es",
             yes       ? ": a double tap"
             : spoiled ? ", not taps"
                       : "",
             seen);
#else
    ESP_LOGI("face", "head: %d touch%s%s", taps, taps == 1 ? "" : "es",
             yes       ? ": a double tap"
             : spoiled ? ", not taps"
                       : "");
#endif
    taps = 0;
    spoiled = false;
    double_taps += yes;
    return yes;
}

static void head_task(void *arg)
{
    int64_t ok_at = HEAD_BOOT_US;
    bool slept = false;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(HEAD_MS));
        // Asleep, the sleep task reads the sensor. The touch that wakes the robot does nothing
        // else.
        if (tr_sleep_asleep()) {
            slept = true;
            continue;
        }
        const int64_t now = esp_timer_get_time();
        if (slept) {
            slept = false;
            ok_at = now + 500000;
            wake = xTaskGetTickCount();
        }
        // The rise keeps the robot awake and makes the eyes happy; the levels give the taps.
        if (tr_head_touch() && now >= ok_at) {
            head_rose = true;
        }
        if (double_tap(now, tr_head_levels()) && now >= ok_at) {
            head_tapped = true;
        }
    }
}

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

// The camera icon, under the mouth: 0 nothing (no talk), or one of the CAM_ colors.
typedef struct {
    uint16_t color;
} icon_t;

// The color of one pixel of the band under the face: a camera, 37 x 21, with a lens and a small
// viewfinder on top. An outline while the video is off, filled while it is asked for.
static uint16_t icon_pixel(int x, int y, void *ctx)
{
    const icon_t *c = ctx;
    if (!c->color) {
        return BG;
    }
    const int dx = x - 160, dy = y - 226, d2 = dx * dx + dy * dy;
    const bool body = abs(dx) <= 18 && abs(dy) <= 10;
    const bool lens = d2 <= 6 * 6 && d2 >= 4 * 4;
    if (dx >= -13 && dx <= -5 && y >= 212 && y < 216) {
        return c->color; // the viewfinder
    }
    if (c->color == CAM_OFF) {
        return lens || (body && (abs(dx) >= 17 || abs(dy) >= 9)) ? c->color : BG;
    }
    return body && !lens ? c->color : BG;
}

// The left eye, with room for a finger.
static bool on_left_eye(int x, int y)
{
    return x >= 40 && x < 160 && y >= 45 && y < 135;
}

// The mouth, with some room around it for a finger.
static bool on_mouth(int x, int y)
{
    return x >= 90 && x < 230 && y >= 135 && y < 204;
}

// The camera icon, with room for a finger: the bottom of the screen, under the mouth.
static bool on_icon(int x, int y)
{
    return x >= 100 && x < 220 && y >= 204;
}

// The side LEDs say where the talk is: off, connecting (yellow, filling up from one LED to six on
// each side, again and again) or listening (blue). Only a change goes over I2C. With a battery
// under 3.6 V tr_led_show() refuses, and the LEDs stay off.
static void leds_step(int64_t now, bool off)
{
    static int shown = -1; // 0 off, 1 to 6 yellow LEDs on each side, 7 all blue
    static int64_t next_step;
    const live_state_t st = live_state();
    int want = 0;
    if (off || live_standby()) {
        want = 0;
    } else if (st == LIVE_TALKING) {
        want = 7;
    } else if (st == LIVE_CONNECTING) {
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
    face_t drawn = {.mouth = -1}; // -1: the whole screen must be drawn again
    icon_t icon_drawn = {0};
    view_t open = VIEW_FACE;
    bool was_down = false, was_quiet = false;
    int tap_x = 0, tap_y = 0;
    float mouth = 0, eye_x = 0, eye_y = 0;
    // After a start the head sensor sees rises with no hand on it for some seconds: they
    // started talks by themselves.
    int64_t happy_end = 0, near_since = 0, talk_tap = 0, error_end = 0;
    uint32_t error_seen = live_error_seq();
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        shown = open;
        // Asleep: nothing to draw and nobody to follow. Wait, then draw the face again. The touch
        // that wakes the robot does nothing else.
        if (tr_sleep_asleep()) {
            track_show(false); // the camera view closes too
            leds_step(0, true);
            tr_sleep_wait_awake();
            open = VIEW_FACE;
            was_down = false;
            drawn.mouth = -1;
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
            // The hand goes away: the frames with it and without it differ, but that is not
            // movement in the room.
            track_settle(now);
        }
        near_was = near;
        // A hand held in front for NEAR_HOLD_US opens or closes the status screen, once: it must
        // go away before it counts again.
        const bool hand = near && near_since && now - near_since >= NEAR_HOLD_US;
        if (hand) {
            near_since = 0;
        }

        // A touch on the head changes the face: happy eyes. One stroke gives many touches; each
        // one makes them last. Two short taps start a talk, or end the one going on.
        if (__atomic_exchange_n(&head_rose, false, __ATOMIC_RELAXED)) {
            happy_end = now + HAPPY_US;
        }
        if (__atomic_exchange_n(&head_tapped, false, __ATOMIC_RELAXED)) {
            const live_state_t st = live_state();
            if (st == LIVE_OFF) {
                ESP_LOGI("face", "head: start a talk");
                talk_tap = now;
                live_start();
            } else if (st == LIVE_TALKING ||
                       (st == LIVE_CONNECTING && now - talk_tap > CANCEL_US)) {
                ESP_LOGI("face", "head: end the talk");
                live_stop();
            }
        }
        leds_step(now, false);

        // A talk, from the tap until all of it has closed: no finder, no camera of the finder's
        // and no head moves. The talk task has stopped them itself (track_quiet) before it
        // connects; here they only stay stopped.
        const live_state_t talk = live_state();
        const bool quiet = talk != LIVE_OFF;
        if (was_quiet && !quiet) {
            live_camera(false); // the next talk starts with no video
            track_settle(now);  // the first frames after a talk do not count as movement
        }
        if (was_quiet != quiet) {
            // In a talk the screen waits for the voice: under the talk's network task (4), so
            // drawing the mouth never delays a packet. Out of a talk, above the finder (4).
            vTaskPrioritySet(NULL, quiet ? 3 : 5);
        }
        was_quiet = quiet;
        // Out of a talk the camera runs while the head follows, or the camera view is open. When
        // neither wants it any more, it stops and gives its memory back.
        const bool camera = follow || open == VIEW_TRACK;
        static bool camera_was;
        if (camera_was && !camera && !quiet) {
            track_quiet();
        }
        camera_was = camera;
        track_step(now, quiet || !camera, follow);

        // A tap is a touch that ends: act on where the finger was last.
        int x, y;
        const bool down = screen && tr_touch_read(&x, &y);
        if (down) {
            tap_x = x;
            tap_y = y;
        }
        const bool tap = was_down && !down;
        was_down = down;
        // The camera view: every frame the finder took, with a box on each face. A tap closes it.
        // So does a talk, because the finder's camera stops then.
        if (open == VIEW_TRACK && !view_request) {
            if (tap || quiet) {
                ESP_LOGI("face", "camera view closed");
                track_show(false);
                open = VIEW_FACE;
                drawn.mouth = -1; // draw the face again
            } else {
                track_frame();
                vTaskDelay(pdMS_TO_TICKS(10)); // for the tasks below ours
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
                open = VIEW_FACE; // no camera for the finder now
            } else {
                ESP_LOGI("face", "camera view open");
                track_show(true);
            }
            continue;
        }
        if (tap && open == VIEW_FACE && on_mouth(tap_x, tap_y)) {
            if (talk == LIVE_TALKING) {
                ESP_LOGI("face", "mouth: end the talk");
                live_stop();
            } else if (talk == LIVE_CONNECTING && now - talk_tap > CANCEL_US) {
                ESP_LOGI("face", "mouth: cancel the talk");
                live_stop();
            }
        } else if (tap && open == VIEW_FACE && on_icon(tap_x, tap_y) && talk == LIVE_TALKING) {
            ESP_LOGI("face", "camera icon: video %s", live_camera_on() ? "off" : "on");
            live_camera(!live_camera_on());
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
        // The mouth opens with the robot's voice (what the speaker plays now).
        mouth += (audio_speaker_level() * 30.0f - mouth) * 0.5f;
        // The eyes and mouth look at the face, and come back to the center as the head catches
        // up. Halfway each frame: smooth, but quick. In a talk there is no finder: they stay in
        // the center.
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
            .color = live_standby()            ? STANDBY
                     : talk == LIVE_TALKING    ? LISTENING
                     : talk == LIVE_CONNECTING ? CONNECTING
                                               : FG,
            .mouth = (int)lroundf(mouth) & ~1,
        };
        const icon_t icon = {.color = talk != LIVE_TALKING ? 0
                                      : !live_camera_on()  ? CAM_OFF
                                      : live_standby()     ? CAM_PAUSED
                                                           : CAM_ON};
        if (screen) {
            const bool all = drawn.mouth < 0; // back from another view, or from sleep
            if (all) {
                tr_lcd_fill(BG);
            }
            // An error of the talk, at the top, for a while.
            const uint32_t seq = live_error_seq();
            if (seq != error_seen && live_error()[0]) {
                error_seen = seq;
                error_end = now + ERROR_US;
                char line[54]; // what fits in one line of the small font
                snprintf(line, sizeof(line), "%s", live_error());
                tr_lcd_fill_rect(0, 0, 320, FACE_Y0, BG);
                tr_lcd_text(2, 14, 1, ERROR_FG, BG, line);
            } else if (error_end && (now >= error_end || all)) {
                error_end = 0;
                tr_lcd_fill_rect(0, 0, 320, FACE_Y0, BG);
            }
            const bool moved =
                all || f.dx != drawn.dx || f.dy != drawn.dy || f.color != drawn.color;
            const bool eyes = f.closed != drawn.closed || f.happy != drawn.happy;
            const bool lips = f.mouth != drawn.mouth;
            if (moved || eyes || lips) {
                // Only the rows that change: the mouth alone (while the robot speaks) is 37
                // rows of the 170, the eyes alone (a blink) 40.
                int y0 = FACE_Y0, y1 = FACE_Y1;
                if (!moved && !eyes) {
                    y0 = 160 + f.dy - 16;
                    y1 = 165 + f.dy + 16;
                } else if (!moved && !lips) {
                    y0 = 95 + f.dy - 20;
                    y1 = 95 + f.dy + 20;
                }
                tr_lcd_render_rows(y0 < FACE_Y0 ? FACE_Y0 : y0, y1 > FACE_Y1 ? FACE_Y1 : y1,
                                   face_pixel, (void *)&f);
                drawn = f;
            }
            if (all || icon.color != icon_drawn.color) {
                tr_lcd_render_rows(FACE_Y1, 240, icon_pixel, (void *)&icon);
                icon_drawn = icon;
            }
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(FRAME_MS));
    }
}

// Before sleep, in the sleep task: the finder stops the camera, so the sleep step can cut its
// power, and the servos stay off. track_step() starts it all again after the robot wakes.
static void on_sleep(bool going_to_sleep)
{
    if (going_to_sleep) {
        track_quiet();
    }
}

static esp_err_t face_get(httpd_req_t *req)
{
    // The page (tr_web) shows a pair of buttons for each of the lines "talk:" and "following:",
    // and fills the button of the mode the robot is in. "view:" is the screen now, also after a
    // tap.
    static EXT_RAM_BSS_ATTR char text[1024];
    const live_state_t talk = live_state();
    const int n = snprintf(text, sizeof(text),
                           "views: face status track\nview: %s\ntalk: %s\nvideo: %s\n"
                           "following: %s\nhead double taps: %d (%d, %d ms)\n",
                           view_names[shown],
                           live_standby()            ? "on, standby"
                           : talk == LIVE_TALKING    ? "on, the robot listens"
                           : talk == LIVE_CONNECTING ? "connecting"
                           : talk == LIVE_CLOSING    ? "closing"
                                                     : "off",
                           live_camera_on() ? "on" : "off", follow ? "on" : "off", double_taps,
                           tap_max_ms, tap_after_ms);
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
        // tap=600,450: the double tap on the head. A touch longer than the first is not a tap,
        // and no new touch for the second ends the gesture (ms).
        if (httpd_query_key_value(query, "tap", tune, sizeof(tune)) == ESP_OK) {
            int max = 0, after = 0;
            if (sscanf(tune, "%d,%d", &max, &after) == 2 && max >= 60 && max <= 2000 &&
                after >= 100 && after <= 2000) {
                tap_max_ms = max;
                tap_after_ms = after;
            }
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
    static EXT_RAM_BSS_ATTR char text[512];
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
    live_mark("start");
    {
        char why[256]; // a panic or a restart we asked for, read once here: a later update restart
                       // clears it
        crash_text(why, sizeof(why));
        if (why[0]) {
            ESP_LOGW(TAG, "%s", why);
        }
    }
    // The crypto units' DMA channel before the camera's and the I2S port's: see crypto_check.h.
    if (!crypto_claim_dma()) {
        ESP_LOGE(TAG, "SHA by DMA is wrong at boot");
    }
    // Before Wi-Fi: the encoder takes its two big blocks of internal RAM (video.c).
    esp_err_t err = video_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no video: %s (%s)", esp_err_to_name(err), video_error());
    }
    live_mark("video");
    ESP_ERROR_CHECK(tr_ota_start()); // home Wi-Fi, POST /update, rollback
    live_mark("ota");
    ESP_ERROR_CHECK(tr_web_start()); // the sensors and the power chip, the servos, sleep, /app
    if (light_start() != ESP_OK) {
        ESP_LOGW("light", "no light sensor: movement counts in any light");
    }
    live_mark("web");
    // The talk's audio and our WebRTC. They take the I2S port and their memory only in a talk.
    err = audio_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no audio: %s", esp_err_to_name(err));
    }
    ESP_ERROR_CHECK(live_init());
    live_mark("live");
    static const httpd_uri_t uris[] = {
        {.uri = "/face", .method = HTTP_GET, .handler = face_get},
        {.uri = "/face", .method = HTTP_POST, .handler = face_post},
        {.uri = "/video", .method = HTTP_GET, .handler = live_get},
        {.uri = "/video", .method = HTTP_POST, .handler = live_post},
        {.uri = "/talk", .method = HTTP_POST, .handler = live_post}, // the page's Talk buttons
        {.uri = "/track.csv", .method = HTTP_GET, .handler = events_csv},
        {.uri = "/cam", .method = HTTP_GET, .handler = cam_get},
        {.uri = "/cam", .method = HTTP_POST, .handler = cam_post},
#if CONFIG_EVO06_DEBUG
        {.uri = "/video/frame", .method = HTTP_GET, .handler = video_frame_get},
#endif
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        ESP_ERROR_CHECK(tr_ota_add_uri(&uris[i]));
    }
    if (events_start() != ESP_OK) {
        ESP_LOGW("track", "no PSRAM for the record: GET /track.csv stays empty");
    }
    if (track_init() == ESP_OK) {
        // Before each talk: the finder off, its camera and model freed, the servos without power.
        live_set_quiet_hook(track_quiet);
        tr_sleep_add_hook(on_sleep);
    } else {
        ESP_LOGW("track", "no memory for the finder task: the head does not follow");
    }
    live_mark("track");
    tr_sleep_set_after(SLEEP_AFTER_S);
    tr_sleep_head_only(true);
    // The face task's stack in PSRAM too (see track.c).
    xTaskCreatePinnedToCoreWithCaps(face_task, "face", 6144, NULL, 5, NULL, tskNO_AFFINITY,
                                    MALLOC_CAP_SPIRAM);
    // Above the talk's audio tasks (6), so a tap is seen while the robot speaks, and on core 1,
    // away from them: each read of the sensor takes half a millisecond.
    xTaskCreatePinnedToCoreWithCaps(head_task, "head", 3072, NULL, 8, NULL, 1, MALLOC_CAP_SPIRAM);
}
