// ui: the touch loop and the board's sleep. One task reads the touch chip
// every 20 ms, turns presses into taps and swipes, calls the open app, moves
// the timers on, and decides when the board sleeps and what wakes it.
#include "ui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "fridge.h"
#include "gfx.h"
#include "img_converters.h"
#include "net.h"
#include "record.h"
#include "sensors.h"
#include "settings.h"
#include "sound.h"
#include "status.h"
#include "timers.h"
#include "tr_board.h"
#include "tr_ota.h"

static const char *TAG = "ui";
// The cards, in the order of CARD_REST ... CARD_PHOTOS.
static const app_t *const cards[CARD_COUNT] = {&app_rest, &app_weather, &app_transit, &app_home,
                                               &app_photos};
static const app_t *open_app = &app_rest;
static const app_t *volatile next_app; // set by ui_open, taken by the ui task
static volatile bool keep_awake;
static volatile int64_t touched_at; // last touch, or when keep_awake ended

// Touches sent over the network (POST /ui), for tests: a press at (x, y)
// and a release at (x2, y2). With `ms` the finger moves from one to the
// other in that time, at an even speed, and rests at the end for a moment.
// Without it, it is down for FAKE_MS and jumps half way.
typedef struct {
    int x, y, x2, y2, ms;
} fake_t;
#define UPLOAD_WIFI_S 900 // Wi-Fi stays on this long for a recording, screen off, on battery
#define FAKE_MS       120
#define FAKE_REST_MS  60
static QueueHandle_t fakes;
static fake_t fake;
static int64_t fake_at; // when the fake touch went down, 0 with none

// ---- sleep: what the board knows while the screen is off ----

// A hand wakes the board when the proximity reading is this much above what
// it read with nothing in front. Not tuned on a fridge yet: GET /kitchen
// shows the readings, and POST /kitchen?prox=N changes it until a restart.
#define PROX_WAKE 40

static volatile bool screen_on = true;
static volatile bool sleep_now, wake_now; // asked over the network
static volatile int sleep_after_s = UI_SLEEP_AFTER_S;
static volatile int prox_wake = PROX_WAKE;
static volatile int prox_now = -1, prox_base = -1; // the reading, and with nothing in front
static volatile float lux_now = -1;
static const char *volatile wake_why = "boot";
static int near_reads;   // readings in a row above the limit
static float lux_old[2]; // the light 1 s and 2 s ago, -1 when not known
static int64_t lux_at;

// ---- power: what runs on battery ----
//
// With USB power the board keeps Wi-Fi connected while it sleeps, so the
// page and updates work, and the gyroscope watches the door. On battery,
// asleep, Wi-Fi goes off (it comes back with the screen), and awake or
// asleep the door is watched by the accelerometer alone. POST /kitchen?deep=N
// makes it behave as on battery for N seconds, for tests with the cable in.
static volatile bool on_battery; // no USB power, or the test above
static volatile bool radio_off;
static volatile int64_t deep_until; // the test's end (esp_timer), 0 for none
static volatile int radio_off_s;    // seconds with Wi-Fi off since boot
static int64_t radio_off_at;

// ---- the body: light, motion and battery ----

static int bright_now = 50; // what auto-brightness has set
static bool low_battery;    // under 10 % with no USB: saving power
static float last_g[3];     // the last accel reading
static bool have_g;

// Auto-brightness: 10 % in the dark to 100 % in daylight, on a log scale
// (1 lux 17 %, 10 lux 36 %, 100 lux 60 %, 1000 lux 85 %).
static int brightness_for(float lux)
{
    const int b = (int)lroundf(10.0f + 25.0f * log10f(lux + 1.0f));
    return b < 10 ? 10 : b > 100 ? 100 : b;
}

static void apply_brightness(void)
{
    int b = settings.brightness ? settings.brightness : bright_now;
    if (low_battery && b > 30) {
        b = 30;
    }
    tr_lcd_brightness(b);
}

