// icons: see icons.h.
#include "icons.h"
#include <math.h>
#include "gfx.h"

#define SUN    C_AMBER
#define MOON   GFX_RGB(0xEC, 0xE6, 0xC4)
#define CLOUD  GFX_RGB(0xC9, 0xD0, 0xD9) // a white cloud, on a dark screen
#define CLOUD2 GFX_RGB(0x6E, 0x78, 0x86) // a dark one
#define FOG    GFX_RGB(0x9A, 0xA3, 0xAF)

static int px(float v)
{
    return (int)lroundf(v);
}

static void sun(float cx, float cy, float r, float ray)
{
    gfx_circle(px(cx), px(cy), px(r), SUN);
    const int t = r >= 9 ? 3 : 2;
    for (int i = 0; i < 8; i++) {
        const float a = (float)i * (float)M_PI / 4.0f, c = cosf(a), s = sinf(a);
        gfx_line(px(cx + (r + 3) * c), px(cy + (r + 3) * s), px(cx + (r + 3 + ray) * c),
                 px(cy + (r + 3 + ray) * s), t, SUN);
    }
}

// A crescent: a disc with a bite of the background's color.
static void moon(float cx, float cy, float r, uint16_t bg)
{
    gfx_circle(px(cx), px(cy), px(r), MOON);
    gfx_circle(px(cx + r * 0.45f), px(cy - r * 0.32f), px(r * 0.82f), bg);
}

// A cloud w wide and about 0.6 w high, centered on (cx, cy).
static void cloud_shape(float cx, float cy, float w, uint16_t c)
{
    const float h = w * 0.34f;
    gfx_rrect(px(cx - w / 2), px(cy + w * 0.31f - h), px(w), px(h), px(h / 2), c);
    gfx_circle(px(cx - w * 0.17f), px(cy - w * 0.02f), px(w * 0.20f), c);
    gfx_circle(px(cx + w * 0.10f), px(cy - w * 0.08f), px(w * 0.27f), c);
}

// With a thin edge of the background around it, so it stands out from what
// is behind (the sun, another cloud).
static void cloud(float cx, float cy, float w, uint16_t c, uint16_t bg)
{
    cloud_shape(cx, cy, w + 5, bg);
    cloud_shape(cx, cy, w, c);
}

static void sun_or_moon(float cx, float cy, float r, float ray, bool night, uint16_t bg)
{
    if (night) {
        moon(cx, cy, r * 1.25f, bg);
    } else {
        sun(cx, cy, r, ray);
    }
}

// n things falling from a cloud: drops (slanted lines), flakes (dots).
static void falling(float cx, float y, float s, int n, bool flakes, uint16_t c)
{
    const int t = s >= 48 ? 3 : 2;
    for (int i = 0; i < n; i++) {
        const float x = cx + ((float)i - (float)(n - 1) / 2.0f) * s * 0.2f;
        if (flakes) {
            gfx_circle(px(x), px(y + s * 0.06f + (i % 2 ? s * 0.08f : 0)), t, c);
        } else {
            gfx_line(px(x + s * 0.04f), px(y), px(x - s * 0.04f), px(y + s * 0.15f), t, c);
        }
    }
}

