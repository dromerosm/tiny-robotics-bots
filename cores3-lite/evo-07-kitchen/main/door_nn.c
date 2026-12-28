// door_nn: see door_nn.h.
#include "door_nn.h"
#include "door_model.h"
#include <math.h>
#include <string.h>

// --- The same numbers are in tools/door-nn/detector.py ---
#define SLOW_DIV  64   // gravity: follows with a time constant of 1.3 s
#define MOVED_DIV 16   // and of 0.3 s while the board is not upright
#define FAST_DIV  8    // motion: 0.16 s
#define GATE_LSB  41   // 10 mg between the two: there is motion
#define HOLD      50   // keep looking for 1 s after the last motion
#define EVERY     8    // run the network every 8 samples while there is motion
#define SETTLE    75   // 1.5 s at rest: the place where the board is now is its place
#define FLAT_PCT  25   // gravity on z: more than 25 % of its square (30 degrees of lean)
#define TURN_PCT  82   // cos(25 degrees) squared: gravity turned more than that
#define STREAK    2    // runs in a row that must agree
#define REARM     0.3f // the class must fall under this before it can count again
#define QUIET     35   // 0.7 s between two events
#define REPEAT    125  // 2.5 s before the same event again, unless the other came between
#define SQUASH    0.1f // x / (|x| + 0.1): a slow swing and a hard slam both fit

#define OUT_IN (DOOR_MODEL_GAP ? DOOR_MODEL_C3 : DOOR_MODEL_C3 * DOOR_MODEL_L3)

_Static_assert(DOOR_MODEL_IN *DOOR_MODEL_DECIM <= DOOR_NN_RING, "raise DOOR_NN_RING");
_Static_assert(3 * DOOR_MODEL_IN <= DOOR_NN_WORK, "raise DOOR_NN_WORK");
_Static_assert(DOOR_MODEL_C1 *DOOR_MODEL_L1 <= DOOR_NN_WORK, "raise DOOR_NN_WORK");
_Static_assert(DOOR_MODEL_C2 *DOOR_MODEL_L2 <= DOOR_NN_WORK, "raise DOOR_NN_WORK");
_Static_assert(DOOR_MODEL_C3 *DOOR_MODEL_L3 <= DOOR_NN_WORK, "raise DOOR_NN_WORK");
_Static_assert(sizeof(door_model_wo) == sizeof(float) * 3 * OUT_IN, "door_model.h is damaged");

void door_nn_init(door_nn_t *s)
{
    memset(s, 0, sizeof(*s));
    s->armed[1] = s->armed[2] = true;
}

bool door_nn_upright(const door_nn_t *s)
{
    return s->upright;
}

float door_nn_last_score(const door_nn_t *s)
{
    return s->score;
}

// ---- the network ----

// The window as the network wants it: three rows, in g, without gravity, and
// squashed. With DOOR_MODEL_FRAME the rows are level, up, and out of the door,
// so it does not matter at which angle the board is stuck.
static void features(const door_nn_t *s, float *out)
{
    const float unit = 1.0f / (DOOR_MODEL_DECIM * 4096.0f);
    int32_t sum[3] = {0, 0, 0};
    int at = s->head + DOOR_NN_RING - DOOR_MODEL_IN * DOOR_MODEL_DECIM; // the ring is full here
    for (int t = 0; t < DOOR_MODEL_IN; t++) {
        int32_t v[3] = {0, 0, 0};
        for (int d = 0; d < DOOR_MODEL_DECIM; d++, at++) {
            const int16_t *r = s->ring[at % DOOR_NN_RING];
            for (int k = 0; k < 3; k++) {
                v[k] += r[k];
            }
        }
        for (int k = 0; k < 3; k++) {
            sum[k] += v[k];
            out[k * DOOR_MODEL_IN + t] = (float)v[k] * unit;
        }
    }
    float mean[3];
    for (int k = 0; k < 3; k++) {
        mean[k] = (float)sum[k] * unit / DOOR_MODEL_IN;
    }
    const float size = sqrtf(mean[0] * mean[0] + mean[1] * mean[1]);
    const float gx = size > 0.1f ? mean[0] / size : 1.0f;
    const float gy = size > 0.1f ? mean[1] / size : 0.0f;
    for (int t = 0; t < DOOR_MODEL_IN; t++) {
        float *x = &out[t], *y = &out[DOOR_MODEL_IN + t], *z = &out[2 * DOOR_MODEL_IN + t];
        const float dx = *x - mean[0], dy = *y - mean[1], dz = *z - mean[2];
        const float a = DOOR_MODEL_FRAME ? dy * gx - dx * gy : dx;
        const float b = DOOR_MODEL_FRAME ? dx * gx + dy * gy : dy;
        *x = a / (fabsf(a) + SQUASH);
        *y = b / (fabsf(b) + SQUASH);
        *z = dz / (fabsf(dz) + SQUASH);
    }
}

// One layer: a convolution over time and a ReLU. in has in_ch rows of in_len,
// out gets out_ch rows of out_len.
static void conv(const float *in, int in_ch, int in_len, float *out, int out_ch, int out_len,
                 const float *w, const float *b, int kernel, int stride)
{
    for (int o = 0; o < out_ch; o++) {
        for (int t = 0; t < out_len; t++) {
            float sum = b[o];
            const float *wk = &w[o * in_ch * kernel];
            for (int i = 0; i < in_ch; i++) {
                const float *x = &in[i * in_len + t * stride];
                for (int k = 0; k < kernel; k++) {
                    sum += *wk++ * x[k];
                }
            }
            out[o * out_len + t] = sum > 0 ? sum : 0;
        }
    }
}