// One accel reading: true if the board moved since the last one.
static bool moved(void)
{
    float g[3];
    if (!sensors_accel(g)) {
        return false;
    }
    const float d = fabsf(g[0] - last_g[0]) + fabsf(g[1] - last_g[1]) + fabsf(g[2] - last_g[2]);
    const bool m = have_g && d > 0.15f;
    for (int i = 0; i < 3; i++) {
        last_g[i] = g[i];
    }
    have_g = true;
    return m;
}

// Asleep, every 100 ms: true when something has been near for two readings.
static bool near(void)
{
    const int p = sensors_proximity();
    prox_now = p;
    near_reads = p >= 0 && prox_base >= 0 && p > prox_base + prox_wake ? near_reads + 1 : 0;
    return near_reads >= 2;
}

// Asleep, once a second: true when the light is much stronger than 2 s ago,
// as when somebody turns the kitchen light on. Dawn is too slow to count.
static bool light_up(int64_t now)
{
    if (now - lux_at < 1000000) {
        return false;
    }
    lux_at = now;
    const float lux = sensors_lux();
    lux_now = lux;
    if (lux < 0) {
        return false;
    }
    const float old = lux_old[1];
    lux_old[1] = lux_old[0];
    lux_old[0] = lux;
    return old >= 0 && lux > 2.5f * old + 8.0f;
}

// Wi-Fi off or on again. tr_ota owns the station, so it is asked to let go
// first; it says no while a new app is on trial, and then Wi-Fi stays on.
static void radio(bool on)
{
    if (on != radio_off) {
        return;
    }
    if (on) {
        esp_wifi_start();
        tr_ota_wifi_resume();
        radio_off_s += (int)((esp_timer_get_time() - radio_off_at) / 1000000);
        radio_off = false;
        ESP_LOGI(TAG, "Wi-Fi on");
    } else if (tr_ota_wifi_pause(3000) == ESP_OK) {
        esp_wifi_stop();
        radio_off_at = esp_timer_get_time();
        radio_off = true;
        ESP_LOGI(TAG, "Wi-Fi off");
    }
}

// Every 5 s, awake or asleep: is the board on battery? The door detector
// follows it, and so does Wi-Fi while the screen is off.
static void power_check(int64_t now, const status_t *s)
{
    if (deep_until && now >= deep_until) {
        deep_until = 0;
    }
    const bool battery = (s->battery && !s->usb) || deep_until;
    if (battery != on_battery) {
        on_battery = battery;
        ESP_LOGI(TAG, "power: %s", battery ? "battery" : "USB");
        fridge_use_gyro(!battery);
    }
    // A recording that still has to go to the Worker keeps Wi-Fi on with the
    // screen off, for UPLOAD_WIFI_S at most. record.c gives up after a few
    // tries, but it only counts the tries that reach the network: with the
    // access point down none does, and the battery must not pay for that.
    static int64_t sending_since;
    record_state_t rec;
    record_get(&rec);
    const bool sending = rec.upload == REC_UP_WAITING || rec.upload == REC_UP_SENDING;
    if (!sending || screen_on || !battery) {
        sending_since = 0;
    } else if (!sending_since) {
        sending_since = now;
    }
    const bool wait = sending_since && now - sending_since < UPLOAD_WIFI_S * 1000000LL;
    radio(screen_on || !battery || wait);
}

// Every second with the screen on: the light; every 5 s: the battery.
static void body_slow(int64_t now)
{
    static int64_t light_at, battery_at;
    if (now - light_at > 1000000) {
        light_at = now;
        const float lux = sensors_lux();
        lux_now = lux;
        prox_now = sensors_proximity();
        if (lux >= 0 && settings.brightness == 0) {
            const int target = brightness_for(lux);
            const int step = target - bright_now;
            bright_now += step > 10 ? 10 : step < -10 ? -10 : step; // no jumps
            apply_brightness();
        }
    }
    if (now - battery_at > 5000000) {
        battery_at = now;
        status_t s;
        status_get(&s, false);
        power_check(now, &s);
        const bool low = s.battery && !s.usb && s.percent < 10;
        if (low != low_battery) {
            low_battery = low;
            ESP_LOGI(TAG, "battery %d%%: %s", s.percent, low ? "saving power" : "normal");
            if (low) {
                settings_low_power(true);
            } else {
                settings_apply_power();
            }
            apply_brightness(); // 30 % or less while it is low
        }
    }
}

