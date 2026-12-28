// timers: up to three kitchen timers that count down at the same time.
//
// Portable C with no ESP-IDF in it, so it has host tests
// (tests/host/test_timers.c). Time comes in as milliseconds from any clock
// that only goes forward (the app passes esp_timer's), so a change of the
// wall clock does not move a timer.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TIMERS_MAX        3
#define TIMER_MIN_MINUTES 1
#define TIMER_MAX_MINUTES 180

typedef enum {
    TIMER_FREE,    // not in use
    TIMER_RUNNING, // counting down
    TIMER_DONE,    // it ended and nobody has answered yet
} timer_state_t;

typedef struct {
    timer_state_t state;
    int minutes;    // what it was started with
    int64_t end_ms; // when it ends (RUNNING) or ended (DONE)
} cook_timer_t;

// Every timer free.
void timers_reset(void);

// Start a timer of `minutes`. Returns its slot (0 to TIMERS_MAX - 1), or -1
// when all are in use or minutes is out of range.
int timers_start(int minutes, int64_t now_ms);

// Free a slot, whatever its state. A bad slot does nothing.
void timers_cancel(int slot);

// Move the timers whose time has come from RUNNING to DONE. Returns how many
// ended in this call. Call it often.
int timers_update(int64_t now_ms);

// Free every DONE timer (the user stopped the alarm).
void timers_ack(void);

// The slot's timer, or NULL for a bad slot.
const cook_timer_t *timers_get(int slot);

// Seconds left, rounded up, so a timer shows 0 only when it is over. 0 for a
// slot that is not running.
int timers_left_s(int slot, int64_t now_ms);

// The running slots, the one that ends first at the front. Returns how many.
int timers_running(int slots[TIMERS_MAX]);

// How many timers are DONE, and the minutes of the one that ended last (0
// with none).
int timers_done(int *minutes);
