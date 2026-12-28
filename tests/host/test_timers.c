// Host unit tests for the kitchen timers (cores3-lite/evo-07-kitchen). Run
// with scripts/test-host.sh.
#include <stdio.h>
#include <stdlib.h>
#include "../../cores3-lite/evo-07-kitchen/main/timers.h"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

#define MIN_MS 60000

static void test_start_and_limits(void)
{
    timers_reset();
    CHECK(timers_start(0, 0) == -1, "0 minutes is refused");
    CHECK(timers_start(TIMER_MAX_MINUTES + 1, 0) == -1, "too long is refused");
    CHECK(timers_start(3, 0) == 0, "the first timer takes slot 0");
    CHECK(timers_start(18, 0) == 1, "the second takes slot 1");
    CHECK(timers_start(TIMER_MAX_MINUTES, 0) == 2, "the longest allowed takes slot 2");
    CHECK(timers_start(5, 0) == -1, "a fourth is refused");
    CHECK(timers_get(1)->minutes == 18 && timers_get(1)->state == TIMER_RUNNING, "slot 1 runs");
    CHECK(timers_get(-1) == NULL && timers_get(TIMERS_MAX) == NULL, "bad slots give NULL");
}

static void test_counts_down(void)
{
    timers_reset();
    const int64_t t0 = 5000; // the clock does not start at 0
    const int s = timers_start(3, t0);
    CHECK(timers_left_s(s, t0) == 180, "3 minutes are 180 s");
    CHECK(timers_left_s(s, t0 + 1) == 180, "rounded up: still 180 s after 1 ms");
    CHECK(timers_left_s(s, t0 + 1000) == 179, "179 s after a second");
    CHECK(timers_left_s(s, t0 + 3 * MIN_MS - 1) == 1, "1 s until the last millisecond");
    CHECK(timers_update(t0 + 3 * MIN_MS - 1) == 0, "not over a millisecond early");
    CHECK(timers_update(t0 + 3 * MIN_MS) == 1, "over at its time");
    CHECK(timers_get(s)->state == TIMER_DONE, "and marked as done");
    CHECK(timers_left_s(s, t0 + 3 * MIN_MS) == 0, "nothing left");
    CHECK(timers_update(t0 + 4 * MIN_MS) == 0, "it ends only once");
}

static void test_order_and_done(void)
{
    timers_reset();
    timers_start(18, 0); // slot 0
    timers_start(3, 0);  // slot 1
    timers_start(10, 0); // slot 2
    int slots[TIMERS_MAX];
    CHECK(timers_running(slots) == 3, "three run");
    CHECK(slots[0] == 1 && slots[1] == 2 && slots[2] == 0, "the one that ends first is first");
    int minutes = -1;
    CHECK(timers_done(&minutes) == 0 && minutes == 0, "none done yet");

    CHECK(timers_update(10 * MIN_MS) == 2, "two end together when checked late");
    CHECK(timers_running(slots) == 1 && slots[0] == 0, "the 18 minutes still run");
    CHECK(timers_done(&minutes) == 2 && minutes == 10, "the last to end was the 10 minutes");

    timers_ack();
    CHECK(timers_done(NULL) == 0, "ack frees the done ones");
    CHECK(timers_get(0)->state == TIMER_RUNNING, "and leaves the running one");
    CHECK(timers_start(5, 10 * MIN_MS) == 1, "a freed slot is used again");
}

static void test_cancel(void)
{
    timers_reset();
    const int s = timers_start(5, 0);
    timers_cancel(s);
    timers_cancel(-1); // bad slots do nothing
    timers_cancel(TIMERS_MAX);
    int slots[TIMERS_MAX];
    CHECK(timers_running(slots) == 0, "a cancelled timer does not run");
    CHECK(timers_update(5 * MIN_MS) == 0, "and never ends");
}

int main(void)
{
    printf("timers host tests\n");
    test_start_and_limits();
    test_counts_down();
    test_order_and_done();
    test_cancel();
    if (failures) {
        printf("%d check(s) failed\n", failures);
        return EXIT_FAILURE;
    }
    printf("all checks passed\n");
    return EXIT_SUCCESS;
}