void icon_weather(int icx, int icy, int size, wx_icon_t icon, uint16_t bg)
{
    const float s = (float)size, cx = (float)icx, cy = (float)icy;
    switch (icon.sky) {
        case WX_CLEAR:
            sun_or_moon(cx, cy, s * 0.22f, s * 0.11f, icon.night, bg);
            break;
        case WX_FEW:
            sun_or_moon(cx - s * 0.08f, cy - s * 0.08f, s * 0.20f, s * 0.09f, icon.night, bg);
            cloud(cx + s * 0.15f, cy + s * 0.19f, s * 0.50f, CLOUD, bg);
            break;
        case WX_PARTLY:
            sun_or_moon(cx - s * 0.17f, cy - s * 0.15f, s * 0.17f, s * 0.08f, icon.night, bg);
            cloud(cx + s * 0.06f, cy + s * 0.10f, s * 0.72f, CLOUD, bg);
            break;
        case WX_CLOUDY:
            cloud(cx + s * 0.14f, cy - s * 0.10f, s * 0.58f, CLOUD2, bg);
            cloud(cx - s * 0.05f, cy + s * 0.09f, s * 0.72f, CLOUD, bg);
            break;
        case WX_OVERCAST:
            cloud(cx, cy, s * 0.84f, CLOUD2, bg);
            break;
        case WX_DRIZZLE:
            cloud(cx, cy - s * 0.12f, s * 0.76f, CLOUD, bg);
            falling(cx, cy + s * 0.22f, s, 2, false, C_BLUE);
            break;
        case WX_RAIN:
            cloud(cx, cy - s * 0.12f, s * 0.76f, CLOUD2, bg);
            falling(cx, cy + s * 0.22f, s, 3, false, C_BLUE);
            break;
        case WX_SNOW:
            cloud(cx, cy - s * 0.12f, s * 0.76f, CLOUD, bg);
            falling(cx, cy + s * 0.22f, s, 3, true, C_WHITE);
            break;
        case WX_STORM: {
            cloud(cx, cy - s * 0.12f, s * 0.76f, CLOUD2, bg);
            const int t = size >= 48 ? 3 : 2;
            gfx_line(px(cx + s * 0.05f), px(cy + s * 0.14f), px(cx - s * 0.06f), px(cy + s * 0.28f),
                     t, SUN);
            gfx_line(px(cx - s * 0.06f), px(cy + s * 0.28f), px(cx + s * 0.05f), px(cy + s * 0.28f),
                     t, SUN);
            gfx_line(px(cx + s * 0.05f), px(cy + s * 0.28f), px(cx - s * 0.04f), px(cy + s * 0.42f),
                     t, SUN);
            break;
        }
        case WX_HAZE:
            sun(cx, cy - s * 0.12f, s * 0.16f, s * 0.07f);
            __attribute__((fallthrough)); // the same lines under it
        case WX_FOG: {
            const int t = size >= 48 ? 4 : size >= 30 ? 3 : 2;
            const float top = icon.sky == WX_HAZE ? cy + s * 0.20f : cy - s * 0.22f;
            const int n = icon.sky == WX_HAZE ? 2 : 4;
            for (int i = 0; i < n; i++) {
                const float w = i % 2 ? s * 0.26f : s * 0.36f, y = top + (float)i * s * 0.15f;
                gfx_line(px(cx - w), px(y), px(cx + w), px(y), t, FOG);
            }
            break;
        }
        default: // not known: a quiet dash
            gfx_line(px(cx - s * 0.12f), icy, px(cx + s * 0.12f), icy, 3, C_BAND);
            break;
    }
}

// ---- the cards ----

void icon_sky(int icx, int icy, int size, uint16_t c, uint16_t bg)
{
    const float cx = (float)icx, cy = (float)icy, s = (float)size / 28.0f;
    const int t = px(2 * s) < 2 ? 2 : px(2 * s);
    // The sun with its rays, up and to the left, and a cloud in front of it.
    const float sx = cx - 4 * s, sy = cy - 4 * s;
    gfx_circle(px(sx), px(sy), px(5 * s), c);
    for (int i = 0; i < 8; i++) {
        const float a = (float)i * 0.7854f, co = cosf(a), si = sinf(a);
        gfx_line(px(sx + 8 * s * co), px(sy + 8 * s * si), px(sx + 10 * s * co),
                 px(sy + 10 * s * si), t, c);
    }
    cloud(cx + 3 * s, cy + 4 * s, 20 * s, c, bg);
}

void icon_bus(int icx, int icy, int size, uint16_t c, uint16_t bg)
{
    const float cx = (float)icx, cy = (float)icy, s = (float)size / 28.0f;
    // The body, its window, the lights and the wheels under it.
    gfx_rrect(px(cx - 10 * s), px(cy - 12 * s), px(20 * s), px(21 * s), px(4 * s), c);
    gfx_rrect(px(cx - 7 * s), px(cy - 8 * s), px(14 * s), px(9 * s), px(2 * s), bg);
    gfx_circle(px(cx - 6 * s), px(cy + 5 * s), px(1.6f * s), bg);
    gfx_circle(px(cx + 6 * s), px(cy + 5 * s), px(1.6f * s), bg);
    gfx_rrect(px(cx - 9 * s), px(cy + 8 * s), px(5 * s), px(5 * s), px(1.5f * s), c);
    gfx_rrect(px(cx + 4 * s), px(cy + 8 * s), px(5 * s), px(5 * s), px(1.5f * s), c);
}

