// track: see track.h.
//
// bench-01: this is 20-sleep's track.c with two switches (track_bench), to
// compare our way with M5Stack's on the same robot. The follow rule: ours
// (aim.h, follow.h) or the one of M5Stack's UiFlow2 example (official.h).
// With no face: ours (turn toward movement, watch.h), the example's (back to
// the middle), or the factory firmware's (a random look every 4 to 8 s).
// The lines that changed say "bench-01".
//
// One task, the finder, on core 1. It owns the camera and the face model:
// it starts them when the face task wants to follow, and stops and frees
// them for a talk or a recording. The echo canceller needs the same core,
// and a talk needs the internal RAM, so only one of the two runs at a time.
//
// The face task calls track_step() every frame. It reads what the finder
// found and moves the head: toward the face, or, with no face, toward what
// moved in the frame. The finder looks for movement in every frame it
// takes, about 10 per second (watch.h, see watch_frame). Which face, and
// where it is now, comes from aim (aim.h); the rest of the follow rules and
// numbers are 17-motion's. With
// the camera view open (track_show), it also shows each frame with a box on
// each face (track_frame).
#include "track.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "aim.h"
#include "watch.h"
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "events.h"
#include "face.h"
#include "follow.h"
#include "light.h"
#include "official.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "tr_board.h"
#include "tr_screen.h"
#include "tr_web.h"

static const char *TAG = "track";

#define IDLE_PAUSE_US (20 * 1000 * 1000) // after a move from the page
// FOLLOW_DEAD, FOLLOW_DEAD_OUT, FOLLOW_GAIN, FOLLOW_MIN_MS, MS_PER_DEG and
// MOVE_MAX_MS are in follow.h now (bench-01).
// Degrees from the center to the edge of the frame. The camera sees about 47
// degrees across and 37 up and down (11-track, from the GC0308's data), so
// half is 23.5 and 18.5. We use 90 % of that, as that view is a guess too.
#define FOLLOW_YAW   21.0f
#define FOLLOW_PITCH 16.5f
// Smoother following (2026-12-02). The servos (SCS0009) move at one speed
// and stop hard, and before this each follow move took 150 ms while the next
// goal came about 180 ms later: the head stopped and started 5 times a
// second, and 19 % of the moves turned back. Now:
// - a follow move takes at least FOLLOW_MIN_MS, longer than the time to the
//   next goal, so the head is still moving when the next goal comes;
// - each move goes FOLLOW_GAIN of the way to the face, not all of it, so the
//   box's noise (about 2 degrees) moves the head less;
// - the dead zone has two sizes: the head starts to follow when the face is
//   FOLLOW_DEAD from the center, and stops when it is FOLLOW_DEAD_OUT.
// A turn toward movement: slower (about 20 degrees per second, as 15's
// search looks), and the torque stays on for ALERT_US after it. Before, it
// went off 0.3 s after each turn, and the head sank about 1 degree.
#define SEARCH_MS_PER_DEG 50
#define SEARCH_MIN_MS     400
#define ALERT_US          (10 * 1000 * 1000)
#define YAW_SIGN          1.0f          // flip if the head turns away from the face
#define PITCH_SIGN        (-1.0f)       // flip if the head looks away up or down
#define LOST_US           (1000 * 1000) // no face for this long: the face is lost
#define RELEASE_US        (2000 * 1000) // torque off after this long with no move
// Servo power off only after this long with no face and no movement. Power
// on takes 0.86 s, and the face task waits for it: the eyes stop and the
// first turn comes late.
#define POWER_OFF_US (60 * 1000 * 1000)
#define SLOW_FIND_MS 400  // with no face: about 2 finds per second
#define WATCH_MS     100  // and a look for movement this often (watch.h)
#define WATCH_REF_MS 400  // each frame against the one from this long before
#define MOVE_MIN_MV  3600 // no head moves on a nearly empty battery
// Movement (watch.h). The frame is cut into 40 x 30 cells of 8 x 8 pixels,
// and each cell gets its brightness. A cell changed if its brightness changed
// by more than MOTION_DIFF, once the change of the whole frame is taken away
// (the camera's own exposure moves it all together).
#define MOTION_CELL 8
#define MOTION_W    (WATCH_COLS * MOTION_CELL)
#define MOTION_H    (WATCH_ROWS * MOTION_CELL)
#define MOTION_DIFF 10 // 0 to 155: the brightness below is 2 r + g + b of RGB565
// Fewer cells than this: noise. More than MOTION_MAX: the whole picture
// changed (the head moved, or the light), not something in it.
#define MOTION_MIN 6
#define MOTION_MAX (WATCH_CELLS * 2 / 5)
// A turn toward movement only if the finder saw it this short a time ago.
#define MOTION_FRESH_US (500 * 1000)
// After a head move ends, or the torque goes off, or the light changes,
// frames count for movement only after this long: the head shakes a little
// as it stops, and the camera's exposure takes a moment.
#define SETTLE_US (400 * 1000)
// When the torque goes off, the head sinks about 1 degree, slowly. With only
// SETTLE_US after it, that shift looked like movement: a kick of the head
// with nobody in front gave 7 turns in a row, one every 2 s (2026-12-02).
#define TORQUE_SETTLE_MS 2500
// It keeps sinking for seconds after that. So the servos are read every
// POSE_US, and when the finder saw movement. If the head moved more than
// this since the last read, the movement is the head's own.
#define SLIP_DEG 0.3f
#define POSE_US  (400 * 1000)
// The zoom: the face model's first stage (MSR) works at 160 x 120, so a
// 320 x 240 frame is shrunk to half before it looks, and a face far away
// gets too few pixels. A 160 x 120 crop of the frame goes in as it is: twice
// the pixels on each face. With no face, finds take turns: the whole frame,
// then the middle of it (where the head turned the movement to). A face
// found in the crop keeps the zoom on it, until it is lost or grows bigger
// than ZOOM_MAX_W.
#define ZOOM_W     160
#define ZOOM_H     120
#define ZOOM_MAX_W 64 // pixels of the frame
#define ZOOM_FG    TR_LCD_RGB(150, 150, 150)
#define HOME_YAW   0.0f
#define HOME_PITCH 5.0f
#define HOME_MS    1000
#define CENTER_FG  TR_LCD_RGB(90, 160, 255) // the center and dead zone in the camera view
// After track_quiet(), track_step() waits this long before it may start
// again: by then the face task has seen that a talk or a recording is on.
#define HOLD_US (500 * 1000)

// What the finder found last, for the face task.
typedef struct {
    uint32_t seq;               // one more for each find
    int n, w, h;                // faces, and the frame size
    face_box_t boxes[FACE_MAX]; // the faces, biggest first
    int first;                  // bench-01: the one the model gave first (face_first)
    int64_t taken;              // when the camera started the frame (esp_timer_get_time)
    // Movement the finder is sure of (watch.h): one more in mseq for each,
    // the cells that changed, their center in frame pixels, and when the
    // camera started that frame.
    uint32_t mseq;
    int cells, mx, my;
    int64_t moved;
} target_t;
static portMUX_TYPE target_lock = portMUX_INITIALIZER_UNLOCKED;
static target_t target;

// The camera view: with it open, the finder hands each frame and its boxes
// to the face task, which shows them and gives the frame back to the
// camera. When the face task is busy, the finder gives the frame back
// itself, so the screen never slows the finder.
typedef struct {
    camera_fb_t *fb;
    int n;
    face_box_t boxes[FACE_MAX];
    int zx, zy; // the crop's top left corner if the find used the zoom; -1 if not
} found_frame_t;
static QueueHandle_t to_show; // one frame for the screen
static volatile bool show;    // the camera view is open
// showing: the face task has a frame. stopping: the finder is about to stop
// the camera, so the face task takes no new frame.
static portMUX_TYPE show_lock = portMUX_INITIALIZER_UNLOCKED;
static bool showing, stopping;
static volatile int show_fps10; // frames drawn on the screen per second, x 10

