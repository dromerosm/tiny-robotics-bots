// timers: see timers.h.
#include "timers.h"
#include <stddef.h>

static cook_timer_t timers[TIMERS_MAX];

void timers_reset(void)
{
    for (int i = 0; i < TIMERS_MAX; i++) {
        timers[i] = (cook_timer_t){0};
    }
}

int timers_start(int minutes, int64_t now_ms)
{
    if (minutes < TIMER_MIN_MINUTES || minutes > TIMER_MAX_MINUTES) {
        return -1;
    }
    for (int i = 0; i < TIMERS_MAX; i++) {
        if (timers[i].state == TIMER_FREE) {
            timers[i] = (cook_timer_t){
                .state = TIMER_RUNNING,
                .minutes = minutes,
                .end_ms = now_ms + (int64_t)minutes * 60000,
            };
            return i;
        }
    }
    return -1;
}

void timers_cancel(int slot)
{
    if (slot >= 0 && slot < TIMERS_MAX) {
        timers[slot] = (cook_timer_t){0};
    }
}

int timers_update(int64_t now_ms)
{
    int ended = 0;
    for (int i = 0; i < TIMERS_MAX; i++) {
        if (timers[i].state == TIMER_RUNNING && now_ms >= timers[i].end_ms) {
            timers[i].state = TIMER_DONE;
            ended++;
        }
    }
    return ended;
}

void timers_ack(void)
{
    for (int i = 0; i < TIMERS_MAX; i++) {
        if (timers[i].state == TIMER_DONE) {
            timers[i] = (cook_timer_t){0};
        }
    }
}

const cook_timer_t *timers_get(int slot)
{
    return slot >= 0 && slot < TIMERS_MAX ? &timers[slot] : NULL;
}

int timers_left_s(int slot, int64_t now_ms)
{
    const cook_timer_t *t = timers_get(slot);
    if (!t || t->state != TIMER_RUNNING || now_ms >= t->end_ms) {
        return 0;
    }
    return (int)((t->end_ms - now_ms + 999) / 1000);
}

int timers_running(int slots[TIMERS_MAX])
{
    int n = 0;
    for (int i = 0; i < TIMERS_MAX; i++) {
        if (timers[i].state != TIMER_RUNNING) {
            continue;
        }
        // Insert it before the ones that end later.
        int at = n;
        while (at > 0 && timers[slots[at - 1]].end_ms > timers[i].end_ms) {
            slots[at] = slots[at - 1];
            at--;
        }
        slots[at] = i;
        n++;
    }
    return n;
}

int timers_done(int *minutes)
{
    int n = 0;
    const cook_timer_t *last = NULL;
    for (int i = 0; i < TIMERS_MAX; i++) {
        if (timers[i].state == TIMER_DONE) {
            n++;
            if (!last || timers[i].end_ms >= last->end_ms) {
                last = &timers[i];
            }
        }
    }
    if (minutes) {
        *minutes = last ? last->minutes : 0;
    }
    return n;
}
