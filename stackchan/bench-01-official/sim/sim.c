// bench-01, on a computer: our follow rule and M5Stack's, with the same
// face, the same camera and the same servo, all made up. One axis (yaw).
// Run it with sim/run.sh.
//
// The two rules are the robot's own code: aim.c and follow.c for ours,
// official.c for M5Stack's. The rest is a model, and a simple one:
// - the face is a point that moves along a path we choose;
// - the camera sees 23.5 degrees to each side. A find tells where the face
//   was when the frame was taken, with some noise, and comes a while later;
// - the servo goes from where it is to its goal in a straight line, in the
//   time the move asks for.
// So the numbers say how the two rules differ, not what the robot will do.
// The robot's numbers come from /track.csv (analyze.py).
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../main/aim.h"
#include "../main/follow.h"
#include "../main/official.h"

#define HALF_VIEW  23.5  // degrees from the center of the frame to its edge
#define OUR_HALF   21.0f // what track.c takes it to be (FOLLOW_YAW)
#define SEEN_UP_TO 0.9   // a face whose center is farther out is not found
#define NOISE_DEG  1.0   // the box moves about 2 degrees from find to find
#define YAW_LIMIT  80.0f
#define LOST_US    1000000 // ours: no face for this long, start again
#define RUN_MS     60000
#define MAX_MS     (RUN_MS + 1)

typedef struct {
    const char *name;
    const char *what;
    double (*face)(double s); // degrees, at s seconds
    int from_ms;              // the numbers count from here
} scene_t;

typedef struct {
    const char *name;
    bool official;
    int find_ms; // a find every so often
    int age_ms;  // how old its frame is when the find ends
} setup_t;

// The head: one move at a time, in a straight line.
static double head_from, head_to;
static int64_t head_t0;
static int head_ms;
static double trace[MAX_MS]; // where the head was at each ms

static double head_at(int64_t us)
{
    if (head_ms <= 0 || us >= head_t0 + head_ms * 1000LL) {
        return head_to;
    }
    return head_from + (head_to - head_from) * (double)(us - head_t0) / (head_ms * 1000.0);
}

static int moves, turn_backs;
static double last_dir;

static void head_move(double to, int ms, int64_t now, bool count)
{
    const double here = head_at(now);
    to = fmin(fmax(to, -YAW_LIMIT), YAW_LIMIT);
    if (count && fabs(to - here) > 0.01) {
        const double dir = to > here ? 1 : -1;
        moves++;
        if (last_dir != 0 && dir != last_dir) {
            turn_backs++;
        }
        last_dir = dir;
    }
    head_from = here;
    head_to = to;
    head_t0 = now;
    head_ms = ms;
}

// The same noise for every setup of a scene.
static uint32_t rng;
static double noise(void)
{
    double sum = 0; // 12 even numbers: close to a normal one
    for (int i = 0; i < 12; i++) {
        rng = rng * 1664525u + 1013904223u;
        sum += (rng >> 8) / (double)(1u << 24);
    }
    return sum - 6.0;
}