static TaskHandle_t finder;
static SemaphoreHandle_t head_lock; // the servos: track_step() or track_quiet()
static volatile bool want;          // the finder should run
static volatile bool loaded;        // the camera and the model are up
static volatile bool failed;        // no camera or no memory: don't try again
static volatile bool idle;          // the finder waits, with the camera and the model off
static bool ever_loaded;            // only the finder uses it
static volatile int64_t hold_until;
static volatile int faces, find_ms, fps10;
// Frame timing, over the same 10 s as find_ms: the average age of a frame
// when its find ends, and the average wait for a frame in esp_camera_fb_get().
static volatile int age_ms, wait_ms;
// To compare settings on the robot (track_tune, track_kick): the gains in use,
// the delay fix on or off, and a kick of the head waiting for the face task.
static volatile float half_yaw = FOLLOW_YAW, half_pitch = FOLLOW_PITCH;
static volatile bool compensate = true;
// Frames taken before this don't count for movement (SETTLE_US). The face
// task sets it (track_settle), the finder reads it.
static portMUX_TYPE still_lock = portMUX_INITIALIZER_UNLOCKED;
static int64_t still_at;

static volatile char kick_axis; // 'y' or 'p', 0: none
static volatile float kick_deg;
// The camera test (track_cam_test): the finder takes frames one after the
// other, with no find, and measures the time between them.
static volatile bool test_ask, test_done;
static volatile int test_fps10, test_luma, test_contrast;
static volatile float err_x, err_y;
// Movement: the cells of the last frames (in PSRAM; only the finder uses
// them), and the settings in use (track_motion_tune, track_watch).
static watch_t watch;
static volatile int motion_diff = MOTION_DIFF, motion_min = MOTION_MIN;
static volatile int watch_ms = WATCH_MS, watch_ref_ms = WATCH_REF_MS, watch_need = 2;
// Frames with movement, movements the finder was sure of, and what a look
// for movement costs (the finder writes them).
static volatile int motion_frames, motion_sure, watch_us, watch_fps10;
static volatile int torque_settle_ms = TORQUE_SETTLE_MS;
// Follow settings in use (track_smooth).
static volatile int follow_min_ms = FOLLOW_MIN_MS;
static volatile float follow_gain = FOLLOW_GAIN, dead_out = FOLLOW_DEAD_OUT;
static bool axis_active[2]; // the axis follows now (between the two dead zones); face task only
static volatile int motion_turns, motion_skipped, motion_last;
// The camera's noise: the average change of a cell between two frames with
// nothing moving and the head still, x 100, smoothed. -1: not known yet.
static volatile int noise100 = -1;
// The zoom (only the finder uses the buffer and the state).
static uint8_t *zoom_buf; // ZOOM_W x ZOOM_H, RGB565, in PSRAM
static volatile bool zoom_on = true;
static volatile int zoom_faces, full_faces; // finds with a face, in the crop and in the whole frame
// Face scores asked for from the page (track_zoom), for the finder to set
// between finds. 0: no change.
static volatile float ask_msr, ask_mnp;

// The last head moves sent on each axis, so the face task knows where the
// head was when the camera took a frame. A frame is about 0.3 s old when its
// find ends (2026-11-30), and moves come about every 0.1 s, so 8 are enough.
#define HISTORY 8
typedef struct {
    int64_t at;     // when the move was sent
    int ms;         // how long it takes
    float from, to; // degrees
} sent_move_t;
static sent_move_t sent[2][HISTORY]; // [0] yaw, [1] pitch; only the face task uses it
static int sent_count[2];

// Only the face task uses these (in track_step).
static bool homed, following;
static uint32_t seen_seq;
static int64_t last_seen, since, release_at;
static uint32_t motion_seq;
static int64_t moved_at; // the last turn toward movement
static int64_t pose_at;  // the last read of the servos for a slip
static bool pose_known;  // slip_yaw and slip_pitch hold the last read's pose
static float slip_yaw, slip_pitch;
static volatile int motion_slips; // frames skipped because the head itself moved
static float follow_yaw, follow_pitch;
// Which face the head follows and where it is (aim.h). Only the face task
// uses aim; the settings come from the page (track_aim).
static aim_t aim;
static aim_cfg_t aim_cfg;
static volatile bool aim_on = true;
// The aim looks ahead by the frame's age, but no more than this: a wrong
// speed must not send the head far.
static volatile float aim_lead_s = 0.3f;

// bench-01: which follow rule and which search run now (track_bench). The
// page asks through bench_ask; the face task changes them in track_step().
enum { FOLLOW_OURS, FOLLOW_OFFICIAL };
enum { SEARCH_WATCH, SEARCH_HOME, SEARCH_IDLE };
static const char *const follow_names[] = {"ours", "official"};
static const char *const search_names[] = {"watch", "home", "idle"};
static volatile int bench_follow = FOLLOW_OURS, bench_search = SEARCH_WATCH;
static volatile int bench_ask; // 0: nothing asked; if not, 1 + follow * 4 + search
// The finder never slows down, as M5Stack's loop: a find on every frame it
// can take, also with no face.
static volatile bool fast_finds;
static volatile int idle_looks, home_moves;
// Only the face task uses these.
static official_t official;
static official_idle_t idle_look;
static bool idle_paused;   // a face is followed: no idle looks
static int64_t look_until; // an idle look is still moving
// The same looks in every run, so two runs can be compared.
#define IDLE_SEED 20261214u

static void log_memory(const char *what, int64_t t0)
{
    ESP_LOGI(TAG, "%s in %lld ms; free: internal %u KB (biggest block %u KB), PSRAM %u KB", what,
             (esp_timer_get_time() - t0) / 1000,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024,
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
}

// The camera test: 21 frames one after the other, no find. With
// CAMERA_GRAB_LATEST each one waits for the next new frame, so the time
// between them is the camera's own frame time. Also the brightness of the
// last frame, 0 to 255, from every 16th pixel, and its contrast (the standard
// deviation of the same pixels): a flat grey frame has the same brightness
// as a real one, but almost no contrast (2026-11-30: a cache setting broke
// the frames, and the brightness alone did not show it).
static void cam_test(void)
{
    int64_t last = 0;
    int deltas[20], n = 0, luma = -1, contrast = -1;
    for (int i = 0; i < 21; i++) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) {
            break; // no frames (a timeout takes 4 s): don't wait 20 of them
        }
        const int64_t taken = fb->timestamp.tv_sec * 1000000LL + fb->timestamp.tv_usec;
        if (last && n < 20) {
            deltas[n++] = (int)(taken - last);
        }
        last = taken;
        if (i == 20) {
            long sum = 0, sum2 = 0, count = 0;
            for (size_t k = 0; k + 1 < fb->len; k += 32) { // RGB565, high byte first
                const int px = fb->buf[k] << 8 | fb->buf[k + 1];
                const int r = (px >> 11) << 3, g = ((px >> 5) & 0x3F) << 2, b = (px & 0x1F) << 3;
                const int y = (77 * r + 150 * g + 29 * b) >> 8;
                sum += y;
                sum2 += y * y;
                count++;
            }
            if (count) {
                luma = (int)(sum / count);
                contrast = (int)sqrtf((float)(sum2 / count - (long)luma * luma));
            }
        }
        esp_camera_fb_return(fb);
    }
    // The median, so one late frame does not count.
    for (int i = 1; i < n; i++) {
        for (int k = i; k > 0 && deltas[k - 1] > deltas[k]; k--) {
            const int tmp = deltas[k];
            deltas[k] = deltas[k - 1];
            deltas[k - 1] = tmp;
        }
    }
    test_fps10 = n ? (int)(10000000LL / deltas[n / 2]) : 0;
    test_luma = luma;
    test_contrast = contrast;
    ESP_LOGI(TAG, "camera test: %d.%d frames/s (median of %d), brightness %d, contrast %d",
             test_fps10 / 10, test_fps10 % 10, n, luma, contrast);
}

