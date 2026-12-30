// ui_draw: the pieces every app draws with: the header band, buttons and the
// big times. Only gfx in here, so the screens can also be drawn on a
// computer.
#include <stdio.h>
#include <string.h>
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

void ui_page_dots(int page, int pages)
{
    for (int i = 0; i < pages; i++) {
        gfx_circle(300, UI_HEADER_H / 2 - (pages - 1) * 8 + i * 16, 4, i == page ? C_BLUE : C_INK2);
    }
}

bool ui_page_dots_hit(int x, int y)
{
    return x >= 278 && y < UI_HEADER_H;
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

void ui_dots(int index)
{
    const int y = 232, gap = 14, x0 = GFX_W / 2 - gap * (CARD_COUNT - 1) / 2;
    gfx_rect(0, UI_CARD_BOTTOM + 2, GFX_W, GFX_H - UI_CARD_BOTTOM - 2, C_BG);
    for (int i = 0; i < CARD_COUNT; i++) {
        gfx_circle(x0 + i * gap, y, i == index ? 3 : 2, i == index ? C_INK : C_BAND);
    }
}

void ui_text_right(int xr, int y, int scale, uint16_t fg, const char *text)
{
    gfx_text(xr - gfx_text_width(scale, text), y, scale, fg, -1, text);
}

void ui_text_fit(int x, int y, int scale, uint16_t fg, const char *text, int max_w)
{
    char cut[64];
    snprintf(cut, sizeof(cut) - 2, "%s", text); // room for the two dots
    size_t n = strlen(cut);
    while (n > 1 && gfx_text_width(scale, cut) > max_w) {
        // One character less (and no space before the dots), then ".."
        n--;
        while (n > 1 && cut[n - 1] == ' ') {
            n--;
        }
        strcpy(cut + n, "..");
    }
    gfx_text(x, y, scale, fg, -1, cut);
}

void ui_card_title(const char *title, const char *note, uint16_t note_color)
{
    gfx_rect(0, 0, GFX_W, UI_CARD_TOP, C_BG);
    gfx_text(14, 11, 2, C_INK, -1, title);
    ui_text_right(GFX_W - 14, 11, 2, note_color, note);
}

void ui_message(const char *line1, const char *line2)
{
    const int mid = (UI_CARD_TOP + UI_CARD_BOTTOM) / 2;
    gfx_text_center(GFX_W / 2, mid - (line2[0] ? 20 : 8), 2, C_INK, -1, line1);
    gfx_text_center(GFX_W / 2, mid + 6, 2, C_INK2, -1, line2);
}

void ui_day_name(const char *date, const char *today, char *out, size_t size)
{
    static const char *const days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const int shift[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    int y, m, d;
    if (sscanf(date, "%d-%d-%d", &y, &m, &d) != 3 || m < 1 || m > 12 || d < 1 || d > 31) {
        snprintf(out, size, "-");
        return;
    }
    if (today && !strcmp(date, today)) {
        snprintf(out, size, "Today");
        return;
    }
    y -= m < 3; // Sakamoto's way to the day of the week
    const int w = ((y + y / 4 - y / 100 + y / 400 + shift[m - 1] + d) % 7 + 7) % 7;
    snprintf(out, size, "%s %d", days[w], d);
}
