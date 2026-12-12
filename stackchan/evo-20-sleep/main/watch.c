#include "watch.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

const watch_cfg_t watch_default = {
    .ref_us = 400 * 1000,
    .gap_us = 150 * 1000,
    .old_us = 800 * 1000,
    .diff = 10,
    .min_cells = 6,
    .max_cells = WATCH_CELLS * 2 / 5,
    .need = 2,
    .near = 10,
};

static void no_votes(watch_t *w)
{
    memset(w->hit, 0, sizeof(w->hit));
}

void watch_init(watch_t *w, uint8_t *mem)
{
    memset(w, 0, sizeof(*w));
    w->mem = mem;
}

void watch_reset(watch_t *w)
{
    memset(w->t, 0, sizeof(w->t));
    w->next = 0;
    no_votes(w);
}

uint8_t *watch_slot(watch_t *w)
{
    return w->mem + (size_t)w->next * WATCH_CELLS;
}

// The kept frame to compare with: the newest one that is ref_us old. If none
// is, the oldest one, if it is gap_us old. Never one taken before not_before,
// or more than old_us ago (the frames stopped for a while). -1: none.
static int pick(const watch_t *w, const watch_cfg_t *cfg, int now, int64_t t, int64_t not_before)
{
    int best = -1, oldest = -1;
    for (int i = 0; i < WATCH_KEEP; i++) {
        const int64_t at = w->t[i];
        if (i == now || !at || at < not_before || at >= t || t - at > cfg->old_us) {
            continue;
        }
        if (t - at >= cfg->ref_us && (best < 0 || at > w->t[best])) {
            best = i;
        }
        if (oldest < 0 || at < w->t[oldest]) {
            oldest = i;
        }
    }
    if (best >= 0) {
        return best;
    }
    return oldest >= 0 && t - w->t[oldest] >= cfg->gap_us ? oldest : -1;
}

bool watch_add(watch_t *w, const watch_cfg_t *cfg, int64_t t, int64_t not_before, watch_out_t *out)
{
    memset(out, 0, sizeof(*out));
    const int now = w->next;
    w->t[now] = t;
    w->next = (now + 1) % WATCH_KEEP;
    const int ref = t >= not_before ? pick(w, cfg, now, t, not_before) : -1;
    if (ref < 0) {
        no_votes(w); // the head moved, or a new start
        return false;
    }
    out->ref_t = w->t[ref];
    const uint8_t *a = w->mem + (size_t)now * WATCH_CELLS;
    const uint8_t *b = w->mem + (size_t)ref * WATCH_CELLS;
    // The change of the whole frame is taken away: the camera's own exposure
    // moves all the cells together.
    long sum = 0;
    for (int i = 0; i < WATCH_CELLS; i++) {
        sum += a[i] - b[i];
    }
    const int mean = (int)(sum / WATCH_CELLS);
    long wx = 0, wy = 0, weight = 0, all = 0;
    for (int i = 0; i < WATCH_CELLS; i++) {
        const int d = abs(a[i] - b[i] - mean);
        all += d;
        if (d > cfg->diff) {
            out->cells++;
            wx += (long)(d - cfg->diff) * (i % WATCH_COLS);
            wy += (long)(d - cfg->diff) * (i / WATCH_COLS);
            weight += d - cfg->diff;
        }
    }
    out->noise100 = (int)(all * 100 / WATCH_CELLS);
    if (weight) {
        out->x = (float)wx / weight;
        out->y = (float)wy / weight;
    }
    // The vote.
    for (int i = WATCH_VOTES - 1; i > 0; i--) {
        w->hit[i] = w->hit[i - 1];
        w->hx[i] = w->hx[i - 1];
        w->hy[i] = w->hy[i - 1];
    }
    w->hit[0] = out->cells >= cfg->min_cells && out->cells <= cfg->max_cells;
    w->hx[0] = out->x;
    w->hy[0] = out->y;
    if (!w->hit[0]) {
        return false;
    }
    int agree = 0;
    for (int i = 0; i < WATCH_VOTES; i++) {
        if (w->hit[i] && fabsf(w->hx[i] - out->x) <= cfg->near &&
            fabsf(w->hy[i] - out->y) <= cfg->near) {
            agree++;
        }
    }
    if (agree < cfg->need) {
        return false;
    }
    no_votes(w);
    out->moved = true;
    return true;
}