// Look for movement in this frame (watch.h): give watch each cell's
// brightness. Cells are 8 x 8 pixels, from 16 of their pixels. True if the
// finder is sure something moved.
static bool watch_frame(const camera_fb_t *fb, int64_t taken, watch_out_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!watch.mem || fb->width != MOTION_W || fb->height != MOTION_H) {
        return false;
    }
    uint8_t *cells = watch_slot(&watch);
    for (int r = 0; r < WATCH_ROWS; r++) {
        for (int c = 0; c < WATCH_COLS; c++) {
            int sum = 0;
            for (int y = 1; y < MOTION_CELL; y += 2) {
                const uint8_t *p =
                    fb->buf + ((size_t)(r * MOTION_CELL + y) * fb->width + c * MOTION_CELL + 1) * 2;
                for (int x = 0; x < MOTION_CELL / 2; x++, p += 4) {
                    const int px = p[0] << 8 | p[1]; // RGB565, high byte first
                    sum += ((px >> 11) << 1) + ((px >> 5) & 0x3F) + (px & 0x1F);
                }
            }
            cells[r * WATCH_COLS + c] = (uint8_t)(sum / 16);
        }
    }
    watch_cfg_t cfg = watch_default;
    cfg.ref_us = watch_ref_ms * 1000LL;
    // If no frame is that old yet, one two looks old will do.
    cfg.gap_us = cfg.ref_us < 150000 ? cfg.ref_us : 150000;
    // The last frame must always be young enough, however far apart the
    // looks are (a look with a find takes longer than watch_ms).
    const int64_t apart = cfg.ref_us + 2 * (watch_ms + SLOW_FIND_MS) * 1000LL;
    cfg.old_us = apart > 2 * cfg.ref_us ? apart : 2 * cfg.ref_us;
    cfg.diff = motion_diff;
    cfg.min_cells = motion_min;
    cfg.max_cells = MOTION_MAX;
    cfg.need = watch_need;
    taskENTER_CRITICAL(&still_lock);
    const int64_t not_before = still_at;
    taskEXIT_CRITICAL(&still_lock);
    return watch_add(&watch, &cfg, taken, not_before, out);
}

// Find faces in a ZOOM_W x ZOOM_H crop with its center at (cx, cy), moved
// inside the frame. The boxes come back in frame pixels. *zx, *zy: the
// crop's top left corner.
static int zoom_find(const camera_fb_t *fb, int cx, int cy, face_box_t *boxes, int *zx, int *zy)
{
    const int w = fb->width, h = fb->height;
    int x0 = cx - ZOOM_W / 2, y0 = cy - ZOOM_H / 2;
    x0 = x0 < 0 ? 0 : x0 > w - ZOOM_W ? w - ZOOM_W : x0;
    y0 = y0 < 0 ? 0 : y0 > h - ZOOM_H ? h - ZOOM_H : y0;
    for (int y = 0; y < ZOOM_H; y++) {
        memcpy(zoom_buf + (size_t)y * ZOOM_W * 2, fb->buf + ((size_t)(y0 + y) * w + x0) * 2,
               ZOOM_W * 2);
    }
    const int n = face_find(zoom_buf, ZOOM_W, ZOOM_H, boxes, FACE_MAX);
    for (int i = 0; i < n; i++) {
        boxes[i].x0 += x0;
        boxes[i].x1 += x0;
        boxes[i].y0 += y0;
        boxes[i].y1 += y0;
    }
    *zx = x0;
    *zy = y0;
    return n;
}

static void finder_task(void *arg)
{
    int finds = 0, ms_sum = 0, age_sum = 0, wait_sum = 0, looks = 0;
    int64_t window = 0, face_at = -1, found_at = 0, look_sum = 0;
    bool find_now = true; // a notify came: find at once
    // The zoom: on a face found in the crop (and where), and whose turn it
    // is with no face.
    bool zoom_face = false, zoom_turn = false;
    int zoom_cx = 0, zoom_cy = 0, last_n = 0;
    for (;;) {
        if (!want) {
            if (loaded) {
                const int64_t t0 = esp_timer_get_time();
                // No frame may be out when the camera stops: wait for the
                // one on the screen, and take back the one in the queue.
                taskENTER_CRITICAL(&show_lock);
                stopping = true;
                taskEXIT_CRITICAL(&show_lock);
                for (;;) {
                    taskENTER_CRITICAL(&show_lock);
                    const bool out = showing;
                    taskEXIT_CRITICAL(&show_lock);
                    if (!out) {
                        break;
                    }
                    vTaskDelay(1);
                }
                found_frame_t f;
                if (xQueueReceive(to_show, &f, 0) == pdTRUE) {
                    esp_camera_fb_return(f.fb);
                }
                face_stop();
                tr_cam_stop();
                taskENTER_CRITICAL(&show_lock);
                stopping = false;
                taskEXIT_CRITICAL(&show_lock);
                faces = 0;
                loaded = false;
                log_memory("camera and model off", t0);
            }
            idle = true;
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            idle = false;
            continue;
        }
        if (!loaded) {
            const int64_t t0 = esp_timer_get_time();
            // A camera that never started (as in the emulator) is not tried
            // again. One that worked before gets another try in 10 s.
            const bool cam = tr_cam_start() == ESP_OK;
            if (!cam || face_start() != ESP_OK) {
                ESP_LOGW(TAG, "%s: the head does not follow%s",
                         cam ? "no memory for the face model" : "no camera",
                         ever_loaded ? " for 10 s" : "");
                if (cam) {
                    tr_cam_stop();
                }
                failed = !ever_loaded;
                hold_until = esp_timer_get_time() + 10 * 1000 * 1000;
                want = false;
                continue;
            }
            loaded = ever_loaded = true;
            watch_reset(&watch); // a new start: no frame to compare with
            finds = ms_sum = age_sum = wait_sum = looks = 0;
            look_sum = 0;
            window = esp_timer_get_time();
            face_at = -1;
            find_now = true;
            log_memory("camera and model on", t0);
        }
        if (ask_msr > 0 || ask_mnp > 0) {
            face_set_scores(ask_msr, ask_mnp);
            ask_msr = ask_mnp = 0;
        }
        if (test_ask) {
            cam_test();
            test_ask = false;
            test_done = true;
        }
        const int64_t asked = esp_timer_get_time();
        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) {
            continue; // the camera timed out; try again
        }
        // With 3 frames and CAMERA_GRAB_LATEST the driver keeps up to 2 ready
        // ones, and gives the older first: one frame (50 ms) late. Take the
        // newest (2026-11-30: 130 ms from the frame's start to the find, now
        // about 80).
        while (esp_camera_available_frames()) {
            camera_fb_t *newer = esp_camera_fb_get();
            if (!newer) {
                break;
            }
            esp_camera_fb_return(fb);
            fb = newer;
        }
        // Movement, in every frame the finder takes.
        const int64_t taken = fb->timestamp.tv_sec * 1000000LL + fb->timestamp.tv_usec;
        const int64_t look0 = esp_timer_get_time();
        watch_out_t seen;
        const bool moved = watch_frame(fb, taken, &seen);
        look_sum += esp_timer_get_time() - look0;
        looks++;
        if (seen.ref_t) {
            if (seen.cells < motion_min) {
                // The noise: two frames with the head still and nothing that
                // counts as movement.
                noise100 = noise100 < 0 ? seen.noise100 : (noise100 * 7 + seen.noise100) / 8;
            } else if (seen.cells <= MOTION_MAX) {
                motion_frames++;
                motion_last = seen.cells;
            }
        }
        if (moved) {
            motion_sure++;
            taskENTER_CRITICAL(&target_lock);
            target.mseq++;
            target.cells = seen.cells;
            target.mx = (int)(seen.x * MOTION_CELL) + MOTION_CELL / 2;
            target.my = (int)(seen.y * MOTION_CELL) + MOTION_CELL / 2;
            target.moved = taken;
            taskEXIT_CRITICAL(&target_lock);
        }
        // With no face for a while and the camera view closed, the face
        // models run only every SLOW_FIND_MS. The other frames are for
        // movement only: back to the camera, and a break until the next
        // look. A notify ends the break, and the next frame gets a find.
        const bool slow = !show && !fast_finds && (face_at < 0 || look0 - face_at > LOST_US);
        if (slow && !find_now && look0 - found_at < SLOW_FIND_MS * 1000LL) {
            esp_camera_fb_return(fb);
            const int left = watch_ms - (int)((esp_timer_get_time() - asked) / 1000);
            find_now = left > 0 && ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(left));
            continue;
        }
        find_now = false;
        found_at = look0;
        wait_sum += (look0 - asked) / 1000;
        found_frame_t f = {.fb = fb, .zx = -1, .zy = -1};
        face_box_t *boxes = f.boxes;
        const int64_t t0 = esp_timer_get_time();
        // The crop: on a face found in it, or every other find with no face.
        bool zoom = false;
        if (zoom_on && zoom_buf && fb->width >= ZOOM_W && fb->height >= ZOOM_H) {
            if (zoom_face) {
                zoom = true;
            } else if (last_n == 0) {
                zoom = zoom_turn = !zoom_turn;
                zoom_cx = fb->width / 2;
                zoom_cy = fb->height / 2;
            }
        }
        int n;
        if (zoom) {
            n = zoom_find(fb, zoom_cx, zoom_cy, boxes, &f.zx, &f.zy);
            zoom_face = n > 0 && boxes[0].x1 - boxes[0].x0 < ZOOM_MAX_W;
            if (n > 0) {
                zoom_faces++;
            }
        } else {
            n = face_find(fb->buf, fb->width, fb->height, boxes, FACE_MAX);
            zoom_face = false;
            if (n > 0) {
                full_faces++;
            }
        }
        if (zoom_face) { // keep the crop on the face
            zoom_cx = (boxes[0].x0 + boxes[0].x1) / 2;
            zoom_cy = (boxes[0].y0 + boxes[0].y1) / 2;
        }
        f.n = n;
        const int first = face_first();
        const int ms = (esp_timer_get_time() - t0) / 1000;
        taskENTER_CRITICAL(&target_lock);
        target.seq++;
        target.n = n;
        target.first = first;
        target.w = fb->width;
        target.h = fb->height;
        target.taken = taken;
        for (int i = 0; i < n; i++) {
            target.boxes[i] = boxes[i];
        }
        taskEXIT_CRITICAL(&target_lock);
        // The record: every find with a face, and the first one without.
        if (n > 0) {
            const int cx = (boxes[0].x0 + boxes[0].x1) / 2, cy = (boxes[0].y0 + boxes[0].y1) / 2;
            events_find(n, cx, cy, boxes[0].x1 - boxes[0].x0, boxes[0].score,
                        (cx - fb->width / 2.0f) / (fb->width / 2.0f),
                        (cy - fb->height / 2.0f) / (fb->height / 2.0f),
                        (int)((esp_timer_get_time() - taken) / 1000));
        } else if (last_n > 0) {
            events_find(0, 0, 0, 0, 0, 0, 0, 0);
        }
        last_n = n;
        // To the screen if the view is open and free; if not, back to the camera.
        if (!show || xQueueSend(to_show, &f, 0) != pdTRUE) {
            esp_camera_fb_return(fb);
        }
        faces = n;
        finds++;
        ms_sum += ms;
        const int64_t now = esp_timer_get_time();
        age_sum += (now - target.taken) / 1000; // only the finder writes target.taken
        if (n > 0) {
            face_at = now;
            tr_sleep_activity(); // someone is there: stay awake
        }
        if (now - window >= 10000000) { // every 10 s: /log holds only 4 KB
            find_ms = ms_sum / finds;
            age_ms = age_sum / finds;
            wait_ms = wait_sum / finds;
            fps10 = (int)(finds * 10000000LL / (now - window));
            watch_us = (int)(look_sum / looks);
            watch_fps10 = (int)(looks * 10000000LL / (now - window));
            ESP_LOGI(TAG,
                     "%d face(s), find %d ms, frame age %d ms, wait %d ms, %d.%d finds/s, %d.%d "
                     "looks for movement/s of %d us, finder stack left %u B",
                     n, find_ms, age_ms, wait_ms, fps10 / 10, fps10 % 10, watch_fps10 / 10,
                     watch_fps10 % 10, watch_us, (unsigned)uxTaskGetStackHighWaterMark(NULL));
            finds = ms_sum = age_sum = wait_sum = looks = 0;
            look_sum = 0;
            window = now;
        }
        // No face for a while and the camera view closed: a break until the
        // next look for movement, if the find left any time.
        if (!show && !fast_finds && (face_at < 0 || now - face_at > LOST_US)) {
            const int left = watch_ms - (int)((now - asked) / 1000);
            find_now = left > 0 && ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(left));
        }
    }
}

