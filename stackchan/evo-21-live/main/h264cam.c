// Build options that cut what a single-camera, single-core encoder does not need.
#define H264E_SVC_API        0
#define H264E_MAX_THREADS    0
#define MAX_LONG_TERM_FRAMES 1
#define H264E_ENABLE_DENOISE 0
#define MINIH264_IMPLEMENTATION
#include "third_party/minih264/minih264e.h"
#include "h264cam.h"
#include <string.h>

static void fill_params(const h264cam_config_t *c, H264E_create_param_t *p)
{
    memset(p, 0, sizeof(*p));
    p->width = c->width;
    p->height = c->height;
    p->gop = c->gop;
    p->const_input_flag = 0; // the input frame is reused as scratch: saves one frame of RAM
}

int h264cam_sizeof(const h264cam_config_t *cfg, int *persist, int *scratch, int *frame)
{
    H264E_create_param_t p;
    fill_params(cfg, &p);
    *frame = cfg->width * cfg->height * 3 / 2;
    return H264E_sizeof(&p, persist, scratch);
}

int h264cam_init(h264cam_t *h, const h264cam_config_t *cfg, void *persist, void *scratch,
                 uint8_t *frame)
{
    H264E_create_param_t p;
    fill_params(cfg, &p);
    h->cfg = *cfg;
    h->enc = persist;
    h->scratch = scratch;
    h->yuv = frame;
    h->uv = frame + cfg->width * cfg->height;
    h->force_key = 0;
    return H264E_init((H264E_persist_t *)persist, &p);
}

void h264cam_load_yuyv(h264cam_t *h, const uint8_t *src)
{
    int w = h->cfg.width, ht = h->cfg.height, pw = w;
    uint8_t *y = h->yuv, *u = h->uv, *v = u + w * ht / 4;
    for (int r = 0; r < ht; r += 2) {
        const uint8_t *s0 = src + r * w * 2, *s1 = s0 + w * 2;
        uint8_t *y0 = y + r * pw, *y1 = y0 + pw;
        uint8_t *uu = u + (r / 2) * (pw / 2), *vv = v + (r / 2) * (pw / 2);
        for (int c = 0; c < w; c += 2) {
            y0[c] = s0[0];
            y0[c + 1] = s0[2];
            y1[c] = s1[0];
            y1[c + 1] = s1[2];
            *uu++ = (uint8_t)((s0[1] + s1[1] + 1) >> 1);
            *vv++ = (uint8_t)((s0[3] + s1[3] + 1) >> 1);
            s0 += 4;
            s1 += 4;
        }
    }
}

int h264cam_encode(h264cam_t *h, uint8_t **out, int *len)
{
    const h264cam_config_t *c = &h->cfg;
    H264E_run_param_t r;
    memset(&r, 0, sizeof(r));
    r.encode_speed = c->speed;
    r.qp_min = r.qp_max = c->qp;
    if (h->force_key) {
        h->force_key = 0;
        r.frame_type = H264E_FRAME_TYPE_KEY;
    }
    H264E_io_yuv_t io;
    io.yuv[0] = h->yuv;
    io.yuv[1] = h->uv;
    io.yuv[2] = io.yuv[1] + c->width * c->height / 4;
    io.stride[0] = c->width;
    io.stride[1] = io.stride[2] = c->width / 2;
    return H264E_encode((H264E_persist_t *)h->enc, (H264E_scratch_t *)h->scratch, &r, &io, out,
                        len);
}