// ---- for the apps ----

void ui_open(const app_t *app)
{
    next_app = app;
}

void ui_home(void)
{
    next_app = &app_rest;
}

void ui_keep_awake(bool on)
{
    keep_awake = on;
    touched_at = esp_timer_get_time(); // the wait starts again when it ends
}

int64_t ui_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// Where a card is among the cards; 0 (the rest screen) for other apps.
static int card_index(const app_t *app)
{
    for (int i = 0; i < CARD_COUNT; i++) {
        if (cards[i] == app) {
            return i;
        }
    }
    return 0;
}

static void show(const app_t *app)
{
    if (open_app->leave) {
        open_app->leave();
    }
    open_app = app;
    ESP_LOGI(TAG, "open %s", app->name);
    app->enter();
}

// ---- sleep and wake ----

static void go_to_sleep(const char *why)
{
    ESP_LOGI(TAG, "sleep: %s", why);
    timers_ack(); // an alarm nobody answered ends here
    if (open_app != &app_rest) {
        show(&app_rest); // it wakes on the rest screen
    }
    tr_lcd_power(false);
    screen_on = false;
    net_awake(false); // nothing is asked while nobody looks
    // What the proximity sensor reads with nothing in front, here and now: a
    // hand must come nearer than this to wake the board.
    int sum = 0, n = 0;
    for (int i = 0; i < 4; i++) {
        const int p = sensors_proximity();
        if (p >= 0) {
            sum += p;
            n++;
        }
        vTaskDelay(pdMS_TO_TICKS(60));
    }
    prox_base = n ? sum / n : -1;
    near_reads = 0;
    lux_old[0] = lux_old[1] = -1;
}

static void wake_up(const char *why)
{
    ESP_LOGI(TAG, "wake: %s", why);
    wake_why = why;
    const float lux = sensors_lux();
    if (lux >= 0) {
        bright_now = brightness_for(lux); // the room may have changed
    }
    tr_lcd_power(true);
    apply_brightness();
    screen_on = true;
    radio(true);
    net_awake(true);
    touched_at = esp_timer_get_time();
    open_app->enter(); // the clock moved on while it slept
}

// ---- the touch loop ----

