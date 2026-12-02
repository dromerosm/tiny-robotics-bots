// Talk: a spoken conversation, as StackChan's 12-talk: GPT-Live (gpt-live-1.1)
// through our Worker (workers/talk-key), which hands searches to gpt-6-luna.
// Tap to start a talk, tap again to end it (it also ends after 5 minutes).
//
// The face: grey eyes when there is no talk, pale blue while it connects,
// blue once it listens; the mouth opens with the loudness of the voice. While
// the app is open the audio and the echo canceller run (talk.c), the CPU stays
// at full speed and the screen stays on. Leaving ends the talk and gives the
// speaker back to the other apps.
#include <math.h>
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "gfx.h"
#include "settings.h"
#include "sound.h"
#include "talk.h"
#include "tr_board.h"
#include "ui.h"

static const char *TAG = "talkapp";
static esp_pm_lock_handle_t fast, awake;
static int64_t drawn_at, blink_at;
static int last_mouth = -1, last_eyes = -1;
static bool blinking, last_blink, ready, last_drawn_blink;
static int last_drawn_eyes = -1, last_drawn_mouth = -1;

#define FACE_Y  (UI_HEADER_H + 4)
#define FACE_H  (GFX_H - FACE_Y - 30)
#define EYE_Y   (FACE_Y + 52)
#define EYE_DX  64
#define EYE_R   20
#define MOUTH_Y (FACE_Y + 116)

static uint16_t eye_color(int s)
{
    return s == 2 ? C_BLUE : s == 1 ? C_PALE : C_INK2;
}

// The eyes (all the face area). Only when the state changes or it blinks.
static void draw_eyes(int eyes, bool closed)
{
    gfx_rect(0, FACE_Y, GFX_W, MOUTH_Y - 24 - FACE_Y, C_BG);
    for (int side = -1; side <= 1; side += 2) {
        const int cx = GFX_W / 2 + side * EYE_DX;
        if (closed) {
            gfx_rect(cx - EYE_R, EYE_Y - 3, 2 * EYE_R, 6, eye_color(eyes));
        } else {
            gfx_circle(cx, EYE_Y, EYE_R, eye_color(eyes));
        }
    }
    gfx_flush(FACE_Y, MOUTH_Y - 24 - FACE_Y);
}

// The mouth: a line when quiet, opening up to 40 pixels with the voice. Only
// its strip of 48 rows goes to the screen: drawing the whole face 15 times a
// second took enough PSRAM time that the echo canceller fell behind
// (50 overruns in 31 s of talk).
static void draw_mouth(int mouth)
{
    gfx_rect(0, MOUTH_Y - 24, GFX_W, 48, C_BG);
    const int h = 4 + mouth;
    gfx_rect(GFX_W / 2 - 34, MOUTH_Y - h / 2, 68, h, C_INK);
    gfx_flush(MOUTH_Y - 24, 48);
}

static void draw_face(int eyes, int mouth, bool closed)
{
    draw_eyes(eyes, closed);
    draw_mouth(mouth);
}

static void draw_status(const char *text)
{
    gfx_rect(0, GFX_H - 30, GFX_W, 30, C_BG);
    gfx_text_center(GFX_W / 2, GFX_H - 24, 2, C_INK2, -1, text);
    gfx_flush(GFX_H - 30, 30);
}

static int eyes_now(void)
{
    return talk_live() ? 2 : talk_active() ? 1 : 0;
}

static void enter(void)
{
    if (!fast) {
        esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "talk", &fast);
        esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "talk", &awake);
    }
    // Full speed while the app is open, also in low power mode: the lock
    // below only asks for the configured maximum, which low power sets to 80
    // MHz, and the echo canceller fell behind there.
    const esp_pm_config_t full = {
        .max_freq_mhz = 240, .min_freq_mhz = 240, .light_sleep_enable = false};
    esp_pm_configure(&full);
    if (fast) {
        esp_pm_lock_acquire(fast); // the echo canceller needs the full CPU
    }
    // No Wi-Fi power save: in modem sleep the radio waits for the router's
    // next beacon, which adds delay to every message of the robot's voice.
    esp_wifi_set_ps(WIFI_PS_NONE);
    if (awake) {
        esp_pm_lock_acquire(awake);
    }
    ui_keep_awake(true);
    gfx_fill(C_BG);
    ui_header("Talk");
    gfx_flush_all();
    draw_status("Starting audio...");
    sound_hold(true); // from now on the talk owns the speaker
    ready = talk_start() == ESP_OK;
    if (ready) {
        talk_resume();
        // The Status volume plus 15 points (7.5 dB, one point is 0.5 dB), not
        // 12-talk's fixed 60: at the Status volume the voice was too quiet.
        tr_audio_volume(settings.volume + 15 > 100 ? 100 : settings.volume + 15);
        // Microphones at 24 dB, not 30: on the Lite the speaker is close to
        // them, and at 30 dB they clipped, so the canceller removed only 20 to
        // 31 dB of echo. At 24 dB it removed 47 to 53 (sweep on 2026-11-30).
        tr_audio_gain(24.0f);
    } else {
        ESP_LOGW(TAG, "talk_start failed");
    }
    last_eyes = last_mouth = last_drawn_eyes = last_drawn_mouth = -1;
    blink_at = esp_timer_get_time() + 3000000;
    draw_face(0, 0, false);
    draw_status(ready ? "Tap to talk" : "No audio");
}

static void leave(void)
{
    talk_suspend(); // ends the talk, pauses the audio
    sound_hold(false);
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM); // the default again
    settings_apply_power();             // the user's speed setting again
    ui_keep_awake(false);
    if (fast) {
        esp_pm_lock_release(fast);
    }
    if (awake) {
        esp_pm_lock_release(awake);
    }
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (now - drawn_at < 100000) { // 10 frames a second
        return;
    }
    drawn_at = now;
    // Blink: eyes shut for 150 ms every 3 to 6 s.
    if (!blinking && now > blink_at) {
        blinking = true;
        blink_at = now + 150000;
    } else if (blinking && now > blink_at) {
        blinking = false;
        blink_at = now + 3000000 + (esp_random() % 3000000);
    }
    const int eyes = eyes_now();
    const int mouth = (int)lroundf(fminf(1.0f, talk_level() * 3.0f) * 40.0f);
    if (eyes != last_eyes || mouth != last_mouth || blinking != last_blink) {
        const bool status = eyes != last_eyes;
        last_eyes = eyes;
        last_mouth = mouth;
        last_blink = blinking;
        if (eyes != last_drawn_eyes || blinking != last_drawn_blink) {
            draw_eyes(eyes, blinking);
            last_drawn_eyes = eyes;
            last_drawn_blink = blinking;
        }
        if (mouth != last_drawn_mouth) {
            draw_mouth(mouth);
            last_drawn_mouth = mouth;
        }
        if (status) {
            draw_status(eyes == 2   ? "Listening. Tap to end"
                        : eyes == 1 ? "Connecting..."
                                    : "Tap to talk");
        }
    }
}

static void touch(ui_event_t e, int x, int y)
{
    if (e != UI_TAP || !ready) {
        return;
    }
    if (talk_active()) {
        talk_close();
        draw_status("Ending...");
    } else {
        talk_open();
        draw_status(talk_active()     ? "Connecting..."
                    : talk_error()[0] ? "Not enough memory"
                                      : "Tap to talk");
    }
}

const app_t app_talk = {
    .name = "talk", .enter = enter, .tick = tick, .touch = touch, .leave = leave};
