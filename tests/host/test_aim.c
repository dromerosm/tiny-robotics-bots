// Host unit tests for aim (stackchan/evo-18-aim). Run with scripts/test-host.sh.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../../stackchan/evo-18-aim/main/aim.h"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

#define STEP_US 83000 // 12 finds per second

// Noise of about +-1 degree, the same at every run.
static float noise(void)
{
    static unsigned s = 12345;
    s = s * 1103515245u + 12345u;
    return ((s >> 16) % 2001) / 1000.0f - 1.0f;
}

static void test_first_face_is_the_biggest(void)
{
    aim_t a;
    aim_reset(&a);
    const aim_face_t faces[] = {{-10, 0, 40}, {12, 3, 70}};
    CHECK(aim_update(&a, &aim_default, faces, 2, 1000000) == 1, "starts on the biggest face");
    float yaw, pitch;
    CHECK(aim_at(&a, 1000000, 0.3f, &yaw, &pitch), "has a face");
    CHECK(fabsf(yaw - 12) < 1e-4f && fabsf(pitch - 3) < 1e-4f, "at that face's angle");
}

static void test_no_face(void)
{
    aim_t a;
    aim_reset(&a);
    float yaw, pitch;
    CHECK(aim_update(&a, &aim_default, NULL, 0, 1000000) == -1, "no face: -1");
    CHECK(!aim_at(&a, 1000000, 0.3f, &yaw, &pitch), "no face to aim at");
}

// A still face with noise: the angle moves less than the finds do.
static void test_smooths_a_still_face(void)
{
    aim_t a;
    aim_reset(&a);
    float raw_step = 0, out_step = 0, last_raw = 0, last_out = 0;
    for (int i = 0; i < 200; i++) {
        const int64_t t = 1000000 + (int64_t)i * STEP_US;
        const aim_face_t f = {5.0f + noise(), -2.0f + noise(), 60};
        aim_update(&a, &aim_default, &f, 1, t);
        float yaw, pitch;
        aim_at(&a, t, 0.3f, &yaw, &pitch);
        if (i > 20) {
            raw_step += fabsf(f.yaw - last_raw);
            out_step += fabsf(yaw - last_out);
            CHECK(fabsf(yaw - 5.0f) < 1.0f, "stays near the face");
        }
        last_raw = f.yaw;
        last_out = yaw;
    }
    CHECK(out_step < 0.6f * raw_step, "moves less than the raw finds");
}

// A face that moves at 20 degrees per second: with the lead, the aim is
// nearer to where the face is now than the last find is.
static void test_leads_a_moving_face(void)
{
    aim_t a;
    aim_reset(&a);
    const float rate = 20.0f, age_s = 0.2f;
    float err_aim = 0, err_raw = 0;
    int n = 0;
    for (int i = 0; i < 60; i++) {
        const int64_t t = 1000000 + (int64_t)i * STEP_US;
        const float truth = -20.0f + rate * (i * STEP_US / 1e6f);
        const aim_face_t f = {truth + 0.5f * noise(), 0, 60};
        aim_update(&a, &aim_default, &f, 1, t);
        float yaw, pitch;
        aim_at(&a, t + (int64_t)(age_s * 1e6f), 0.3f, &yaw, &pitch);
        if (i > 15) { // after the filter has the speed
            const float now = truth + rate * age_s;
            err_aim += fabsf(yaw - now);
            err_raw += fabsf(f.yaw - now);
            n++;
        }
    }
    CHECK(err_aim / n < 0.5f * (err_raw / n), "half the error of the raw find, or less");
    CHECK(fabsf(a.v[0] - rate) < 5.0f, "knows the speed");
}

static void test_lead_and_rate_have_limits(void)
{
    aim_t a;
    aim_reset(&a);
    for (int i = 0; i < 30; i++) {
        const aim_face_t f = {i * 7.0f, 0, 60}; // 84 degrees per second, inside the gate
        aim_update(&a, &aim_default, &f, 1, 1000000 + (int64_t)i * STEP_US);
    }
    CHECK(a.v[0] <= aim_default.max_rate + 1e-3f, "speed below max_rate");
    float soon, late, pitch;
    aim_at(&a, a.t + 300000, 0.3f, &soon, &pitch);
    aim_at(&a, a.t + 5000000, 0.3f, &late, &pitch);
    CHECK(fabsf(soon - late) < 1e-4f, "no more lead than max_lead_s");
}

