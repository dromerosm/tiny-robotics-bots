// Host tests for cores3-lite/evo-07-kitchen's door_nn.c. The streams in
// door_nn_vectors.h come from tools/door-nn, with what its Python detector
// says about them: the C code must say the same.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../../cores3-lite/evo-07-kitchen/main/door_nn.h"
#include "door_nn_vectors.h"

static int failures;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                    \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

#define G         4096
#define SLACK     8     // samples: one run of the network
#define TOLERANCE 1e-4f // between the C and the Python outputs

static door_nn_t d;
static int events;
static unsigned seed = 1;

// A little noise, about 2 mg.
static int noise(void)
{
    seed = seed * 1103515245u + 12345u;
    return (int)((seed >> 16) % 29) - 14;
}

// `seconds` of a board at rest with gravity along (x, y, z), in g; `shake` adds
// a swing of that many g on z, twice a second.
static void run(float seconds, float x, float y, float z, float shake)
{
    for (int i = 0; i < (int)(seconds * DOOR_NN_RATE); i++) {
        const float wave = shake * sinf(6.2832f * 2.0f * (float)i / DOOR_NN_RATE);
        const int16_t v[3] = {(int16_t)(x * G + noise()), (int16_t)(y * G + noise()),
                              (int16_t)((z + wave) * G + noise())};
        events += door_nn_feed(&d, v) != DOOR_NN_NONE;
    }
}

static void start(void)
{
    door_nn_init(&d);
    events = 0;
}

// Feeds one stream and compares each run of the network and each event.
static float compare(const door_vector_t *v)
{
    float worst = 0;
    int run_i = 0, event_i = 0;
    start();
    for (int i = 0; i < v->n_samples; i++) {
        const uint32_t before = d.runs;
        const door_nn_event_t e = door_nn_feed(&d, v->samples[i]);
        if (d.runs != before) {
            CHECK(run_i < v->n_runs && v->run_at[run_i] == i);
            if (run_i < v->n_runs) {
                for (int c = 0; c < 3; c++) {
                    worst = fmaxf(worst, fabsf(d.p[c] - v->p[run_i][c]));
                }
            }
            run_i++;
        }
        if (e != DOOR_NN_NONE) {
            CHECK(event_i < v->n_events && (int)e == v->events[event_i][1] &&
                  abs(i - v->events[event_i][0]) <= SLACK);
            CHECK(door_nn_last_score(&d) > 0.5f && door_nn_last_score(&d) <= 1.0f);
            event_i++;
        }
    }
    CHECK(run_i == v->n_runs);
    CHECK(event_i == v->n_events);
    CHECK(worst < TOLERANCE);
    CHECK(door_nn_upright(&d) == (v->upright != 0));
    return worst;
}

int main(void)
{
    // The same as Python, on whole streams.
    const int n = (int)(sizeof(door_vectors) / sizeof(door_vectors[0]));
    float worst = 0;
    int seen[3] = {0};
    for (int i = 0; i < n; i++) {
        const int before = failures;
        worst = fmaxf(worst, compare(&door_vectors[i]));
        for (int k = 0; k < door_vectors[i].n_events; k++) {
            seen[door_vectors[i].events[k][1]]++;
        }
        if (failures != before) {
            printf("  in the stream \"%s\"\n", door_vectors[i].name);
        }
    }
    CHECK(n > 0 && seen[DOOR_NN_OPENING] > 0 && seen[DOOR_NN_CLOSING] > 0);

    // An hour on a still door: nothing, and the network never runs.
    start();
    CHECK(!door_nn_upright(&d));
    run(3600, 0, -1, 0, 0);
    CHECK(events == 0 && d.runs == 0 && door_nn_upright(&d));

    // Stuck at another angle, and leaning a little: still upright.
    start();
    run(10, 0.7f, 0.7f, 0.05f, 0);
    CHECK(door_nn_upright(&d) && events == 0);

    // Flat on a table, still or shaken: not a door, and it says nothing.
    start();
    run(10, 0, 0, 1, 0);
    CHECK(!door_nn_upright(&d));
    run(10, 0, 0, 1, 0.2f);
    CHECK(!door_nn_upright(&d) && events == 0 && d.runs == 0);

    // Taken off the door and laid flat, then put back turned: it stops
    // watching, and starts again after a rest.
    start();
    run(10, 0, -1, 0, 0);
    CHECK(door_nn_upright(&d));
    run(2, 0, 0, 1, 0);
    CHECK(!door_nn_upright(&d));
    run(1, 1, 0, 0, 0);
    CHECK(!door_nn_upright(&d));
    run(5, 1, 0, 0, 0);
    CHECK(door_nn_upright(&d));

    // Turned in the hand but kept upright: it is being handled.
    run(2, 0, -1, 0, 0.1f);
    CHECK(!door_nn_upright(&d));

    // The largest readings of the chip do not break the sums.
    start();
    for (int i = 0; i < 2000; i++) {
        const int16_t v = i / 7 % 2 ? INT16_MAX : INT16_MIN;
        door_nn_feed(&d, (const int16_t[3]){v, v, (int16_t)(i % 3 ? 0 : v)});
        CHECK(d.p[0] >= 0 && d.p[0] <= 1);
    }

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all checks passed (%d streams, outputs within %.1e, %d bytes of state)\n", n,
           (double)worst, (int)sizeof(door_nn_t));
    return 0;
}