static void ui_task(void *arg)
{
    // skip: a touch that must do nothing, until the finger goes up. The touch
    // that woke the screen, and one that was down when a screen took over.
    bool down = false, skip = false;
    int x0 = 0, y0 = 0, x = 0, y = 0;
    touched_at = esp_timer_get_time();
    net_awake(true);
    open_app->enter();
    for (;;) {
        int tx, ty;
        bool now = tr_touch_read(&tx, &ty);
        const int64_t t = esp_timer_get_time();
        if (!now && !fake_at && fakes && xQueueReceive(fakes, &fake, 0) == pdTRUE) {
            fake_at = t;
        }
        if (!now && fake_at) {
            const int ms = (int)((t - fake_at) / 1000);
            const int move_ms = fake.ms ? fake.ms : FAKE_MS / 2;
            if (ms >= move_ms + FAKE_REST_MS) {
                fake_at = 0; // the finger goes up
            } else {
                // A jump half way, or an even move; then a rest at the end.
                const int part = !fake.ms ? 0 : ms < move_ms ? ms : move_ms;
                const bool there = ms >= move_ms;
                now = true;
                tx = there ? fake.x2 : fake.x + (fake.x2 - fake.x) * part / move_ms;
                ty = there ? fake.y2 : fake.y + (fake.y2 - fake.y) * part / move_ms;
            }
        }
        if (now) {
            touched_at = t;
            // The chip gives 12 bits: the apps trust a touch to be on the screen.
            tx = tx < 0 ? 0 : tx >= GFX_W ? GFX_W - 1 : tx;
            ty = ty < 0 ? 0 : ty >= GFX_H ? GFX_H - 1 : ty;
        }
        // A timer ended: the alarm takes the screen, asleep or not.
        if (timers_update(ui_now_ms()) > 0) {
            if (open_app != &app_alarm) {
                if (open_app->leave) {
                    open_app->leave();
                }
                open_app = &app_alarm;
            }
            if (screen_on) {
                open_app->enter();
            } else {
                wake_up("timer");
            }
            touched_at = t;
            skip = now; // a finger that was down for another screen must not stop the alarm
        }
        // The fridge door, asleep or not. Opening it is somebody in the
        // kitchen: the screen comes on. Left open for a minute: a beep, and
        // the Home card says for how long.
        const door_event_t door = fridge_tick();
        if (door == DOOR_OPENED) {
            touched_at = t;
            if (!screen_on) {
                wake_up("door");
            }
        } else if (door == DOOR_LEFT_OPEN && open_app != &app_alarm) {
            if (open_app != &app_home) {
                if (open_app->leave) {
                    open_app->leave();
                }
                open_app = &app_home;
                if (screen_on) {
                    open_app->enter();
                }
                skip = now; // nor switch a plug
            }
            if (!screen_on) {
                wake_up("door");
            }
            sound_beep(660, 400);
            touched_at = t;
        }
        if (wake_now) {
            wake_now = false;
            if (!screen_on) {
                wake_up("request");
            }
        }
        if (!screen_on) {
            const char *why = now           ? "touch"
                              : moved()     ? "moved"
                              : near()      ? "near"
                              : light_up(t) ? "light"
                                            : NULL;
            if (why) {
                wake_up(why);
                skip = now; // a waking touch does nothing else
                down = now;
            } else {
                static int64_t power_at;
                if (t - power_at > 5000000 || (deep_until && !on_battery)) {
                    power_at = t;
                    status_t s;
                    status_get(&s, false);
                    power_check(t, &s);
                }
                vTaskDelay(pdMS_TO_TICKS(100)); // nothing to show: look less often
            }
            continue;
        }
        if (skip) { // wait for the finger to go up
            skip = now;
            down = now;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (now) {
            if (!down) { // finger down
                x0 = tx;
                y0 = ty;
            }
            x = tx;
            y = ty;
            if (open_app->drag) {
                open_app->drag(x - x0, y - y0);
            }
        } else if (down) { // finger up: a tap or a swipe
            const int dx = x - x0, dy = y - y0;
            const bool side = abs(dx) > 60 && abs(dx) > 2 * abs(dy);
            const bool up_down = abs(dy) > 60 && abs(dy) > 2 * abs(dx);
            const bool tap = !side && !up_down;
            if (open_app->card && (side || (tap && y0 >= UI_CARD_BOTTOM + 2))) {
                // From card to card: a swipe to the side, or a tap on the dots.
                const int step = side ? (dx < 0 ? 1 : -1) : x0 < GFX_W / 2 ? -1 : 1;
                sound_click();
                show(cards[(card_index(open_app) + step + CARD_COUNT) % CARD_COUNT]);
            } else if (!open_app->full && tap && x0 < 64 && y0 < UI_HEADER_H) {
                sound_click();
                show(&app_rest);
            } else if (open_app->touch) {
                open_app->touch(side      ? (dx < 0 ? UI_SWIPE_LEFT : UI_SWIPE_RIGHT)
                                : up_down ? (dy < 0 ? UI_SWIPE_UP : UI_SWIPE_DOWN)
                                          : UI_TAP,
                                x0, y0);
            }
        }
        down = now;
        // The body, every 100 ms: a move counts as a touch (the fridge door
        // was opened, or the board is in a hand).
        static int64_t motion_at;
        if (t - motion_at > 100000) {
            motion_at = t;
            if (moved()) {
                touched_at = t;
            }
            body_slow(t);
        }
        // A running timer keeps the board awake, and the wait for sleep
        // starts when the last one is over.
        int slots[TIMERS_MAX];
        if (timers_running(slots) > 0) {
            touched_at = t;
        }
        const bool idle = !down && !keep_awake && t - touched_at > sleep_after_s * 1000000LL;
        if (sleep_now || idle) {
            go_to_sleep(sleep_now ? "asked" : "nobody here");
            sleep_now = false;
            continue;
        }
        const app_t *next = next_app;
        if (next) {
            next_app = NULL;
            if (next != open_app) {
                show(next);
            }
        }
        if (open_app->tick) {
            open_app->tick();
        }
        // A pass that took this long sent a whole picture to the screen: the
        // next one is late already, and the task rested while the picture
        // went out.
        const bool late = esp_timer_get_time() - t >= 20000;
        vTaskDelay(late ? 0 : pdMS_TO_TICKS(20));
    }
}

// ---- over the network ----

// POST /ui?tap=160,120 or ?swipe=left|right|up|down (token): a touch, as a finger.
// POST /ui?drag=250,120,70,120,600 (token): a finger that moves from the first
// point to the second in 600 ms (100 to 5000), and then goes up.
// POST /ui?card=weather (rest, weather, transit, home, photos): open a card.
static esp_err_t ui_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char q[56], v[32];
    fake_t f = {0};
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) {
        q[0] = 0;
    }
    if (httpd_query_key_value(q, "tap", v, sizeof(v)) == ESP_OK &&
        sscanf(v, "%d,%d", &f.x, &f.y) == 2) {
        f.x2 = f.x;
        f.y2 = f.y;
    } else if (httpd_query_key_value(q, "drag", v, sizeof(v)) == ESP_OK &&
               sscanf(v, "%d,%d,%d,%d,%d", &f.x, &f.y, &f.x2, &f.y2, &f.ms) == 5 && f.ms >= 100 &&
               f.ms <= 5000) {
        // as asked
    } else if (httpd_query_key_value(q, "swipe", v, sizeof(v)) == ESP_OK) {
        const bool left = v[0] == 'l', up = v[0] == 'u';
        f = up || v[0] == 'd' ? (fake_t){160, up ? 190 : 60, 160, up ? 60 : 190, 0}
                              : (fake_t){left ? 250 : 70, 140, left ? 70 : 250, 140, 0};
    } else if (httpd_query_key_value(q, "card", v, sizeof(v)) == ESP_OK) {
        for (int i = 0; i < CARD_COUNT; i++) {
            if (!strcmp(v, cards[i]->name)) {
                next_app = cards[i];
                httpd_resp_set_type(req, "text/plain");
                return httpd_resp_sendstr(req, "ok\n");
            }
        }
        tr_ota_send_error(req, "400 Bad Request", "card=rest|weather|transit|home|photos\n");
        return ESP_OK;
    } else {
        tr_ota_send_error(req, "400 Bad Request",
                          "tap=x,y, swipe=left|right|up|down, drag=x,y,x2,y2,ms or card=name\n");
        return ESP_OK;
    }
    // The apps trust a touch to be on the screen.
    if (f.x < 0 || f.x >= GFX_W || f.y < 0 || f.y >= GFX_H || f.x2 < 0 || f.x2 >= GFX_W ||
        f.y2 < 0 || f.y2 >= GFX_H) {
        tr_ota_send_error(req, "400 Bad Request", "x from 0 to 319, y from 0 to 239\n");
        return ESP_OK;
    }
    xQueueSend(fakes, &f, 0);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "ok\n");
}

