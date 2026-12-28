// The alarm: a timer ended. The ui task opens it by itself, with the screen
// on or off. It beeps for two minutes or until a tap; the tap also frees the
// timer. With no tap the screen stays red until the board goes to sleep.
#include <stdio.h>
#include "esp_timer.h"
#include "gfx.h"
#include "sound.h"
#include "timers.h"
#include "ui.h"

#define RING_S   120
#define RING_GAP 1500000 // one group of three beeps every 1.5 s

static int64_t started_at, beep_at;

// Also called again when a second timer ends under the first alarm.
static void enter(void)
{
    int minutes = 0;
    const int n = timers_done(&minutes);
    char text[24];
    gfx_fill(C_RED);
    gfx_text_center(GFX_W / 2, 44, 6, C_WHITE, -1, "TIME IS UP");
    if (n > 1) {
        snprintf(text, sizeof(text), "%d timers", n);
    } else {
        snprintf(text, sizeof(text), "%d min", minutes);
    }
    gfx_text_center(GFX_W / 2, 112, 4, C_WHITE, -1, text);
    gfx_text_center(GFX_W / 2, 188, 2, C_WHITE, -1, "Tap to stop");
    gfx_flush_all();
    started_at = esp_timer_get_time();
    beep_at = 0;
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (now - started_at < RING_S * 1000000LL && now - beep_at > RING_GAP) {
        beep_at = now;
        sound_alarm();
    }
}

static void touch(ui_event_t e, int x, int y)
{
    timers_ack();
    sound_click();
    ui_home();
}

const app_t app_alarm = {
    .name = "alarm", .full = true, .enter = enter, .tick = tick, .touch = touch};
