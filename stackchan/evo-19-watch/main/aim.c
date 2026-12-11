// aim: see aim.h.
#include "aim.h"

#include <math.h>
#include <stddef.h>

// alpha 0.5, beta 0.1: at 12 finds per second, a 2-degree jump of the box
// moves the angle 1 degree and the speed 2.4 degrees per second, and a face
// that starts to move is followed within about 3 finds.
// max_rate 60: a person who walks past at 1 m goes at about 60 degrees per
// second; more than that is noise.
// gate 8 degrees + 40 per second: the camera sees 42 degrees across, and two
// people side by side at 1.5 m are about 20 degrees apart.
// bigger 1.5 x for 6 finds (half a second): a second person must come clearly
// closer and stay there. miss 3 finds: a quarter of a second.
const aim_cfg_t aim_default = {
    .alpha = 0.5f,
    .beta = 0.1f,
    .max_rate = 60.0f,
    .gate_deg = 8.0f,
    .gate_rate = 40.0f,
    .bigger_ratio = 1.5f,
    .bigger_finds = 6,
    .miss_finds = 3,
    .lost_us = 1000 * 1000,
};

void aim_reset(aim_t *a)
{
    *a = (aim_t){0};
}

static int biggest(const aim_face_t *faces, int n)
{
    int best = 0;
    for (int i = 1; i < n; i++) {
        if (faces[i].w > faces[best].w) {
            best = i;
        }
    }
    return best;
}

// Start to follow this face: its angle as it is, no speed yet.
static int start(aim_t *a, const aim_face_t *f, int index, int64_t t)
{
    *a = (aim_t){.on = true, .t = t, .x = {f->yaw, f->pitch}, .w = f->w};
    return index;
}

int aim_update(aim_t *a, const aim_cfg_t *cfg, const aim_face_t *faces, int n, int64_t t)
{
    if (a->on && t - a->t > cfg->lost_us) {
        a->on = false; // too long ago: whoever is there now is a new face
    }
    if (n <= 0) {
        if (a->on) {
            a->misses++;
            a->bigger = 0; // "in a row" means with our face in each find
        }
        return -1;
    }
    if (!a->on) {
        const int i = biggest(faces, n);
        return start(a, &faces[i], i, t);
    }
    const float dt = (t - a->t) / 1e6f;
    if (dt <= 0.001f) {
        return -1; // the same frame again, or an older one
    }
    // Where we expect our face, and the find nearest to that.
    const float px = a->x[0] + a->v[0] * dt, py = a->x[1] + a->v[1] * dt;
    int near = -1;
    float near_d = 0;
    for (int i = 0; i < n; i++) {
        const float d = hypotf(faces[i].yaw - px, faces[i].pitch - py);
        if (near < 0 || d < near_d) {
            near = i;
            near_d = d;
        }
    }
    if (near_d > cfg->gate_deg + cfg->gate_rate * dt) {
        // None of them is ours. After a few such finds, take the biggest.
        a->bigger = 0;
        if (++a->misses >= cfg->miss_finds) {
            const int i = biggest(faces, n);
            return start(a, &faces[i], i, t);
        }
        return -1;
    }
    a->misses = 0;
    // A much bigger face (a person who came closer) takes over, if it stays.
    const int big = biggest(faces, n);
    if (big != near && faces[big].w > cfg->bigger_ratio * faces[near].w) {
        if (++a->bigger >= cfg->bigger_finds) {
            return start(a, &faces[big], big, t);
        }
    } else {
        a->bigger = 0;
    }
    // The alpha-beta filter, on each axis.
    const float z[2] = {faces[near].yaw, faces[near].pitch}, p[2] = {px, py};
    for (int k = 0; k < 2; k++) {
        const float r = z[k] - p[k];
        a->x[k] = p[k] + cfg->alpha * r;
        a->v[k] = fminf(fmaxf(a->v[k] + cfg->beta / dt * r, -cfg->max_rate), cfg->max_rate);
    }
    a->t = t;
    a->w = faces[near].w;
    return near;
}

bool aim_at(const aim_t *a, int64_t t, float max_lead_s, float *yaw, float *pitch)
{
    if (!a->on) {
        return false;
    }
    const float lead = fminf(fmaxf((t - a->t) / 1e6f, 0.0f), max_lead_s);
    *yaw = a->x[0] + a->v[0] * lead;
    *pitch = a->x[1] + a->v[1] * lead;
    return true;
}
