// Host unit tests for bench-01 (stackchan/bench-01-official): M5Stack's
// follow rule and idle moves as we copied them (official.c), and our follow
// rule once it left track.c (follow.c). Run with scripts/test-host.sh.
#include <math.h>
#include <stdio.h>
#include "../../stackchan/bench-01-official/main/follow.h"
#include "../../stackchan/bench-01-official/main/official.h"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static bool near(float a, float b)
{
    return fabsf(a - b) < 0.001f;
}

// The numbers a reader can check against the example by hand.
static void test_official_first_find(void)
{
    official_t o;
    official_reset(&o);
    CHECK(near(o.yaw, 0) && near(o.pitch, 45) && o.neutral, "starts in the middle");
    // A face half way to the right edge and half way down.
    const official_move_t m = official_face(&o, 0.5f, 0.5f, 1);
    // x_target = 0.5 * 135 = 67.5; angle_x = 0 + 0.1 * 67.5 = 6.75
    // y_target = 45 - 45 * 0.5 = 22.5; angle_y = 45 + 0.1 * (22.5 - 45) = 42.75
    CHECK(m.move && m.ms == 100, "a move of 100 ms");
    CHECK(near(m.yaw, 6.75f), "yaw after one find");
    CHECK(near(m.pitch, 42.75f), "pitch after one find");
    CHECK(!o.neutral, "no longer in the middle");
}

static void test_official_sign(void)
{
    official_t o;
    official_reset(&o);
    // The example's own sign: a face to the right gives a negative angle.
    const official_move_t m = official_face(&o, 0.5f, 0, -1);
    CHECK(near(m.yaw, -6.75f), "the example's yaw sign");
}

static void test_official_dead_zone(void)
{
    official_t o;
    official_reset(&o);
    o.yaw = 20;
    // An error under 0.06 counts as 0: the goal is yaw 0, and the head
    // starts to go back there.
    const official_move_t m = official_face(&o, 0.05f, 0, 1);
    CHECK(near(m.yaw, 18.0f), "in the dead zone the head goes back toward 0");
    CHECK(near(m.pitch, 45.0f), "pitch stays in the middle");
}

static void test_official_limits(void)
{
    official_t o;
    official_reset(&o);
    official_move_t m = {0};
    for (int i = 0; i < 200; i++) {
        m = official_face(&o, 1.0f, -1.0f, 1);
    }
    CHECK(near(m.yaw, 135.0f), "yaw ends at 135");
    CHECK(near(m.pitch, 90.0f), "pitch ends at 90");
}

static void test_official_lost(void)
{
    official_t o;
    official_reset(&o);
    official_face(&o, 0.5f, 0, 1);
    official_move_t m = {0};
    for (int i = 0; i < 20; i++) {
        m = official_no_face(&o);
        CHECK(!m.move, "20 finds with no face: no move yet");
    }
    m = official_no_face(&o);
    CHECK(m.move && near(m.yaw, 0) && near(m.pitch, 45) && m.ms == 1000,
          "the 21st: to the middle in 1 s");
    m = official_no_face(&o);
    CHECK(!m.move, "only once");
    // As in the example, the smoothed goal is not reset: the next face
    // starts from where the head was before it went to the middle.
    CHECK(near(o.yaw, 6.75f), "the goal stays where it was");
    // With no face from the start, the head is in the middle already.
    official_reset(&o);
    for (int i = 0; i < 40; i++) {
        CHECK(!official_no_face(&o).move, "no move from the middle");
    }
}

