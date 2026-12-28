// ui_draw: the pieces every app draws with: the header band, buttons and the
// big times. Only gfx in here, so the screens can also be drawn on a
// computer.
#include <stdio.h>
#include "gfx.h"
#include "ui.h"

bool ui_hit(int x, int y, int bx, int by, int bw, int bh)
{
    return x >= bx && x < bx + bw && y >= by && y < by + bh;
}

void ui_button(int x, int y, int w, int h, const char *label, bool pressed)
{
    gfx_rrect(x, y, w, h, 8, pressed ? C_PALE : C_BLUE);
    gfx_text_center(x + w / 2, y + (h - 16) / 2, 2, C_WHITE, -1, label);
}

void ui_pill(int x, int y, int w, int h, uint16_t c)
{
    gfx_rrect(x, y, w, h, 12, c);
}

void ui_header(const char *title)
{
    gfx_rect(0, 0, GFX_W, UI_HEADER_H, C_BAND);
    // The back arrow: a blue chevron.
    gfx_line(34, 14, 20, 28, 5, C_BLUE);
    gfx_line(20, 28, 34, 42, 5, C_BLUE);
    gfx_text_center(GFX_W / 2, 14, 4, C_INK, -1, title);
}

void ui_time(int cx, int y, bool big, uint16_t fg, const char *text)
{
    gfx_text_center(cx, y, big ? 12 : 6, fg, -1, text);
}

void ui_timer_row(int x, int y, int w, int h, int left_s, int minutes)
{
    char text[28];
    ui_pill(x, y, w, h, C_BAND);
    // The big digits while they fit: a row is narrow for "119:30".
    const int scale = h >= 52 && left_s < 100 * 60 ? 6 : 4;
    // The digits sit in the upper part of their text box: 3 or 2 rows down
    // puts them in the middle of the row.
    const int ty = y + (h - 8 * scale) / 2 + (scale == 6 ? 3 : 2);
    snprintf(text, sizeof(text), "%d:%02d", left_s / 60, left_s % 60);
    gfx_text(x + 16, ty, scale, C_AMBER, -1, text);
    snprintf(text, sizeof(text), "%d min", minutes);
    gfx_text(x + w - 16 - gfx_text_width(2, text), y + (h - 16) / 2, 2, C_INK2, -1, text);
}
