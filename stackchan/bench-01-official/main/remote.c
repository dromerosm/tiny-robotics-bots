// The head follows the StickS3 remote. The stick sends its roll and pitch to
// the broadcast address over ESP-NOW (tr_remote.h): 50 times a second while
// its KEY1 is held ("live"), 5 times a second while it is up (hold still).
//
// Paired (tr_remote): the stick is an encrypted peer, and messages from any
// other address are dropped ("other" on GET /). Not paired: any remote.
//
// The ESP-NOW callback runs in the Wi-Fi task, so it only checks the message
// and keeps the newest one. The face task moves the servos (remote_step), at
// its own 15 frames a second, the same way the radar does.
//
// Roll turns the head, pitch makes it look up and down. The head stops
// following when no live message comes for TR_REMOTE_TIMEOUT_MS.
#include "remote.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_check.h"
#include "esp_log.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "tr_board.h"
#include "tr_remote.h"
#include "tr_web.h"

static const char *TAG = "remote";

#define ACTIVE_US    1500000 // remote mode while a message came this recently
#define YAW_GAIN     1.5f    // head degrees per degree of roll
#define YAW_SIGN     1.0f    // flip if the head turns the wrong way
#define YAW_MAX      80.0f
#define PITCH_CENTER 20.0f // the head's pitch with the stick level
#define PITCH_SIGN   1.0f  // flip if the head looks the wrong way
#define PITCH_HIGH   60.0f
#define MOVE_MS      120  // each step; a little longer than a frame (66 ms)
#define DEADBAND_DEG 0.8f // smaller changes are not sent to the servos

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static tr_remote_msg_t last;
static int64_t last_at = -1, live_at = -1;
static uint32_t received, lost, bad, other, replayed;
static uint16_t next_seq;
static bool have_seq;
static float sent_yaw = NAN, sent_pitch = NAN;

static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    tr_remote_msg_t m;
    if (!tr_remote_from_peer(info->src_addr)) {
        portENTER_CRITICAL(&lock);
        other++;
        portEXIT_CRITICAL(&lock);
        return;
    }
    if (len != sizeof m) {
        portENTER_CRITICAL(&lock);
        bad++;
        portEXIT_CRITICAL(&lock);
        return;
    }
    memcpy(&m, data, sizeof m);
    if (m.magic != TR_REMOTE_MAGIC || m.version != TR_REMOTE_VERSION) {
        portENTER_CRITICAL(&lock);
        bad++;
        portEXIT_CRITICAL(&lock);
        return;
    }
    // A frame recorded and sent again is dropped. Outside the lock: it may
    // queue a flash write.
    if (!tr_remote_fresh(&m)) {
        portENTER_CRITICAL(&lock);
        replayed++;
        portEXIT_CRITICAL(&lock);
        return;
    }
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&lock);
    if (have_seq && m.seq != next_seq) {
        lost += (uint16_t)(m.seq - next_seq);
    }
    next_seq = m.seq + 1;
    have_seq = true;
    received++;
    last = m;
    last_at = now;
    if (m.flags & TR_REMOTE_LIVE) {
        live_at = now;
    }
    portEXIT_CRITICAL(&lock);
}

esp_err_t remote_start(void)
{
    ESP_RETURN_ON_ERROR(esp_now_init(), TAG, "ESP-NOW");
    uint8_t stick[6];
    ESP_RETURN_ON_ERROR(tr_remote_setup(true, stick), TAG, "pairing");
    ESP_RETURN_ON_ERROR(esp_now_register_recv_cb(on_recv), TAG, "receive");
    ESP_LOGI(TAG, "listening for the StickS3 remote");
    return ESP_OK;
}

void remote_sleep(bool asleep)
{
    const esp_err_t err = esp_now_set_wake_window(asleep ? 0 : 65535); // 65535: all the time
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "wake window: %s", esp_err_to_name(err));
    }
}

bool remote_active(int64_t now)
{
    portENTER_CRITICAL(&lock);
    const int64_t at = last_at;
    portEXIT_CRITICAL(&lock);
    const bool on = at >= 0 && now - at < ACTIVE_US;
    static bool was;
    if (on != was) {
        ESP_LOGI(TAG, "remote %s", on ? "on: the head follows the stick" : "off");
        was = on;
        sent_yaw = sent_pitch = NAN;
    }
    return on;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

void remote_step(int64_t now)
{
    portENTER_CRITICAL(&lock);
    const tr_remote_msg_t m = last;
    const int64_t at = live_at;
    portEXIT_CRITICAL(&lock);
    if (at < 0 || now - at > TR_REMOTE_TIMEOUT_MS * 1000LL || !(m.flags & TR_REMOTE_LIVE)) {
        return; // not live: the head stays where it is
    }
    if (!tr_web_servos() || tr_web_head_power() != ESP_OK) {
        return;
    }
    const float yaw = clampf(YAW_SIGN * YAW_GAIN * m.roll_cdeg / 100.0f, -YAW_MAX, YAW_MAX);
    const float pitch =
        clampf(PITCH_CENTER + PITCH_SIGN * m.pitch_cdeg / 100.0f, TR_PITCH_MIN, PITCH_HIGH);
    if (isnan(sent_yaw) || fabsf(yaw - sent_yaw) >= DEADBAND_DEG) {
        tr_servo_move(TR_SERVO_YAW, yaw, MOVE_MS);
        sent_yaw = yaw;
    }
    if (isnan(sent_pitch) || fabsf(pitch - sent_pitch) >= DEADBAND_DEG) {
        tr_servo_move(TR_SERVO_PITCH, pitch, MOVE_MS);
        sent_pitch = pitch;
    }
}

void remote_status(char *text, size_t size)
{
    portENTER_CRITICAL(&lock);
    const uint32_t r = received, l = lost, b = bad, o = other, rp = replayed;
    const int64_t at = last_at, live = live_at;
    portEXIT_CRITICAL(&lock);
    const int64_t now = esp_timer_get_time();
    const char *state = at < 0                                                    ? "never heard"
                        : live >= 0 && now - live < TR_REMOTE_TIMEOUT_MS * 1000LL ? "live"
                        : now - at < ACTIVE_US                                    ? "on, holding"
                                                                                  : "off";
    snprintf(text, size,
             "remote: %s, %s, %lu received, %lu lost, %lu bad, %lu replayed, %lu from others\n",
             state, tr_remote_paired() ? "paired, encrypted" : "not paired", (unsigned long)r,
             (unsigned long)l, (unsigned long)b, (unsigned long)rp, (unsigned long)o);
}