// GET /screen.jpg (token): what the apps last drew.
static esp_err_t screen_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK; // it has sent the 403 answer
    }
    uint8_t *jpg = NULL;
    size_t len = 0;
    if (!fmt2jpg((uint8_t *)gfx, GFX_W * GFX_H * 2, GFX_W, GFX_H, PIXFORMAT_RGB565, 85, &jpg,
                 &len)) {
        tr_ota_send_error(req, "500 Internal Server Error", "JPEG failed\n");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t err = httpd_resp_send(req, (const char *)jpg, len);
    free(jpg);
    return err;
}

// GET /kitchen: asleep or awake and why, the open app, the sensors that wake
// the board, the timers, the fridge door, and how fresh each kind of data
// from the network is. Only what the tasks last read: this handler touches
// no sensor and asks nothing.
static esp_err_t kitchen_get(httpd_req_t *req)
{
    // The door, the light and the last touch say when somebody is home.
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    static const char *const states[] = {"free", "running", "done"};
    static char text[1600]; // the server answers one request at a time
    const int64_t t = esp_timer_get_time();
    int at = snprintf(
        text, sizeof(text),
        "{\"screen\":\"%s\",\"app\":\"%s\",\"wake\":\"%s\",\"idle_s\":%d,\"sleep_after_s\":%d,"
        "\"proximity\":%d,\"prox_base\":%d,\"prox_wake\":%d,\"lux\":%.1f,"
        "\"brightness\":%d,\"timers\":[",
        screen_on ? "on" : "off", open_app->name, wake_why, (int)((t - touched_at) / 1000000),
        sleep_after_s, prox_now, prox_base, prox_wake, (double)lux_now,
        settings.brightness ? settings.brightness : bright_now);
    for (int i = 0; i < TIMERS_MAX && at < (int)sizeof(text); i++) {
        const cook_timer_t *k = timers_get(i);
        at += snprintf(text + at, sizeof(text) - at,
                       "%s{\"minutes\":%d,\"state\":\"%s\",\"left_s\":%d}", i ? "," : "",
                       k->minutes, states[k->state], timers_left_s(i, t / 1000));
    }
    fridge_t fr;
    fridge_get(&fr);
    record_state_t rec;
    record_get(&rec);
    static const char *const sent[] = {"none", "waiting", "sending", "saved", "failed"};
    if (at < (int)sizeof(text)) {
        at +=
            snprintf(text + at, sizeof(text) - at,
                     "],\"door\":{\"sensor\":%s,\"upright\":%s,\"open\":%s,\"angle\":%.1f,"
                     "\"open_s\":%d,\"count\":%d,\"last_s\":%d,\"longest_s\":%d,"
                     "\"by\":\"%s\",\"hz\":%.1f,\"lost\":%d,\"same\":%d,\"score\":%.2f},"
                     "\"power\":{\"battery\":%s,\"wifi\":%s,\"wifi_off_s\":%d},"
                     "\"record\":{\"on\":%s,\"samples\":%d,\"upload\":\"%s\",\"why\":\"%s\"},"
                     "\"net\":{\"demo\":%s",
                     fr.sensor ? "true" : "false", fr.upright ? "true" : "false",
                     fr.open ? "true" : "false", (double)fr.angle, fr.open_s, fr.count, fr.last_s,
                     fr.longest_s, fr.gyro ? "gyro" : "model", (double)fr.hz, fr.lost, fr.same,
                     (double)fr.score, on_battery ? "true" : "false", radio_off ? "false" : "true",
                     radio_off_s + (radio_off ? (int)((t - radio_off_at) / 1000000) : 0),
                     rec.on ? "true" : "false", rec.samples, sent[rec.upload], rec.why,
                     net_demo() ? "true" : "false");
    }
    static const char *const kinds[NET_KINDS] = {"weather", "transit", "photos", "plugs"};
    for (int i = 0; i < NET_KINDS && at < (int)sizeof(text); i++) {
        net_info_t n;
        net_info((net_kind_t)i, &n);
        at += snprintf(text + at, sizeof(text) - at,
                       ",\"%s\":{\"set_up\":%s,\"version\":%u,\"age_s\":%d,\"failed\":%s,"
                       "\"error\":\"%s\"}",
                       kinds[i], n.set_up ? "true" : "false", n.version, n.age_s,
                       n.failed ? "true" : "false", n.error);
    }
    if (at < (int)sizeof(text)) {
        at += snprintf(text + at, sizeof(text) - at, ",\"photos_n\":%d}}\n", net_photo_count());
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, text, at < (int)sizeof(text) ? at : (int)sizeof(text) - 1);
}

