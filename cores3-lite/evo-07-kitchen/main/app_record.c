// Teach the door: a guided recording for the door model (record.c). It
// opens from the fridge panel of the Home card, or with POST /record?start=1.
//
//   first    what to do, Start and Cancel
//   running  one request at a time, with a beep, the seconds left and Stop
//   done     how much was taken and how to get it
#include <stdio.h>
#include "esp_timer.h"
#include "gfx.h"
#include "record.h"
#include "sound.h"
#include "ui.h"

enum { FIRST, RUNNING, DONE };
static int page;
static bool start_now; // asked over the network: no first page
static record_state_t st;
static int drawn_left = -1;
static record_upload_t drawn_upload;
static int64_t tick_at;

void app_record_now(void)
{
    start_now = true;
    ui_open(&app_record);
}

static uint16_t color(int kind)
{
    return kind == REC_OPEN ? C_BLUE : kind == REC_CLOSE ? C_AMBER : C_INK2;
}

static void draw_first(void)
{
    gfx_fill(C_BG);
    gfx_text_center(GFX_W / 2, 14, 4, C_INK, -1, "Teach the door");
    gfx_text_center(GFX_W / 2, 66, 2, C_INK2, -1, "Put me on the fridge door.");
    gfx_text_center(GFX_W / 2, 92, 2, C_INK2, -1, "Then do what I ask, once,");
    char text[40];
    snprintf(text, sizeof(text), "after each beep. %d seconds.", record_seconds());
    gfx_text_center(GFX_W / 2, 118, 2, C_INK2, -1, text);
    if (st.upload == REC_UP_WAITING || st.upload == REC_UP_SENDING || st.upload == REC_UP_FAILED) {
        // A new recording takes the place of the last one.
        gfx_text_center(GFX_W / 2, 144, 1, C_AMBER, -1, "The last recording is not saved yet");
    }
    ui_button(20, 168, 132, 52, "Start", false);
    ui_pill(168, 168, 132, 52, C_BAND);
    gfx_text_center(234, 186, 2, C_INK, -1, "Cancel");
    gfx_flush_all();
}

static void draw_left(void)
{
    char text[8];
    gfx_rect(GFX_W / 2 - 40, 118, 80, 52, C_BG);
    snprintf(text, sizeof(text), "%d", st.left_s);
    gfx_text_center(GFX_W / 2, 120, 6, C_INK, -1, text);
    gfx_flush(118, 52);
    drawn_left = st.left_s;
}

static void draw_running(void)
{
    char text[24];
    const uint16_t c = color(st.kind);
    gfx_fill(C_BG);
    gfx_rect(0, 0, GFX_W, 8, c);
    gfx_text_center(GFX_W / 2, 30, 4, c, -1, st.text);
    gfx_text_center(GFX_W / 2, 78, 2, C_INK2, -1, st.hint);
    // How far it is, and the way out.
    gfx_rrect(20, 186, GFX_W - 40, 6, 3, C_BAND);
    gfx_rrect(20, 186, (GFX_W - 40) * st.step / st.steps, 6, 3, c);
    snprintf(text, sizeof(text), "%d of %d", st.step, st.steps);
    gfx_text(20, 206, 2, C_INK2, -1, text);
    ui_text_right(GFX_W - 20, 206, 2, C_INK2, "Tap to stop");
    gfx_flush_all();
    draw_left();
}