void icon_plug(int icx, int icy, int size, uint16_t c, uint16_t bg)
{
    (void)bg;
    const float cx = (float)icx, cy = (float)icy, s = (float)size / 28.0f;
    const int t = px(3 * s) < 2 ? 2 : px(3 * s);
    // Two pins, a body with a round end, and the cable.
    gfx_line(px(cx - 4 * s), px(cy - 11 * s), px(cx - 4 * s), px(cy - 5 * s), t, c);
    gfx_line(px(cx + 4 * s), px(cy - 11 * s), px(cx + 4 * s), px(cy - 5 * s), t, c);
    gfx_rrect(px(cx - 9 * s), px(cy - 6 * s), px(18 * s), px(8 * s), px(2 * s), c);
    gfx_circle(px(cx), px(cy), px(9 * s), c);
    gfx_rect(px(cx - 10 * s), px(cy - 14 * s), px(20 * s), px(8 * s) - t / 2,
             bg); // not above the body
    gfx_line(px(cx - 4 * s), px(cy - 11 * s), px(cx - 4 * s), px(cy - 5 * s), t, c);
    gfx_line(px(cx + 4 * s), px(cy - 11 * s), px(cx + 4 * s), px(cy - 5 * s), t, c);
    gfx_line(px(cx), px(cy + 9 * s), px(cx), px(cy + 12 * s), t, c);
}

void icon_photo(int icx, int icy, int size, uint16_t c, uint16_t bg)
{
    const float cx = (float)icx, cy = (float)icy, s = (float)size / 28.0f;
    const int t = px(2 * s) < 2 ? 2 : px(2 * s);
    // A frame, a sun and two hills.
    gfx_rrect(px(cx - 12 * s), px(cy - 10 * s), px(24 * s), px(20 * s), px(4 * s), c);
    gfx_rrect(px(cx - 12 * s) + t, px(cy - 10 * s) + t, px(24 * s) - 2 * t, px(20 * s) - 2 * t,
              px(2 * s), bg);
    gfx_circle(px(cx + 5 * s), px(cy - 4 * s), px(2.2f * s), c);
    gfx_line(px(cx - 8 * s), px(cy + 5 * s), px(cx - 3 * s), px(cy - 1 * s), t, c);
    gfx_line(px(cx - 3 * s), px(cy - 1 * s), px(cx + 1 * s), px(cy + 4 * s), t, c);
    gfx_line(px(cx + 1 * s), px(cy + 4 * s), px(cx + 4 * s), px(cy + 1 * s), t, c);
    gfx_line(px(cx + 4 * s), px(cy + 1 * s), px(cx + 8 * s), px(cy + 5 * s), t, c);
}

void icon_battery(int icx, int icy, int size, int percent, uint16_t c, uint16_t fill, uint16_t bg)
{
    // The cell, its cap on the right, and inside it a bar as long as the charge.
    const int cap = size / 10 < 2 ? 2 : size / 10, w = size - cap, h = size * 12 / 22;
    const int x = icx - size / 2, y = icy - h / 2, t = size < 30 ? 2 : 3;
    gfx_rrect(x, y, w, h, t + 1, c);
    gfx_rrect(x + w - 1, y + h / 4, cap + 1, h - 2 * (h / 4), 1, c);
    gfx_rrect(x + t, y + t, w - 2 * t, h - 2 * t, 1, bg);
    const int room = w - 2 * t - 2;
    percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    const int bar = percent == 0                      ? 0
                    : (room * percent + 99) / 100 < 2 ? 2
                                                      : (room * percent + 99) / 100;
    if (bar > 0) {
        gfx_rect(x + t + 1, y + t + 1, bar, h - 2 * t - 2, fill);
    }
}