static void run(door_nn_t *s)
{
    float *a = s->work[0], *b = s->work[1];
    features(s, a);
    conv(a, 3, DOOR_MODEL_IN, b, DOOR_MODEL_C1, DOOR_MODEL_L1, door_model_w1, door_model_b1,
         DOOR_MODEL_K1, DOOR_MODEL_S1);
    conv(b, DOOR_MODEL_C1, DOOR_MODEL_L1, a, DOOR_MODEL_C2, DOOR_MODEL_L2, door_model_w2,
         door_model_b2, DOOR_MODEL_K2, DOOR_MODEL_S2);
    conv(a, DOOR_MODEL_C2, DOOR_MODEL_L2, b, DOOR_MODEL_C3, DOOR_MODEL_L3, door_model_w3,
         door_model_b3, DOOR_MODEL_K3, DOOR_MODEL_S3);
    if (DOOR_MODEL_GAP) { // the mean of each row
        for (int c = 0; c < DOOR_MODEL_C3; c++) {
            float sum = 0;
            for (int t = 0; t < DOOR_MODEL_L3; t++) {
                sum += b[c * DOOR_MODEL_L3 + t];
            }
            b[c] = sum / DOOR_MODEL_L3;
        }
    }
    float top = -INFINITY, total = 0;
    for (int c = 0; c < 3; c++) {
        float sum = door_model_bo[c];
        for (int i = 0; i < OUT_IN; i++) {
            sum += door_model_wo[c * OUT_IN + i] * b[i];
        }
        s->p[c] = sum;
        top = fmaxf(top, sum);
    }
    for (int c = 0; c < 3; c++) {
        s->p[c] = expf(s->p[c] - top);
        total += s->p[c];
    }
    for (int c = 0; c < 3; c++) {
        s->p[c] /= total;
    }
    s->runs++;
}

// ---- the stream ----

// Rounds down also below zero, like >> in Python.
static int32_t div_down(int32_t v, int32_t by)
{
    const int32_t q = v / by;
    return v % by < 0 ? q - 1 : q;
}

static int64_t dot(const int32_t a[3], const int32_t b[3])
{
    return (int64_t)a[0] * b[0] + (int64_t)a[1] * b[1] + (int64_t)a[2] * b[2];
}

// Whole numbers only: this and the Python code always agree on when to run.
static void follow(door_nn_t *s, const int16_t xyz[3])
{
    int32_t d[3], g[3];
    const int32_t slow_div = s->upright ? SLOW_DIV : MOVED_DIV;
    for (int k = 0; k < 3; k++) {
        const int32_t v = xyz[k] * 256;
        if (s->n == 0) {
            s->slow[k] = s->fast[k] = v;
        }
        s->slow[k] += div_down(v - s->slow[k], slow_div);
        s->fast[k] += div_down(v - s->fast[k], FAST_DIV);
        d[k] = div_down(s->fast[k] - s->slow[k], 256);
        g[k] = div_down(s->slow[k], 1024); // 1024 per g: the products below fit in 64 bits
    }
    if (dot(d, d) > GATE_LSB * GATE_LSB) {
        s->awake = HOLD;
        s->still = 0;
    } else {
        s->awake -= s->awake > 0;
        s->still += s->still < SETTLE;
    }

    const int64_t size = dot(g, g);
    if ((int64_t)g[2] * g[2] * 100 > size * FLAT_PCT) {
        s->upright = false;
    } else if (s->still >= SETTLE) {
        s->upright = true;
        memcpy(s->ref, g, sizeof(g));
    } else if (s->upright) {
        const int64_t same = dot(g, s->ref);
        if (same <= 0 || same * same * 100 < size * dot(s->ref, s->ref) * TURN_PCT) {
            s->upright = false;
        }
    }
}

// From what the network says to one event for each move.
static door_nn_event_t decide(door_nn_t *s)
{
    if (s->ran && s->n - s->last_run > EVERY) { // it slept, or the board was moved: start fresh
        s->streak[1] = s->streak[2] = 0;
        s->armed[1] = s->armed[2] = true;
    }
    s->ran = true;
    s->last_run = s->n;
    for (int c = 1; c <= 2; c++) {
        if (s->p[c] < DOOR_MODEL_THRESHOLD) {
            s->streak[c] = 0;
        } else if (s->streak[c] < STREAK) {
            s->streak[c]++;
        }
        if (s->p[c] < REARM) {
            s->armed[c] = true;
        }
    }
    for (int c = 1; c <= 2; c++) {
        const uint32_t wait = c == s->last_class ? REPEAT : QUIET;
        if (s->streak[c] >= STREAK && s->armed[c] &&
            (!s->last_class || s->n - s->last_event >= wait)) {
            s->armed[c] = false;
            s->last_event = s->n;
            s->last_class = (uint8_t)c;
            s->score = s->p[c];
            return (door_nn_event_t)c; // both can not pass the threshold at once
        }
    }
    return DOOR_NN_NONE;
}

door_nn_event_t door_nn_feed(door_nn_t *s, const int16_t xyz[3])
{
    memcpy(s->ring[s->head], xyz, sizeof(s->ring[0]));
    s->head = (int16_t)((s->head + 1) % DOOR_NN_RING);
    s->filled += s->filled < DOOR_NN_RING;
    follow(s, xyz);
    s->n++;
    if (!s->awake || !s->upright || s->filled < DOOR_NN_RING || s->n % EVERY) {
        return DOOR_NN_NONE;
    }
    run(s);
    return decide(s);
}