// The line that says where the recording is. It changes while the page shows.
static void draw_upload(void)
{
    char text[40];
    gfx_rect(0, 100, GFX_W, 56, C_BG);
    switch (st.upload) {
        case REC_UP_WAITING:
        case REC_UP_SENDING:
            gfx_text_center(GFX_W / 2, 104, 2, C_INK2, -1,
                            st.why[0] ? "Not sent yet. Trying again." : "Sending it...");
            break;
        case REC_UP_SAVED:
            gfx_text_center(GFX_W / 2, 104, 2, C_GREEN, -1, "Saved in the cloud");
            break;
        case REC_UP_FAILED:
            snprintf(text, sizeof(text), "Not saved: %s", st.why);
            gfx_text_center(GFX_W / 2, 104, 2, C_AMBER, -1, text);
            gfx_text_center(GFX_W / 2, 130, 2, C_INK2, -1, "It stays here until a restart.");
            break;
        default: // a build with no Worker
            gfx_text_center(GFX_W / 2, 104, 2, C_INK2, -1, "It stays here until a restart.");
            gfx_text_center(GFX_W / 2, 130, 2, C_INK2, -1, "Take it with GET /record.");
    }
    gfx_flush(100, 56);
    drawn_upload = st.upload;
}

static void draw_done(void)
{
    char text[40];
    gfx_fill(C_BG);
    if (st.samples < 50) { // as in the emulator, where the sensor has no queue
        gfx_text_center(GFX_W / 2, 20, 4, C_AMBER, -1, "Nothing");
        gfx_text_center(GFX_W / 2, 74, 2, C_INK, -1, "The motion sensor");
        gfx_text_center(GFX_W / 2, 104, 2, C_INK, -1, "gave no readings.");
        drawn_upload = st.upload;
    } else {
        gfx_text_center(GFX_W / 2, 20, 4, C_GREEN, -1, "Done");
        snprintf(text, sizeof(text), "%d s recorded", st.samples / 50);
        gfx_text_center(GFX_W / 2, 74, 2, C_INK, -1, text);
    }
    ui_button(94, 168, 132, 52, "OK", false);
    gfx_flush_all();
    if (st.samples >= 50) {
        draw_upload();
    }
}

static void beep(int kind)
{
    // Higher for "open", lower for "close", so the screen need not be
    // watched. Low tones: a 990 Hz beep shook the accelerometer (record.c).
    sound_beep(kind == REC_OPEN ? 660 : kind == REC_CLOSE ? 440 : 550, 160);
}

static void begin(void)
{
    if (!record_start()) {
        sound_beep(300, 300);
        ui_home();
        return;
    }
    page = RUNNING;
    ui_keep_awake(true);
    record_get(&st);
    draw_running();
    beep(st.kind);
}

static void enter(void)
{
    record_get(&st);
    if (st.on) { // drawn again, as after an alarm
        page = RUNNING;
        draw_running();
    } else if (start_now) {
        start_now = false;
        begin();
    } else {
        page = FIRST;
        draw_first();
    }
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (page == FIRST || now - tick_at < 100000) {
        return;
    }
    tick_at = now;
    if (page == DONE) { // the recording is on its way to the Worker
        record_get(&st);
        if (st.samples >= 50 && st.upload != drawn_upload) {
            draw_upload();
        }
        return;
    }
    const bool changed = record_tick(&st);
    if (!st.on) {
        page = DONE;
        ui_keep_awake(false);
        sound_beep(660, 120);
        sound_beep(880, 300);
        draw_done();
    } else if (changed) {
        draw_running();
        beep(st.kind);
    } else if (st.left_s != drawn_left) {
        draw_left();
    }
}

static void touch(ui_event_t e, int x, int y)
{
    if (e != UI_TAP) {
        return;
    }
    sound_click();
    if (page == FIRST && ui_hit(x, y, 20, 168, 132, 52)) {
        begin();
    } else if (page == RUNNING) {
        record_stop();
        record_get(&st);
        page = DONE;
        ui_keep_awake(false);
        draw_done();
    } else if (page == DONE || ui_hit(x, y, 168, 168, 132, 52)) {
        ui_home();
    }
}

static void leave(void)
{
    record_stop(); // an alarm or a command took the screen
    ui_keep_awake(false);
}

const app_t app_record = {
    .name = "record", .full = true, .enter = enter, .tick = tick, .touch = touch, .leave = leave};