esp_err_t track_init(void)
{
    head_lock = xSemaphoreCreateMutex();
    to_show = xQueueCreate(1, sizeof(found_frame_t));
    aim_cfg = aim_default;
    watch_init(&watch, heap_caps_calloc(WATCH_KEEP, WATCH_CELLS, MALLOC_CAP_SPIRAM));
    zoom_buf = heap_caps_malloc(ZOOM_W * ZOOM_H * 2, MALLOC_CAP_SPIRAM);
    if (!watch.mem) {
        ESP_LOGW(TAG, "no PSRAM for movement: the head only follows faces");
    }
    if (!head_lock || !to_show ||
        // Its stack in PSRAM: the model's data is there too, and internal
        // RAM is short (the echo canceller keeps 136 KB of it).
        xTaskCreatePinnedToCoreWithCaps(finder_task, "finder", 6144, NULL, 4, &finder, 1,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        finder = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void track_quiet(void)
{
    if (!finder) {
        return;
    }
    xSemaphoreTake(head_lock, portMAX_DELAY);
    events_note('Q');
    hold_until = esp_timer_get_time() + HOLD_US;
    want = false;
    xTaskNotifyGive(finder);
    // The finder ends its frame first, or its start of the camera.
    for (int i = 0; i < 300 && !(idle && !loaded); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (loaded || !idle) {
        ESP_LOGW(TAG, "the camera did not stop in 3 s");
    }
    if (tr_web_servos()) {
        tr_web_head_off();
    }
    err_x = err_y = 0;
    xSemaphoreGive(head_lock);
}

// True if the battery can take a head move: USB power, or the battery at
// MOVE_MIN_MV or more. Read at most once a second.
static bool power_for_moves(int64_t now)
{
    static int64_t next_check;
    static bool ok = true;
    if (now >= next_check) {
        next_check = now + 1000000;
        tr_power_t p;
        tr_battery_t b;
        const bool usb = tr_power_read(&p) == ESP_OK && p.usb;
        const bool now_ok = usb || tr_battery_read(&b) != ESP_OK || b.millivolts >= MOVE_MIN_MV;
        if (now_ok != ok) {
            ok = now_ok;
            if (ok) {
                ESP_LOGI(TAG, "battery ok again: the head moves");
            } else {
                ESP_LOGW(TAG, "battery below %d mV: the head stays still", MOVE_MIN_MV);
                events_note('B');
            }
        }
    }
    return ok;
}

static bool page_moved(int64_t now)
{
    const int64_t last_move = tr_web_last_move_us();
    return last_move >= 0 && now - last_move < IDLE_PAUSE_US;
}

// Send a head move and keep it in the history.
static void head_move(tr_servo_t axis, float from, float to, int ms, int64_t now)
{
    const int a = axis == TR_SERVO_YAW ? 0 : 1;
    sent[a][sent_count[a] % HISTORY] = (sent_move_t){.at = now, .ms = ms, .from = from, .to = to};
    sent_count[a]++;
    tr_servo_move(axis, to, ms);
    track_settle(esp_timer_get_time() + ms * 1000LL);
}

void track_settle(int64_t from)
{
    taskENTER_CRITICAL(&still_lock);
    if (from + SETTLE_US > still_at) {
        still_at = from + SETTLE_US;
    }
    taskEXIT_CRITICAL(&still_lock);
}

// Where the head was at time t, from the moves sent: straight lines from
// from to to. False if no move was still going at time t, or later: then the
// head stood still since, and a read of the servo tells more.
static bool head_at(tr_servo_t axis, int64_t t, float *degrees)
{
    const int a = axis == TR_SERVO_YAW ? 0 : 1;
    const int n = sent_count[a] < HISTORY ? sent_count[a] : HISTORY;
    if (n == 0) {
        return false;
    }
    const sent_move_t *last = &sent[a][(sent_count[a] - 1) % HISTORY];
    if (t >= last->at + last->ms * 1000LL) {
        return false;
    }
    // The newest move sent at or before t. Before all of them: where the
    // oldest one started.
    for (int i = 1; i <= n; i++) {
        const sent_move_t *m = &sent[a][(sent_count[a] - i) % HISTORY];
        if (m->at <= t) {
            const float done = (float)(t - m->at) / (m->ms * 1000.0f);
            *degrees = done >= 1.0f ? m->to : m->from + (m->to - m->from) * done;
            return true;
        }
    }
    *degrees = sent[a][(sent_count[a] - n) % HISTORY].from;
    return true;
}

// Move time for a turn of this many degrees: about the same speed for small
// and big turns, but at least min_ms.
static int move_ms(float degrees, int ms_per_deg, int min_ms)
{
    return follow_move_ms(degrees, ms_per_deg, min_ms, MOVE_MAX_MS);
}

// Where the head was on one axis when the camera took the frame (was), and
// where it is now (here). moving: a move was still going at that time, so was
// comes from the moves sent. If not, the head stood still since the frame:
// it is where it was. read: ask the servo (it has power); if not, or if it
// does not answer, here is the last goal sent. True if the servo answered.
static bool head_pose(tr_servo_t axis, int64_t taken, bool read, float goal, float *was,
                      float *here, bool *moving)
{
    tr_servo_state_t st;
    *moving = head_at(axis, taken, was);
    const bool answered = read && tr_servo_read(axis, &st) == ESP_OK;
    *here = answered ? st.degrees : goal;
    if (!*moving || !compensate) {
        *was = *here;
    }
    return answered;
}

// One axis of a follow move. err: where the face is, -1 to 1, as seen from
// where the head was when the camera took the frame (was). With the aim on
// it is where the face is now; with it off, where it was in the frame. The
// new goal is was plus err times half the view. Before 2026-11-30 it was
// where the head is now plus err, and the finds made from frames taken
// before a move ended added that move again: the head went past the face,
// mostly up and down.
// goal: the last goal sent on this axis, updated. True if it moved.
static bool follow_axis(tr_servo_t axis, float err, float sign, float half_view, float lo, float hi,
                        float was, float here, bool moving, int64_t now, float *goal)
{
    // bench-01: the rule itself is in follow.c, so the simulation runs it too.
    const follow_cfg_t cfg = {.gain = follow_gain,
                              .dead_in = FOLLOW_DEAD,
                              .dead_out = dead_out,
                              .ms_per_deg = MS_PER_DEG,
                              .min_ms = follow_min_ms,
                              .max_ms = MOVE_MAX_MS};
    const int a = axis == TR_SERVO_YAW ? 0 : 1;
    float to;
    int ms;
    if (!follow_plan(&cfg, &axis_active[a], *goal, err, sign, half_view, lo, hi, was, here,
                     moving && compensate, &to, &ms)) {
        return false;
    }
    head_move(axis, here, to, ms, now);
    events_move(axis == TR_SERVO_YAW ? 'Y' : 'P', here, to, ms);
    *goal = to;
    return true;
}

// bench-01: send a move that comes from M5Stack's code, on both axes. Their
// range is wider than ours (yaw 135 degrees, pitch 0 to 90): the move stays
// inside our safe range. No read of the servos, as in their code: the move
// starts from the last goal. True if it was sent.
static bool official_send(const official_move_t *m, int64_t now)
{
    if (page_moved(now) || !tr_web_servos() || !power_for_moves(now) ||
        tr_web_head_power() != ESP_OK) {
        return false;
    }
    const float yaw = fminf(fmaxf(m->yaw, -80.0f), 80.0f);
    const float pitch = fminf(fmaxf(m->pitch, TR_PITCH_MIN), TR_PITCH_MAX);
    head_move(TR_SERVO_YAW, follow_yaw, yaw, m->ms, now);
    head_move(TR_SERVO_PITCH, follow_pitch, pitch, m->ms, now);
    events_move('Y', follow_yaw, yaw, m->ms);
    events_move('P', follow_pitch, pitch, m->ms);
    follow_yaw = yaw;
    follow_pitch = pitch;
    return true;
}

// Turn toward the face. True if the head moved. With move false it only
// keeps track of the face (for the eyes), and the head stays still.
static bool follow_step(int64_t now, bool move)
{
    taskENTER_CRITICAL(&target_lock);
    const target_t t = target;
    taskEXIT_CRITICAL(&target_lock);
    bool moved = false;
    if (t.seq != seen_seq) {
        seen_seq = t.seq;
        if (t.n > 0 && t.w > 0 && t.h > 0 && bench_follow == FOLLOW_OFFICIAL) {
            // bench-01: M5Stack's rule. The first face the model gave, where
            // it is in the frame, and one move for each find.
            const face_box_t *b = &t.boxes[t.first < t.n ? t.first : 0];
            const float ex = ((b->x0 + b->x1) / 2 - t.w / 2.0f) / (t.w / 2.0f);
            const float ey = ((b->y0 + b->y1) / 2 - t.h / 2.0f) / (t.h / 2.0f);
            if (!following) {
                events_note('S');
            }
            following = true;
            last_seen = now;
            err_x = ex;
            err_y = ey;
            const official_move_t m = official_face(&official, ex, ey, YAW_SIGN);
            moved = move && official_send(&m, now);
        } else if (t.n > 0 && t.w > 0 && t.h > 0) {
            // bench-01: for the search "home", a face was here.
            official.neutral = false;
            official.lost = 0;
            // The head on both axes, at the frame and now.
            const bool servos = tr_web_servos();
            bool powered = servos && tr_web_head_powered();
            float was[2], here[2];
            bool moving[2];
            bool read = head_pose(TR_SERVO_YAW, t.taken, powered, follow_yaw, &was[0], &here[0],
                                  &moving[0]);
            read = head_pose(TR_SERVO_PITCH, t.taken, powered, follow_pitch, &was[1], &here[1],
                             &moving[1]) &&
                   read;
            // Each face: where it was in the frame, -1 to 1, and its angle
            // in the room.
            float ex[FACE_MAX], ey[FACE_MAX];
            aim_face_t in_room[FACE_MAX];
            for (int i = 0; i < t.n; i++) {
                const face_box_t *b = &t.boxes[i];
                ex[i] = ((b->x0 + b->x1) / 2 - t.w / 2.0f) / (t.w / 2.0f);
                ey[i] = ((b->y0 + b->y1) / 2 - t.h / 2.0f) / (t.h / 2.0f);
                in_room[i] = (aim_face_t){.yaw = was[0] + YAW_SIGN * ex[i] * half_yaw,
                                          .pitch = was[1] + PITCH_SIGN * ey[i] * half_pitch,
                                          .w = b->x1 - b->x0};
            }
            // The face to follow, and where the head should look: -1 to 1
            // from where the head was at the frame, as follow_axis takes it.
            int k = 0; // the biggest
            float to_x = ex[0], to_y = ey[0];
            if (aim_on) {
                float yaw, pitch;
                k = aim_update(&aim, &aim_cfg, in_room, t.n, t.taken);
                if (k >= 0 && aim_at(&aim, now, aim_lead_s, &yaw, &pitch)) {
                    to_x = (yaw - was[0]) / (YAW_SIGN * half_yaw);
                    to_y = (pitch - was[1]) / (PITCH_SIGN * half_pitch);
                    events_aim(k, (t.boxes[k].x0 + t.boxes[k].x1) / 2,
                               (t.boxes[k].y0 + t.boxes[k].y1) / 2, in_room[k].w, to_x, to_y,
                               in_room[k].yaw, in_room[k].pitch);
                }
            }
            // k < 0: faces, but not the one we follow. Wait for it: aim
            // takes another one after a few finds like this.
            if (k >= 0) {
                if (!following) {
                    events_note('S');
                }
                following = true;
                last_seen = now;
                err_x = ex[k];
                err_y = ey[k];
                const bool turn =
                    fabsf(to_x) > dead_out || fabsf(to_y) > dead_out || moving[0] || moving[1];
                if (move && turn && !page_moved(now) && servos && power_for_moves(now) &&
                    tr_web_head_power() == ESP_OK) {
                    if (!powered) {
                        // The servos have power only now: read where the head is.
                        head_pose(TR_SERVO_YAW, t.taken, true, follow_yaw, &was[0], &here[0],
                                  &moving[0]);
                        head_pose(TR_SERVO_PITCH, t.taken, true, follow_pitch, &was[1], &here[1],
                                  &moving[1]);
                    }
                    const bool y = follow_axis(TR_SERVO_YAW, to_x, YAW_SIGN, half_yaw, -80.0f,
                                               80.0f, was[0], here[0], moving[0], now, &follow_yaw);
                    const bool p =
                        follow_axis(TR_SERVO_PITCH, to_y, PITCH_SIGN, half_pitch, TR_PITCH_MIN,
                                    TR_PITCH_MAX, was[1], here[1], moving[1], now, &follow_pitch);
                    moved = y || p;
                } else if (move && read) {
                    // No move: where the head really is, for the record (does
                    // it sink with the torque off?).
                    events_pose(here[0], here[1]);
                }
            }
        } else {
            if (aim_on && bench_follow == FOLLOW_OURS) {
                aim_update(&aim, &aim_cfg, NULL, 0, t.taken); // a find with no face
            }
            if (bench_search == SEARCH_HOME) {
                // bench-01: M5Stack's example. After 20 finds with no face,
                // the head goes back to the middle, once.
                const official_move_t m = official_no_face(&official);
                if (m.move && move && official_send(&m, now)) {
                    events_note('H');
                    home_moves++;
                    moved = true;
                }
            }
        }
    }
    if (following && now - last_seen > LOST_US) {
        following = false; // lost: the eyes go back to the center
        axis_active[0] = axis_active[1] = false;
        aim_reset(&aim);
        events_note('L');
        err_x = err_y = 0;
    }
    return moved;
}

// Turn toward movement, when there is no face: the finder is sure something
// moved (watch.h: a few frames agree, all taken with the head still). Not
// when the room is too dark (the picture is noise) or something is right in
// front of the camera (light.c). The head turns so the movement comes to the
// center, the same way it turns to a face; then the face finder may see a
// face there. Returns the move time, or 0.
static int motion_step(int64_t now)
{
    taskENTER_CRITICAL(&target_lock);
    const target_t t = target;
    taskEXIT_CRITICAL(&target_lock);
    const bool fresh = t.mseq != motion_seq;
    motion_seq = t.mseq;
    // Where the head is now, against the last read. Only while the servos
    // have power: a failed read takes 10 ms, and without power nothing holds
    // the head anyway. Every POSE_US, and when the finder saw movement.
    const bool idle = !following && t.n == 0 && tr_web_servos() && tr_web_head_powered();
    if (!idle) {
        pose_known = false;
    }
    if (!fresh && (!idle || now - pose_at < POSE_US)) {
        return 0;
    }
    tr_servo_state_t sy, sp;
    const bool pose = idle && tr_servo_read(TR_SERVO_YAW, &sy) == ESP_OK &&
                      tr_servo_read(TR_SERVO_PITCH, &sp) == ESP_OK;
    pose_at = now;
    const bool slipped =
        pose && pose_known &&
        (fabsf(sy.degrees - slip_yaw) > SLIP_DEG || fabsf(sp.degrees - slip_pitch) > SLIP_DEG);
    pose_known = pose;
    if (pose) {
        slip_yaw = sy.degrees;
        slip_pitch = sp.degrees;
    }
    if (slipped) {
        // The head moved by itself: the frames until now don't count.
        track_settle(now);
        if (fresh) {
            motion_slips++;
            events_pose(sy.degrees, sp.degrees);
        }
        return 0;
    }
    // The frames may count no more since the finder saw the movement (a
    // hand in front of the camera went away, or the torque went off).
    taskENTER_CRITICAL(&still_lock);
    const int64_t not_before = still_at;
    taskEXIT_CRITICAL(&still_lock);
    if (!fresh || following || t.n > 0 || now - t.moved > MOTION_FRESH_US || t.moved < not_before) {
        return 0;
    }
    motion_last = t.cells;
    if (light_dark() || light_near()) {
        motion_skipped++;
        return 0;
    }
    const float ex = (t.mx - MOTION_W / 2.0f) / (MOTION_W / 2.0f);
    const float ey = (t.my - MOTION_H / 2.0f) / (MOTION_H / 2.0f);
    if ((fabsf(ex) <= FOLLOW_DEAD && fabsf(ey) <= FOLLOW_DEAD) || page_moved(now) ||
        !tr_web_servos() || !power_for_moves(now) || tr_web_head_power() != ESP_OK) {
        return 0; // in the middle already, or the head may not move
    }
    events_motion(t.cells, t.mx, t.my, ex, ey);
    tr_servo_state_t st;
    float yaw = follow_yaw, pitch = follow_pitch;
    if (tr_servo_read(TR_SERVO_YAW, &st) == ESP_OK) {
        yaw = st.degrees;
    }
    if (tr_servo_read(TR_SERVO_PITCH, &st) == ESP_OK) {
        pitch = st.degrees;
    }
    pose_known = false; // the head moves now
    const float to_yaw = fminf(fmaxf(yaw + YAW_SIGN * ex * half_yaw, -80.0f), 80.0f);
    const float to_pitch =
        fminf(fmaxf(pitch + PITCH_SIGN * ey * half_pitch, TR_PITCH_MIN), TR_PITCH_MAX);
    // Both axes arrive together.
    const int ms = move_ms(fmaxf(fabsf(to_yaw - yaw), fabsf(to_pitch - pitch)), SEARCH_MS_PER_DEG,
                           SEARCH_MIN_MS);
    head_move(TR_SERVO_YAW, yaw, to_yaw, ms, now);
    head_move(TR_SERVO_PITCH, pitch, to_pitch, ms, now);
    events_move('Y', yaw, to_yaw, ms);
    events_move('P', pitch, to_pitch, ms);
    follow_yaw = to_yaw;
    follow_pitch = to_pitch;
    motion_turns++;
    moved_at = now;
    return ms;
}

// bench-01: the factory firmware's idle moves, when the search is "idle". A
// look at a random spot every 4 to 8 s, and none while a face is followed.
// Returns the move time, or 0.
static int idle_step(int64_t now)
{
    if (following) {
        idle_paused = true;
        return 0;
    }
    if (idle_paused) {
        idle_paused = false;
        official_idle_resume(&idle_look, now);
    }
    official_move_t m;
    if (!official_idle_step(&idle_look, now, now < look_until, follow_yaw, follow_pitch, &m) ||
        !official_send(&m, now)) {
        return 0;
    }
    events_note('I');
    idle_looks++;
    look_until = now + m.ms * 1000LL;
    moved_at = now; // as a turn toward movement: the servo power stays on
    return m.ms;
}

// bench-01: change the follow rule and the search, as the page asked.
static void bench_apply(int64_t now)
{
    const int ask = bench_ask - 1;
    bench_ask = 0;
    bench_follow = ask / 4;
    bench_search = ask % 4;
    const bool theirs = bench_follow == FOLLOW_OFFICIAL;
    // M5Stack's loop finds faces on every frame, in the whole frame, with
    // the model's own scores (0.5 and 0.5). Ours: the zoom, MSR at 0.35, and
    // with no face 2 finds per second and 10 looks for movement.
    fast_finds = theirs || bench_search != SEARCH_WATCH;
    zoom_on = !theirs;
    ask_msr = theirs ? 0.5f : 0.35f;
    ask_mnp = 0.5f;
    official_reset(&official);
    official_idle_reset(&idle_look, IDLE_SEED, now);
    idle_paused = false;
    look_until = 0;
    following = false;
    axis_active[0] = axis_active[1] = false;
    aim_reset(&aim);
    err_x = err_y = 0;
    release_at = now + RELEASE_US;
    events_bench(bench_follow, bench_search);
    ESP_LOGI(TAG, "bench: follow %s, search %s", follow_names[bench_follow],
             search_names[bench_search]);
    if (theirs) {
        // As the example's setup(): the head to the middle.
        const official_move_t m = {
            .move = true, .yaw = 0, .pitch = OFFICIAL_PITCH_MID, .ms = OFFICIAL_HOME_MS};
        official_send(&m, now);
    }
    if (finder) {
        xTaskNotifyGive(finder);
    }
}

void track_step(int64_t now, bool quiet, bool move)
{
    if (!finder || failed || quiet || now < hold_until) {
        return;
    }
    if (xSemaphoreTake(head_lock, 0) != pdTRUE) {
        return; // track_quiet() is at work
    }
    // track_quiet() may have run since the check above: look again, now
    // with the lock. Without this the camera started just as sleep cut its
    // power.
    if (esp_timer_get_time() < hold_until || tr_sleep_asleep()) {
        xSemaphoreGive(head_lock);
        return;
    }
    if (!want) { // start, or start again after a talk
        want = true;
        following = false;
        aim_reset(&aim);
        since = now;
        xTaskNotifyGive(finder);
        // Home at boot: straight ahead, pitch at its low safe end.
        if (!homed && tr_web_servos() && power_for_moves(now) && tr_web_head_power() == ESP_OK) {
            ESP_LOGI(TAG, "head: home (boot)");
            events_note('H');
            tr_servo_state_t y = {.degrees = HOME_YAW}, p = {.degrees = HOME_PITCH};
            tr_servo_read(TR_SERVO_YAW, &y); // where it starts, for the history
            tr_servo_read(TR_SERVO_PITCH, &p);
            head_move(TR_SERVO_YAW, y.degrees, HOME_YAW, HOME_MS, now);
            head_move(TR_SERVO_PITCH, p.degrees, HOME_PITCH, HOME_MS, now);
            follow_yaw = HOME_YAW;
            follow_pitch = HOME_PITCH;
            release_at = now + (HOME_MS + 300) * 1000;
        }
        homed = true;
    }
    if (loaded && kick_axis && move && tr_web_servos() && tr_web_head_power() == ESP_OK) {
        // A kick (track_kick): turn the head away from the face, then
        // following brings it back. The record shows how.
        const tr_servo_t axis = kick_axis == 'y' ? TR_SERVO_YAW : TR_SERVO_PITCH;
        tr_servo_state_t st;
        float *goal = axis == TR_SERVO_YAW ? &follow_yaw : &follow_pitch;
        const float here = tr_servo_read(axis, &st) == ESP_OK ? st.degrees : *goal;
        const float lo = axis == TR_SERVO_YAW ? -80.0f : TR_PITCH_MIN;
        const float hi = axis == TR_SERVO_YAW ? 80.0f : TR_PITCH_MAX;
        const float to = fminf(fmaxf(here + kick_deg, lo), hi);
        events_note('K');
        head_move(axis, here, to, 300, now);
        events_move(kick_axis == 'y' ? 'Y' : 'P', here, to, 300);
        *goal = to;
        release_at = now + RELEASE_US;
        kick_axis = 0;
    }
    if (bench_ask) {
        bench_apply(now);
    }
    if (loaded) {
        if (follow_step(now, move)) {
            release_at = now + RELEASE_US; // torque off when it stops moving
        }
        // bench-01: our turn toward movement only with the search "watch".
        const int look_ms = move && bench_search == SEARCH_WATCH ? motion_step(now) : 0;
        if (look_ms) {
            // The torque stays on for a while: no sinking, and the next
            // turn starts at once.
            release_at = now + look_ms * 1000LL + ALERT_US;
        }
        const int idle_ms = move && bench_search == SEARCH_IDLE ? idle_step(now) : 0;
        if (idle_ms) {
            release_at = now + idle_ms * 1000LL + RELEASE_US;
        }
    }
    // bench-01: M5Stack's example never turns the torque off. With its follow
    // rule or its search, the head holds.
    if (bench_follow == FOLLOW_OFFICIAL || bench_search == SEARCH_HOME) {
        release_at = 0;
        xSemaphoreGive(head_lock);
        return;
    }
    // The head is still. Only the torque goes off, so the next move starts at
    // once. After a minute with no face and no movement the servo power goes
    // off too (about 30 mA less). The head sinks a little when the torque
    // goes off, so the frames of the next TORQUE_SETTLE_MS don't count for
    // movement.
    int64_t no_face_since = last_seen > since ? last_seen : since;
    if (moved_at > no_face_since) {
        no_face_since = moved_at;
    }
    if (release_at && now >= release_at) {
        release_at = 0;
        track_settle(now + torque_settle_ms * 1000LL - SETTLE_US);
        if (following || now - no_face_since < POWER_OFF_US) {
            tr_servo_torque(TR_SERVO_YAW, false);
            tr_servo_torque(TR_SERVO_PITCH, false);
            events_note('T');
        } else {
            tr_web_head_off();
            events_note('P');
        }
    } else if (!release_at && !following && now - no_face_since >= POWER_OFF_US &&
               tr_web_servos() && tr_web_head_powered()) {
        tr_web_head_off(); // the last rest was before the minute ended
        track_settle(now + torque_settle_ms * 1000LL - SETTLE_US);
        events_note('P');
    }
    xSemaphoreGive(head_lock);
}

// A box of 2-pixel lines on an RGB565 frame (high byte first).
static void draw_box(camera_fb_t *fb, const face_box_t *b, uint16_t color)
{
    const int w = fb->width, h = fb->height;
    for (int y = b->y0; y <= b->y1; y++) {
        for (int x = b->x0; x <= b->x1; x++) {
            const bool edge = x - b->x0 < 2 || b->x1 - x < 2 || y - b->y0 < 2 || b->y1 - y < 2;
            if (edge && x >= 0 && x < w && y >= 0 && y < h) {
                uint8_t *p = fb->buf + ((size_t)y * w + x) * 2;
                p[0] = color >> 8;
                p[1] = color & 0xFF;
            }
        }
    }
}

// A red box with an X at the top right of the frame, so it is clear how to
// leave. (As in 08-face.)
static void draw_exit_mark(camera_fb_t *fb)
{
    const uint16_t red = TR_LCD_RGB(200, 40, 40), white = TR_LCD_WHITE;
    for (int y = 0; y < 32 && y < (int)fb->height; y++) {
        for (int x = fb->width - 40; x < (int)fb->width; x++) {
            const int dx = x - (fb->width - 40), d1 = dx - y - 4, d2 = dx + y - 36;
            const bool cross =
                dx > 8 && dx < 32 && y > 4 && y < 28 && (abs(d1) <= 1 || abs(d2) <= 1);
            const uint16_t c = cross ? white : red;
            uint8_t *p = fb->buf + ((size_t)y * fb->width + x) * 2;
            p[0] = c >> 8;
            p[1] = c & 0xFF;
        }
    }
}

// Flip the frame left to right, so the camera view works like a mirror: you
// move right, your picture moves right. Only for the screen; the finder and
// the movement already used the frame as the camera gives it.
static void mirror(camera_fb_t *fb)
{
    for (size_t y = 0; y < fb->height; y++) {
        uint16_t *row = (uint16_t *)(fb->buf + y * fb->width * 2);
        for (size_t l = 0, r = fb->width - 1; l < r; l++, r--) {
            const uint16_t tmp = row[l];
            row[l] = row[r];
            row[r] = tmp;
        }
    }
}

void track_show(bool on)
{
    if (!finder || on == show) {
        return;
    }
    show = on;
    if (on) {
        xTaskNotifyGive(finder); // no break before the first frame
    } else {
        found_frame_t f;
        if (xQueueReceive(to_show, &f, 0) == pdTRUE) {
            esp_camera_fb_return(f.fb);
        }
    }
}

void track_frame(void)
{
    if (!finder) {
        return;
    }
    taskENTER_CRITICAL(&show_lock);
    const bool no = stopping;
    showing = !no;
    taskEXIT_CRITICAL(&show_lock);
    if (no) {
        return;
    }
    found_frame_t f;
    if (xQueueReceive(to_show, &f, 1) == pdTRUE) {
        for (int i = 0; i < f.n; i++) { // green: the biggest, the one the head follows
            draw_box(f.fb, &f.boxes[i], i == 0 ? TR_SCREEN_GREEN : TR_SCREEN_YELLOW);
        }
        // The center and the dead zone, to check that the head centers the face.
        const int cx = f.fb->width / 2, cy = f.fb->height / 2;
        const int dx = (int)(FOLLOW_DEAD * cx), dy = (int)(FOLLOW_DEAD * cy);
        const face_box_t dead = {cx - dx, cy - dy, cx + dx, cy + dy, 0};
        const face_box_t cross_h = {cx - 8, cy, cx + 8, cy + 1, 0},
                         cross_v = {cx, cy - 8, cx + 1, cy + 8, 0};
        draw_box(f.fb, &dead, CENTER_FG);
        draw_box(f.fb, &cross_h, CENTER_FG);
        draw_box(f.fb, &cross_v, CENTER_FG);
        if (f.zx >= 0) { // the crop the find used
            const face_box_t z = {f.zx, f.zy, f.zx + ZOOM_W - 1, f.zy + ZOOM_H - 1, 0};
            draw_box(f.fb, &z, ZOOM_FG);
        }
        mirror(f.fb);
        draw_exit_mark(f.fb); // after the flip, so the X stays at the top right
        tr_lcd_blit(0, 0, f.fb->width, f.fb->height, f.fb->buf);
        esp_camera_fb_return(f.fb);
        // How many frames reach the screen, over 2 s, for GET /face.
        static int shows;
        static int64_t window;
        const int64_t now = esp_timer_get_time();
        shows++;
        if (now - window >= 2000000) {
            show_fps10 = window ? (int)(shows * 10000000LL / (now - window)) : 0;
            shows = 0;
            window = now;
        }
    }
    taskENTER_CRITICAL(&show_lock);
    showing = false;
    taskEXIT_CRITICAL(&show_lock);
}

void track_eyes(float *x, float *y)
{
    *x = err_x;
    *y = err_y;
}

int track_status(char *text, size_t size)
{
    if (!finder || failed) {
        return snprintf(text, size, "track: off (no camera, or no memory)\n");
    }
    if (!loaded) {
        return snprintf(text, size, "track: %s\n",
                        want ? "starting" : "stopped, the camera is off");
    }
    if (show) {
        return snprintf(
            text, size,
            "track: %d face(s), find %d ms, frame age %d ms, wait %d ms, %d.%d finds/s, %d.%d "
            "frames/s on the screen\n",
            faces, find_ms, age_ms, wait_ms, fps10 / 10, fps10 % 10, show_fps10 / 10,
            show_fps10 % 10);
    }
    int at = snprintf(
        text, size,
        "track: %d face(s), find %d ms, frame age %d ms, wait %d ms, %d.%d finds/s, half view "
        "%.1f/%.1f deg, delay fix %s, moves of %d ms or more, gain %.2f, stops at %.2f\n",
        faces, find_ms, age_ms, wait_ms, fps10 / 10, fps10 % 10, half_yaw, half_pitch,
        compensate ? "on" : "off", follow_min_ms, follow_gain, dead_out);
    if (at < 0 || at >= (int)size) {
        return at;
    }
    float msr, mnp;
    face_scores(&msr, &mnp);
    const int z = snprintf(text + at, size - at,
                           "zoom: %s, faces found %d in the crop, %d in the whole frame; scores "
                           "MSR %.2f, MNP %.2f; noise %d.%02d\n",
                           zoom_on ? "on" : "off", zoom_faces, full_faces, msr, mnp,
                           noise100 < 0 ? 0 : noise100 / 100, noise100 < 0 ? 0 : noise100 % 100);
    if (z < 0 || at + z >= (int)size) {
        return at;
    }
    at += z;
    const int m = snprintf(
        text + at, size - at, "aim: %s, alpha %.2f, beta %.2f, looks ahead %d ms at most\n",
        aim_on ? "on" : "off", aim_cfg.alpha, aim_cfg.beta, (int)(aim_lead_s * 1000));
    if (m < 0 || at + m >= (int)size) {
        return at;
    }
    at += m;
    return at + snprintf(text + at, size - at,
                         "movement: %d turns, %d skipped (dark or near), %d skipped (the head "
                         "slipped), last %d cells, diff %d, min %d cells, %d ms after the torque "
                         "goes off\n"
                         "watch: %d.%d looks/s of %d us, every %d ms against %d ms before, %d of "
                         "3 frames; %d frames with movement, sure %d times\n",
                         motion_turns, motion_skipped, motion_slips, motion_last, motion_diff,
                         motion_min, torque_settle_ms, watch_fps10 / 10, watch_fps10 % 10, watch_us,
                         watch_ms, watch_ref_ms, watch_need, motion_frames, motion_sure);
}

void track_smooth(int min_ms, float gain, float out)
{
    if (min_ms >= 100) {
        follow_min_ms = min_ms;
    }
    if (gain > 0 && gain <= 1) {
        follow_gain = gain;
    }
    if (out > 0 && out <= FOLLOW_DEAD) {
        dead_out = out;
    }
}

void track_aim(int on, float alpha, float beta, int lead_ms)
{
    if (on >= 0) {
        aim_on = on != 0;
    }
    if (alpha > 0 && alpha <= 1) {
        aim_cfg.alpha = alpha;
    }
    if (beta > 0 && beta <= 1) {
        aim_cfg.beta = beta;
    }
    if (lead_ms >= 0 && lead_ms <= 1000) {
        aim_lead_s = lead_ms / 1000.0f;
    }
}

void track_zoom(int on, float msr, float mnp)
{
    if (on >= 0) {
        zoom_on = on != 0;
    }
    ask_msr = msr;
    ask_mnp = mnp;
}

void track_motion_tune(int diff, int min, int settle_ms)
{
    if (settle_ms > 0) {
        torque_settle_ms = settle_ms;
    }
    if (diff > 0) {
        motion_diff = diff;
    }
    if (min > 0) {
        motion_min = min;
    }
}

void track_watch(int ms, int ref_ms, int need)
{
    if (ms >= 50 && ms <= 1000) {
        watch_ms = ms;
    }
    if (ref_ms >= 50 && ref_ms <= 600) {
        watch_ref_ms = ref_ms;
    }
    if (need >= 1 && need <= WATCH_VOTES) {
        watch_need = need;
    }
}

int track_cam_test(char *text, size_t size)
{
    if (!finder || !loaded) {
        return snprintf(text, size, "camera: off (follow on, or open the camera view)\n");
    }
    test_done = false;
    test_ask = true;
    xTaskNotifyGive(finder); // no break first
    for (int i = 0; i < 100 && !test_done; i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (!test_done) {
        return snprintf(text, size, "camera: the test did not end in 5 s\n");
    }
    return snprintf(text, size, "camera: %d.%d frames/s, brightness %d, contrast %d\n",
                    test_fps10 / 10, test_fps10 % 10, test_luma, test_contrast);
}

int track_cam_reg(int reg, int val)
{
    if (!finder || !loaded) {
        return -1;
    }
    sensor_t *s = esp_camera_sensor_get();
    if (!s) {
        return -1;
    }
    if (val >= 0 && s->set_reg(s, reg, 0xFF, val) < 0) {
        return -1;
    }
    return s->get_reg(s, reg, 0xFF);
}

void track_tune(float yaw, float pitch, int fix)
{
    if (yaw > 0) {
        half_yaw = yaw;
    }
    if (pitch > 0) {
        half_pitch = pitch;
    }
    if (fix >= 0) {
        compensate = fix != 0;
    }
}

void track_kick(char axis, float degrees)
{
    kick_deg = degrees;
    kick_axis = axis == 'p' ? 'p' : 'y';
}

void track_bench(int follow, int search)
{
    const int f = follow == 0 || follow == 1 ? follow : bench_follow;
    const int s = search >= 0 && search <= 2 ? search : bench_search;
    bench_ask = 1 + f * 4 + s;
}

int track_bench_status(char *text, size_t size)
{
    return snprintf(text, size, "bench: follow %s, search %s; %d idle looks, %d moves home\n",
                    follow_names[bench_follow], search_names[bench_search], idle_looks,
                    home_moves);
}
