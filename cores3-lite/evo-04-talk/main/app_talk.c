// Talk: a spoken conversation with GPT-Live (gpt-live-1.1) through our Worker
// (workers/talk-key), which hands searches and notes to gpt-6-luna. Tap to
// start, tap again to end (it also ends after 5 minutes). The voice is the
// one chosen in Settings.
//
// The avatar fills the screen (skin.c: our helmet, or a private skin). It
// only redraws its eyes and its mouth, each in its own small rect, so the
// echo canceller keeps the PSRAM time it needs (in 03-apps, drawing the whole
// face 15 times a second made it fall behind).
//
// Gestures, from what the talk is doing:
// - no talk: dim eyes that blink now and then;
// - connecting: the eyes wake up, half open, pulsing;
// - listening: open eyes, glancing left or right every few seconds;
// - you speak: the eyes stay on you, no glances;
// - gpt-6-luna is on a task: the eyes look up and around, as thinking;
// - it takes a picture (the look tool): a narrow, close look;
// - it speaks: the mouth follows the voice, and now and then a smile
//   (squint) at a pause;
// - blinks all the time: half, closed, half.
#include <math.h>
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "gfx.h"
#include "settings.h"
#include "skin.h"
#include "sound.h"
#include "talk.h"
#include "tr_board.h"
#include "ui.h"
#include "voices.h"

static const char *TAG = "talkapp";
static esp_pm_lock_handle_t fast, awake;
static bool ready;
static int64_t eyes_at, mouth_at;
static int drawn_eyes = -1, drawn_mouth = -1, drawn_gen = -1, drawn_mode = -1;

// The status line at the bottom (y >= 214) and the back arrow at the top left:
// skins keep both places free.
#define STATUS_Y 214

typedef enum { M_IDLE, M_CONNECTING, M_LIVE } talk_mode_t;

static talk_mode_t mode_now(void)
{
    return talk_live() ? M_LIVE : talk_active() ? M_CONNECTING : M_IDLE;
}

static void status(const char *text)
{
    // The base's own rows first, so the text sits on the skin's background.
    skin_draw_base_rows(STATUS_Y, GFX_H - STATUS_Y);
    gfx_text_center(GFX_W / 2, STATUS_Y + 6, 2, C_PALE, -1, text);
    gfx_flush(STATUS_Y, GFX_H - STATUS_Y);
}

static void back_arrow(void)
{
    gfx_line(30, 16, 18, 28, 5, C_PALE);
    gfx_line(18, 28, 30, 40, 5, C_PALE);
}

static void draw_all(void)
{
    skin_draw_base();
    back_arrow();
    gfx_flush_all();
    drawn_eyes = drawn_mouth = -1;
    drawn_gen = skin_generation();
}

// ---- the eyes ----

static int64_t blink_at, glance_at, glance_end, smile_end;
static int blink_step; // 0 none, then 1 half, 2 closed, 3 half
static eyes_t glance = EYES_OPEN;

static eyes_t eyes_for(talk_mode_t m, int64_t now)
{
    // Blinks, in every mode: half, closed, half (100 ms each).
    if (blink_step == 0 && now > blink_at) {
        blink_step = 1;
    }
    if (blink_step) {
        const eyes_t e = blink_step == 2 ? EYES_CLOSED : EYES_HALF;
        if (++blink_step > 3) {
            blink_step = 0;
            blink_at = now + 2500000 + esp_random() % 4000000; // every 2.5 to 6.5 s
        }
        return m == M_IDLE && e == EYES_HALF ? EYES_DIM : e;
    }
    if (m == M_IDLE) {
        return EYES_DIM;
    }
    if (m == M_CONNECTING) {
        return (now / 400000) % 2 ? EYES_HALF : EYES_DIM; // waking up
    }
    if (talk_looking()) {
        return EYES_SQUINT; // a close look while the camera works
    }
    if (talk_thinking()) {
        // Looking up and around: up, left, up, right, 0.5 s each.
        static const eyes_t look[] = {EYES_UP, EYES_LEFT, EYES_UP, EYES_RIGHT};
        return look[(now / 500000) % 4];
    }
    if (talk_hearing()) {
        glance_end = 0; // on you while you speak
        return EYES_OPEN;
    }
    if (now < smile_end) {
        return EYES_SQUINT;
    }
    if (now < glance_end) {
        return glance;
    }
    if (now > glance_at) {
        glance = esp_random() % 2 ? EYES_LEFT : EYES_RIGHT;
        glance_end = now + 600000 + esp_random() % 600000;
        glance_at = glance_end + 3000000 + esp_random() % 4000000;
    }
    return EYES_OPEN;
}