// Two people: ours is smaller, and the finds come in any order. The head
// stays with ours.
static void test_keeps_its_face(void)
{
    aim_t a;
    aim_reset(&a);
    const aim_face_t first = {-10, 0, 50};
    aim_update(&a, &aim_default, &first, 1, 1000000);
    for (int i = 1; i < 100; i++) {
        // The other one is a little bigger (1.2 x), 20 degrees away.
        const aim_face_t faces[] = {{10 + noise(), 0, 60}, {-10 + noise(), noise(), 50}};
        const int k = aim_update(&a, &aim_default, faces, 2, 1000000 + (int64_t)i * STEP_US);
        CHECK(k == 1, "follows the same face");
    }
    CHECK(fabsf(a.x[0] + 10) < 1.5f, "still at its angle");
}

// A much bigger face takes over, but only after it stays for a while.
static void test_a_much_bigger_face_takes_over(void)
{
    aim_t a;
    aim_reset(&a);
    const aim_face_t first = {-10, 0, 40};
    aim_update(&a, &aim_default, &first, 1, 1000000);
    int switched_at = -1;
    for (int i = 1; i < 30 && switched_at < 0; i++) {
        const aim_face_t faces[] = {{10, 0, 90}, {-10, 0, 40}};
        if (aim_update(&a, &aim_default, faces, 2, 1000000 + (int64_t)i * STEP_US) == 0) {
            switched_at = i;
        }
    }
    CHECK(switched_at == aim_default.bigger_finds, "after bigger_finds finds in a row");
    CHECK(fabsf(a.x[0] - 10) < 1e-3f, "now at the bigger face");
}

// The much bigger face comes and goes: finds with it take turns with finds
// with no face at all. It is never there bigger_finds finds in a row, so it
// does not take over.
static void test_a_bigger_face_must_stay(void)
{
    aim_t a;
    aim_reset(&a);
    const aim_face_t first = {-10, 0, 40};
    int64_t t = 1000000;
    aim_update(&a, &aim_default, &first, 1, t);
    for (int i = 0; i < 20; i++) {
        const aim_face_t faces[] = {{10, 0, 90}, {-10, 0, 40}};
        CHECK(aim_update(&a, &aim_default, faces, 2, t += STEP_US) == 1, "stays with its face");
        CHECK(aim_update(&a, &aim_default, NULL, 0, t += STEP_US) == -1, "a find with no face");
    }
    CHECK(fabsf(a.x[0] + 10) < 1e-3f, "still at its own face");
}

// Our face is not found for two finds (it was in none of the boxes): the
// head stays with it. After miss_finds, it takes the one that is there.
static void test_misses(void)
{
    aim_t a;
    aim_reset(&a);
    const aim_face_t ours = {-10, 0, 50}, other = {15, 0, 45};
    int64_t t = 1000000;
    aim_update(&a, &aim_default, &ours, 1, t);
    CHECK(aim_update(&a, &aim_default, &other, 1, t += STEP_US) == -1, "first miss: wait");
    CHECK(aim_update(&a, &aim_default, NULL, 0, t += STEP_US) == -1, "no face at all: wait");
    CHECK(aim_update(&a, &aim_default, &ours, 1, t += STEP_US) == 0, "ours is back");
    CHECK(a.misses == 0, "misses start again");
    for (int i = 1; i < aim_default.miss_finds; i++) {
        CHECK(aim_update(&a, &aim_default, &other, 1, t += STEP_US) == -1, "still waiting");
    }
    CHECK(aim_update(&a, &aim_default, &other, 1, t += STEP_US) == 0, "takes the other one");
    CHECK(fabsf(a.x[0] - 15) < 1e-3f, "at the other face");
}

// Nothing for longer than lost_us: the next face is a new one, wherever it is.
static void test_lost_starts_again(void)
{
    aim_t a;
    aim_reset(&a);
    const aim_face_t ours = {-10, 0, 50}, far = {18, 4, 30};
    aim_update(&a, &aim_default, &ours, 1, 1000000);
    const int64_t later = 1000000 + aim_default.lost_us + 1;
    CHECK(aim_update(&a, &aim_default, &far, 1, later) == 0, "a new face at once");
    CHECK(fabsf(a.x[0] - 18) < 1e-3f && a.v[0] == 0, "at its angle, with no speed");
}

int main(void)
{
    printf("aim host tests\n");
    test_first_face_is_the_biggest();
    test_no_face();
    test_smooths_a_still_face();
    test_leads_a_moving_face();
    test_lead_and_rate_have_limits();
    test_keeps_its_face();
    test_a_much_bigger_face_takes_over();
    test_a_bigger_face_must_stay();
    test_misses();
    test_lost_starts_again();
    if (failures) {
        printf("%d check(s) failed\n", failures);
        return EXIT_FAILURE;
    }
    printf("all checks passed\n");
    return EXIT_SUCCESS;
}