static int by_size(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static double tri(double s, double amp, double speed)
{
    // From 0 up to amp, down to -amp and back, at speed degrees per second.
    const double period = 4 * amp / speed, p = fmod(s, period) / period;
    return p < 0.25 ? 4 * amp * p : p < 0.75 ? amp * (2 - 4 * p) : amp * (4 * p - 4);
}
static double ramp_to(double s, double deg)
{
    // Still for 2 s, then to deg at 10 degrees per second, then still.
    const double d = (s - 2) * 10;
    return d < 0 ? 0 : d > deg ? deg : d;
}
static double still_0(double s)
{
    (void)s;
    return 0;
}
static double side_30(double s)
{
    return ramp_to(s, 30);
}
static double side_60(double s)
{
    return ramp_to(s, 60);
}
static double walk_10(double s)
{
    return tri(s, 40, 10);
}
static double walk_20(double s)
{
    return tri(s, 40, 20);
}
static double walk_40(double s)
{
    return tri(s, 40, 40);
}
static double sway(double s)
{
    return 15 * sin(2 * M_PI * s / 3);
}

static const scene_t scenes[] = {
    {"still, in front", "A face that does not move, in front of the robot", still_0, 2000},
    {"still, 30 deg to the side", "It walks to 30 degrees and stays; counted once it is there",
     side_30, 10000},
    {"still, 60 deg to the side", "The same, to 60 degrees", side_60, 13000},
    {"walk, 10 deg/s", "From side to side, 40 degrees each way", walk_10, 2000},
    {"walk, 20 deg/s", "The same, faster", walk_20, 2000},
    {"walk, 40 deg/s", "The same, faster still", walk_40, 2000},
    {"sway", "15 degrees each way, every 3 s (31 deg/s at most)", sway, 2000},
};

// 12 finds per second and frames 180 ms old: what 20-sleep measures with a
// face (the camera view closed). M5Stack's loop in MicroPython takes a frame,
// finds, moves and draws the frame, one after the other. We did not measure
// how fast it is, so the last setup is only a guess at a slower loop: 6
// finds per second, and a frame as old as one find (about 100 ms).
static const setup_t setups[] = {
    {"ours", false, 83, 180},
    {"official, at our speed", true, 83, 180},
    {"official, 6 finds/s (a guess)", true, 167, 100},
};

typedef struct {
    double median, p90, out, travel, face_travel;
    int moves, turn_backs;
} result_t;

static result_t run(const scene_t *sc, const setup_t *su)
{
    static double errs[MAX_MS];
    int n = 0, out = 0;
    double travel = 0, face_travel = 0;
    rng = 12345;
    head_from = head_to = 0;
    head_t0 = 0;
    head_ms = 0;
    moves = turn_backs = 0;
    last_dir = 0;

    aim_t aim;
    aim_reset(&aim);
    bool active = false;
    float goal = 0;
    int64_t last_seen = -1;
    official_t off;
    official_reset(&off);

    for (int ms = 0; ms <= RUN_MS; ms++) {
        const int64_t now = ms * 1000LL;
        const double face = sc->face(ms / 1000.0);
        const double pos = head_at(now);
        trace[ms] = pos;
        const bool counted = ms >= sc->from_ms;

        if (ms >= su->age_ms && ms % su->find_ms == 0) {
            // A find ends now. Its frame is age_ms old.
            const int then = ms - su->age_ms;
            const int64_t taken = then * 1000LL;
            const double was = trace[then];
            const double truth = (sc->face(then / 1000.0) - was) / HALF_VIEW;
            const bool seen = fabs(truth) <= SEEN_UP_TO;
            const float ex = (float)(truth + noise() * NOISE_DEG / HALF_VIEW);
            if (su->official) {
                const official_move_t m =
                    seen ? official_face(&off, ex, 0, 1) : official_no_face(&off);
                if (m.move) {
                    head_move(m.yaw, m.ms, now, counted);
                }
            } else if (seen) {
                // As follow_step() in track.c.
                const bool moving = taken < head_t0 + head_ms * 1000LL;
                const float was_f = moving ? (float)was : (float)pos;
                const aim_face_t in_room = {.yaw = was_f + ex * OUR_HALF, .pitch = 0, .w = 80};
                float to_x = ex, yaw, pitch;
                const int k = aim_update(&aim, &aim_default, &in_room, 1, taken);
                if (k >= 0 && aim_at(&aim, now, 0.3f, &yaw, &pitch)) {
                    to_x = (yaw - was_f) / OUR_HALF;
                }
                if (k >= 0) {
                    last_seen = now;
                    float to;
                    int move_ms;
                    if ((fabsf(to_x) > follow_default.dead_out || moving) &&
                        follow_plan(&follow_default, &active, goal, to_x, 1, OUR_HALF, -YAW_LIMIT,
                                    YAW_LIMIT, was_f, (float)pos, moving, &to, &move_ms)) {
                        head_move(to, move_ms, now, counted);
                        goal = to;
                    }
                }
            } else {
                aim_update(&aim, &aim_default, NULL, 0, taken);
            }
        }
        if (!su->official && last_seen >= 0 && now - last_seen > LOST_US) {
            last_seen = -1;
            active = false;
            aim_reset(&aim);
        }
        if (counted) {
            const double e = fabs(face - pos) / HALF_VIEW;
            errs[n++] = e;
            if (e > 1) {
                out++;
            }
            if (ms > sc->from_ms) {
                travel += fabs(pos - trace[ms - 1]);
                face_travel += fabs(face - sc->face((ms - 1) / 1000.0));
            }
        }
    }
    qsort(errs, n, sizeof(errs[0]), by_size);
    const double minutes = (RUN_MS - sc->from_ms) / 60000.0;
    return (result_t){.median = errs[n / 2],
                      .p90 = errs[n * 9 / 10],
                      .out = 100.0 * out / n,
                      .travel = travel / minutes,
                      .face_travel = face_travel / minutes,
                      .moves = (int)(moves / minutes),
                      .turn_backs = moves ? 100 * turn_backs / moves : 0};
}

int main(void)
{
    printf("Face error: how far the face is from the center of the frame, 0 (center) to 1 "
           "(edge); over 1 it is out of the frame.\n\n");
    for (size_t s = 0; s < sizeof(scenes) / sizeof(scenes[0]); s++) {
        const scene_t *sc = &scenes[s];
        printf("### %s\n\n%s. The face moves %.0f degrees a minute.\n\n", sc->name, sc->what,
               run(sc, &setups[0]).face_travel);
        printf("| | Face error (median / 90 %%) | Out of the frame | Head moves a minute | Moves "
               "that turn back | The head moves, degrees a minute |\n");
        printf("| --- | --- | --- | --- | --- | --- |\n");
        for (size_t u = 0; u < sizeof(setups) / sizeof(setups[0]); u++) {
            const result_t r = run(sc, &setups[u]);
            printf("| %s | %.2f / %.2f | %.0f %% | %d | %d %% | %.0f |\n", setups[u].name, r.median,
                   r.p90, r.out, r.moves, r.turn_backs, r.travel);
        }
        printf("\n");
    }
    return 0;
}