// ---- the mouth ----

// The voice's loudness, smoothed as a jaw moves: it opens at once and closes
// in about 150 ms, so it does not flicker between frames. Above that, a
// little play while it speaks, as syllables. When a long stretch of voice
// ends, now and then a smile.
static float env;
static int64_t voice_since; // when the voice started, or 0 when quiet

static int mouth_for(int64_t now)
{
    const float lv = talk_level();
    env = lv > env ? lv : env * 0.7f;
    const int top = skin_mouths() - 1;
    if (env < 0.02f) {
        if (voice_since && now - voice_since > 2000000 && esp_random() % 3 == 0) {
            smile_end = now + 600000;
        }
        voice_since = 0;
        return 0;
    }
    if (!voice_since) {
        voice_since = now;
    }
    // A loud voice is about 0.3: the square root opens it for quiet words too.
    float o = sqrtf(fminf(1.0f, env * 3.0f)) * top;
    if (o > 1.0f) {
        o += (float)((int)(esp_random() % 3) - 1) * 0.6f;
    }
    const int n = (int)lroundf(o);
    return n < 1 ? 1 : n > top ? top : n;
}

// ---- the app ----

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
        esp_pm_lock_acquire(fast);
    }
    // No Wi-Fi power save: in modem sleep the radio waits for the router's
    // next beacon, which adds delay to every message of the voice.
    esp_wifi_set_ps(WIFI_PS_NONE);
    if (awake) {
        esp_pm_lock_acquire(awake);
    }
    ui_keep_awake(true);
    draw_all();
    status("Starting audio...");
    sound_hold(true); // from now on the talk owns the speaker
    ready = talk_start() == ESP_OK;
    if (ready) {
        talk_resume();
        // The Settings volume plus 15 points (7.5 dB): at the plain volume
        // the voice was too quiet.
        tr_audio_volume(settings.volume + 15 > 100 ? 100 : settings.volume + 15);
        // Microphones at 24 dB: at 30 they clipped (the speaker is close),
        // and the canceller removed less echo (sweep on 2026-11-30).
        tr_audio_gain(24.0f);
    } else {
        ESP_LOGW(TAG, "talk_start failed");
    }
    const int64_t now = esp_timer_get_time();
    blink_at = now + 2000000;
    glance_at = now + 3000000;
    blink_step = 0;
    drawn_mode = -1;
    env = 0;
    voice_since = 0;
    if (!ready) {
        status("No audio");
    }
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
    if (skin_generation() != drawn_gen) { // a new skin came over Wi-Fi
        draw_all();
        drawn_mode = -1;
    }
    const talk_mode_t m = mode_now();
    // A picture for the look tool: say so, so the camera never works unseen.
    static bool was_looking;
    if (talk_looking() != was_looking) {
        was_looking = talk_looking();
        status(was_looking ? "Looking..." : "Listening. Tap to end");
    }
    if ((int)m != drawn_mode && ready) {
        if (m == M_LIVE && drawn_mode == M_CONNECTING) {
            smile_end = now + 700000; // a smile to say hello
        }
        drawn_mode = m;
        status(m == M_LIVE         ? "Listening. Tap to end"
               : m == M_CONNECTING ? "Connecting..."
                                   : "Tap to talk");
    }
    // The eyes, 10 times a second; only a change goes to the screen.
    if (now - eyes_at >= 100000) {
        eyes_at = now;
        const eyes_t e = eyes_for(m, now);
        if ((int)e != drawn_eyes) {
            drawn_eyes = e;
            skin_draw_eyes(e);
            const skin_rect_t r = skin_eyes_rect();
            gfx_flush_rect(r.x, r.y, r.w, r.h);
        }
    }
    // The mouth, 15 times a second.
    if (now - mouth_at >= 66000) {
        mouth_at = now;
        const int n = m == M_LIVE ? mouth_for(now) : 0;
        if (n != drawn_mouth) {
            drawn_mouth = n;
            skin_draw_mouth(n);
            const skin_rect_t r = skin_mouth_rect();
            gfx_flush_rect(r.x, r.y, r.w, r.h);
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
        status("Ending...");
    } else {
        talk_set_voice(voices[settings.voice].name);
        talk_open();
        status(talk_active()     ? "Connecting..."
               : talk_error()[0] ? "Not enough memory"
                                 : "Tap to talk");
        drawn_mode = talk_active() ? M_CONNECTING : M_IDLE;
    }
}

const app_t app_talk = {
    .name = "talk", .enter = enter, .tick = tick, .touch = touch, .leave = leave};