// POST /kitchen (token), for tests and tuning, until a restart:
//   ?sleep=1   sleep now          ?wake=1   wake now
//   ?after=N   seconds with no touch before it sleeps (10 to 86400)
//   ?prox=N    how far above its rest reading the proximity sensor wakes it
//   ?deep=N    sleep now and behave as on battery for N seconds (10 to 900):
//              Wi-Fi off, so the board cannot be reached until they are over
static esp_err_t kitchen_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char q[48], v[12];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) {
        q[0] = 0;
    }
    bool done = false;
    if (httpd_query_key_value(q, "sleep", v, sizeof(v)) == ESP_OK && v[0] == '1') {
        sleep_now = done = true;
    }
    if (httpd_query_key_value(q, "wake", v, sizeof(v)) == ESP_OK && v[0] == '1') {
        wake_now = done = true;
    }
    if (httpd_query_key_value(q, "after", v, sizeof(v)) == ESP_OK) {
        const int n = atoi(v);
        if (n >= 10 && n <= 86400) {
            sleep_after_s = n;
            done = true;
        }
    }
    if (httpd_query_key_value(q, "prox", v, sizeof(v)) == ESP_OK) {
        const int n = atoi(v);
        if (n >= 5 && n <= 2000) {
            prox_wake = n;
            done = true;
        }
    }
    if (httpd_query_key_value(q, "deep", v, sizeof(v)) == ESP_OK) {
        const int n = atoi(v);
        if (n >= 10 && n <= 900) {
            deep_until = esp_timer_get_time() + n * 1000000LL;
            sleep_now = done = true;
        }
    }
    if (httpd_query_key_value(q, "door", v, sizeof(v)) == ESP_OK) {
        if (!strcmp(v, "open") || !strcmp(v, "close")) {
            fridge_test(v[0] == 'o');
            done = true;
        }
    }
    if (!done) {
        tr_ota_send_error(req, "400 Bad Request",
                          "sleep=1, wake=1, after=10..86400, prox=5..2000, deep=10..900 or "
                          "door=open|close\n");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "ok\n");
}

esp_err_t ui_start(void)
{
    fakes = xQueueCreate(4, sizeof(fake_t));
    static const httpd_uri_t uris[] = {
        {.uri = "/ui", .method = HTTP_POST, .handler = ui_post},
        {.uri = "/screen.jpg", .method = HTTP_GET, .handler = screen_get},
        {.uri = "/kitchen", .method = HTTP_GET, .handler = kitchen_get},
        {.uri = "/kitchen", .method = HTTP_POST, .handler = kitchen_post},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        tr_ota_add_uri(&uris[i]);
    }
    esp_err_t err = gfx_init();
    if (err == ESP_OK) {
        err = tr_lcd_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no screen: %s", esp_err_to_name(err));
        return err;
    }
    const float lux = sensors_lux();
    bright_now = lux >= 0 ? brightness_for(lux) : 50;
    apply_brightness();
    // Its stack in internal RAM: the apps save settings to NVS from this
    // task, and a flash write turns the cache (and with it PSRAM) off. With
    // the stack in PSRAM, Status crashed on the first + or - (03-apps).
    return xTaskCreate(ui_task, "ui", 6144, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