static void test_idle(void)
{
    official_idle_t idle;
    official_move_t m;
    official_idle_reset(&idle, 1, 0);
    CHECK(!official_idle_step(&idle, 999999, false, 0, 45, &m), "nothing in the first second");
    int64_t now = 1000000;
    CHECK(!official_idle_step(&idle, now, true, 0, 45, &m), "not while the head moves");
    CHECK(!official_idle_step(&idle, now + 499999, false, 0, 45, &m), "it waits 0.5 s then");
    now += 500000;
    int looks = 0;
    float yaw = 0, pitch = 45;
    const int64_t start = now;
    int64_t last = 0, shortest = INT64_MAX, longest = 0;
    for (; now < start + 600 * 1000000LL; now += 10000) {
        if (official_idle_step(&idle, now, false, yaw, pitch, &m)) {
            CHECK(m.yaw >= -128 && m.yaw <= 128, "yaw in the firmware's range");
            CHECK(m.pitch >= 3 && m.pitch <= 87, "pitch in the firmware's range");
            CHECK(m.ms >= 400 && m.ms <= 1500, "a move of 0.4 to 1.5 s");
            if (last) {
                const int64_t gap = now - last;
                shortest = gap < shortest ? gap : shortest;
                longest = gap > longest ? gap : longest;
            }
            last = now;
            yaw = m.yaw;
            pitch = m.pitch;
            looks++;
        }
    }
    // 600 s at 4 to 8 s each: 75 to 150 looks.
    CHECK(looks >= 75 && looks <= 150, "a look every 4 to 8 s");
    CHECK(shortest >= 4000000 && longest <= 8010000, "never sooner than 4 s or later than 8 s");
    // The same seed gives the same looks.
    official_idle_t a, b;
    official_move_t ma, mb;
    official_idle_reset(&a, 7, 0);
    official_idle_reset(&b, 7, 0);
    CHECK(official_idle_step(&a, 1000000, false, 0, 45, &ma) &&
              official_idle_step(&b, 1000000, false, 0, 45, &mb) && near(ma.yaw, mb.yaw) &&
              near(ma.pitch, mb.pitch) && ma.ms == mb.ms,
          "the same seed, the same look");
    official_idle_resume(&a, 2000000);
    CHECK(!official_idle_step(&a, 2499999, false, 0, 45, &ma) &&
              official_idle_step(&a, 2500000, false, 0, 45, &ma),
          "after a pause, a look in 0.5 s");
}

// follow.c must do what 20-sleep's follow_axis() did.
static void test_follow(void)
{
    const follow_cfg_t *c = &follow_default;
    bool active = false;
    float to = 0;
    int ms = 0;
    // A face 0.10 from the center: inside the first dead zone, no move.
    CHECK(!follow_plan(c, &active, 0, 0.10f, 1, 21, -80, 80, 0, 0, false, &to, &ms) && !active,
          "no move in the dead zone");
    // 0.5 from the center, head still at 10: 10 + 0.5 * 21 * 0.65 = 16.825.
    CHECK(follow_plan(c, &active, 10, 0.5f, 1, 21, -80, 80, 10, 10, false, &to, &ms) && active,
          "a move outside it");
    CHECK(near(to, 16.825f), "65 % of the way");
    CHECK(ms == 250, "a short turn takes the shortest time");
    // Once it follows, it goes on down to 0.08.
    CHECK(follow_plan(c, &active, to, 0.10f, 1, 21, -80, 80, 16, 16, false, &to, &ms),
          "it follows on between the two dead zones");
    CHECK(!follow_plan(c, &active, to, 0.07f, 1, 21, -80, 80, 17, 17, false, &to, &ms) && !active,
          "and stops at 0.08");
    // The other sign, and the limit.
    active = false;
    CHECK(follow_plan(c, &active, 0, 1.0f, -1, 16.5f, 5, 85, 6, 6, false, &to, &ms) && near(to, 5),
          "the goal stays in the range");
    // A long turn: 25 ms per degree, 600 ms at most.
    active = false;
    CHECK(follow_plan(c, &active, 0, 1.0f, 1, 21, -80, 80, 0, -30, false, &to, &ms) && ms == 600,
          "the longest move");
    CHECK(follow_move_ms(16, 25, 250, 600) == 400, "25 ms per degree");
    // In the dead zone, but a move from older frames still goes far past
    // the face: cut it short.
    active = false;
    CHECK(follow_plan(c, &active, 30, 0.05f, 1, 21, -80, 80, 10, 12, true, &to, &ms) &&
              near(to, 10.6825f),
          "a move that goes too far is cut short");
    // The same with the head still: no move.
    active = false;
    CHECK(!follow_plan(c, &active, 30, 0.05f, 1, 21, -80, 80, 10, 12, false, &to, &ms),
          "but not with the head still");
}

int main(void)
{
    printf("test_bench\n");
    test_official_first_find();
    test_official_sign();
    test_official_dead_zone();
    test_official_limits();
    test_official_lost();
    test_idle();
    test_follow();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("  ok\n");
    return 0;
}
