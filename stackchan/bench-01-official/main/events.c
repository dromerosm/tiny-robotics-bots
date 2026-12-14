// events: see events.h.
#include "events.h"

#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#define MAX_EVENTS 16384

typedef struct {
    uint32_t ms; // since boot
    // F find, A aim, V movement, M move, S seen, L lost, B battery low, H home, Q quiet, O pose,
    // T torque off, P power off, K kick, N something near, X bench settings, m mark, I idle look
    char kind;
    char axis;       // M: 'Y' or 'P'
    int8_t faces;    // F
    int16_t cx, cy;  // F: the best face's center, in frame pixels. V: the movement's
    int16_t box_w;   // F: its width. V: the cells that changed
    int16_t move_ms; // M. F: the frame's age
    float a, b, c;   // F: score, err_x, err_y. M: from, goal. O: yaw, pitch
    float d;         // A: a, d the face's yaw and pitch in the room; b, c where the head aims
} event_t;

static event_t *ring;  // in PSRAM
static uint32_t count; // events written since boot; the ring keeps the last MAX_EVENTS
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

esp_err_t events_start(void)
{
    if (!ring) {
        ring = heap_caps_calloc(MAX_EVENTS, sizeof(event_t), MALLOC_CAP_SPIRAM);
    }
    return ring ? ESP_OK : ESP_ERR_NO_MEM;
}

static void add(const event_t *e)
{
    if (!ring) {
        return;
    }
    taskENTER_CRITICAL(&lock);
    ring[count % MAX_EVENTS] = *e;
    ring[count % MAX_EVENTS].ms = esp_timer_get_time() / 1000;
    count++;
    taskEXIT_CRITICAL(&lock);
}

void events_find(int faces, int cx, int cy, int box_w, float score, float err_x, float err_y,
                 int age_ms)
{
    const event_t e = {.kind = 'F',
                       .move_ms = age_ms,
                       .faces = faces,
                       .cx = cx,
                       .cy = cy,
                       .box_w = box_w,
                       .a = score,
                       .b = err_x,
                       .c = err_y};
    add(&e);
}

void events_aim(int index, int cx, int cy, int box_w, float aim_x, float aim_y, float yaw,
                float pitch)
{
    const event_t e = {.kind = 'A',
                       .faces = index,
                       .cx = cx,
                       .cy = cy,
                       .box_w = box_w,
                       .a = yaw,
                       .b = aim_x,
                       .c = aim_y,
                       .d = pitch};
    add(&e);
}

void events_motion(int cells, int cx, int cy, float err_x, float err_y)
{
    const event_t e = {.kind = 'V', .cx = cx, .cy = cy, .box_w = cells, .b = err_x, .c = err_y};
    add(&e);
}

void events_move(char axis, float from, float goal, int ms)
{
    const event_t e = {.kind = 'M', .axis = axis, .move_ms = ms, .a = from, .b = goal};
    add(&e);
}

void events_pose(float yaw, float pitch)
{
    const event_t e = {.kind = 'O', .a = yaw, .b = pitch};
    add(&e);
}

void events_bench(int follow, int search)
{
    const event_t e = {.kind = 'X', .faces = follow, .cx = search};
    add(&e);
}

void events_mark(int number)
{
    const event_t e = {.kind = 'm', .faces = number};
    add(&e);
}

void events_note(char kind)
{
    const event_t e = {.kind = kind};
    add(&e);
}

// One line of CSV per event. The columns that don't apply stay empty.
static int line(const event_t *e, char *out, size_t size)
{
    switch (e->kind) {
        case 'F':
            return snprintf(out, size, "%lu,find,%d,%d,%d,%d,%.2f,%.2f,%.2f,,,,,%d,,\n",
                            (unsigned long)e->ms, e->faces, e->cx, e->cy, e->box_w, e->a, e->b,
                            e->c, e->move_ms);
        case 'A':
            return snprintf(out, size, "%lu,aim,%d,%d,%d,%d,,%.2f,%.2f,,,,,,%.1f,%.1f\n",
                            (unsigned long)e->ms, e->faces, e->cx, e->cy, e->box_w, e->b, e->c,
                            e->a, e->d);
        case 'V':
            return snprintf(out, size, "%lu,motion,,%d,%d,%d,,%.2f,%.2f,,,,,,,\n",
                            (unsigned long)e->ms, e->cx, e->cy, e->box_w, e->b, e->c);
        case 'M':
            return snprintf(out, size, "%lu,move,,,,,,,,%s,%.1f,%.1f,%d,,,\n", (unsigned long)e->ms,
                            e->axis == 'Y' ? "yaw" : "pitch", e->a, e->b, e->move_ms);
        case 'O':
            return snprintf(out, size, "%lu,pose,,,,,,,,,,,,,%.1f,%.1f\n", (unsigned long)e->ms,
                            e->a, e->b);
        case 'X':
            return snprintf(out, size, "%lu,bench,%d,%d,,,,,,,,,,,,\n", (unsigned long)e->ms,
                            e->faces, e->cx);
        case 'm':
            return snprintf(out, size, "%lu,mark,%d,,,,,,,,,,,,,\n", (unsigned long)e->ms,
                            e->faces);
        default:
            return snprintf(out, size, "%lu,%s,,,,,,,,,,,,,,\n", (unsigned long)e->ms,
                            e->kind == 'S'   ? "seen"
                            : e->kind == 'L' ? "lost"
                            : e->kind == 'N' ? "near"
                            : e->kind == 'B' ? "battery_low"
                            : e->kind == 'Q' ? "quiet"
                            : e->kind == 'T' ? "torque_off"
                            : e->kind == 'P' ? "power_off"
                            : e->kind == 'K' ? "kick"
                            : e->kind == 'I' ? "idle"
                                             : "home");
    }
}

esp_err_t events_csv(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/csv; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=\"track.csv\"");
    httpd_resp_sendstr_chunk(req, "ms,event,faces,cx,cy,box_w,score,err_x,err_y,axis,from_deg,goal_"
                                  "deg,move_ms,age_ms,yaw_deg,pitch_deg\n");
    if (!ring) {
        return httpd_resp_sendstr_chunk(req, NULL);
    }
    taskENTER_CRITICAL(&lock);
    const uint32_t end = count;
    taskEXIT_CRITICAL(&lock);
    const uint32_t start = end > MAX_EVENTS ? end - MAX_EVENTS : 0;
    static char buf[2048]; // the web server has one task, so one buffer is enough
    int at = 0;
    for (uint32_t i = start; i < end; i++) {
        event_t e;
        taskENTER_CRITICAL(&lock);
        e = ring[i % MAX_EVENTS];
        taskEXIT_CRITICAL(&lock);
        if (at > (int)sizeof(buf) - 96) {
            if (httpd_resp_send_chunk(req, buf, at) != ESP_OK) {
                return ESP_OK; // the browser went away
            }
            at = 0;
        }
        at += line(&e, buf + at, sizeof(buf) - at);
    }
    if (at) {
        httpd_resp_send_chunk(req, buf, at);
    }
    return httpd_resp_sendstr_chunk(req, NULL);
}
