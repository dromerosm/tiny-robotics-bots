// Timers, in two pages; swipe up or down to change.
//
// New: eight usual times as buttons (one tap starts the timer), and a
// selector for any other: tap the line to jump to a multiple of 5 minutes,
// minus and plus move it by one, Start starts it.
//
// Running: the timers that count down, the one that ends first at the top,
// each with a red button that stops it.
//
// A started timer takes you back to the rest screen, where it counts down.
#include <stdio.h>
#include "esp_timer.h"
#include "gfx.h"
#include "sound.h"
#include "timers.h"
#include "ui.h"

static const int presets[] = {3, 5, 8, 10, 12, 18, 25, 45}; // minutes
#define PRESETS ((int)(sizeof(presets) / sizeof(presets[0])))
#define GRID_Y  64
#define GRID_W  70
#define GRID_H  38

// The selector: a line from 0 to LINE_MAX minutes, and a row with minus, the
// value, plus and Start.
#define LINE_X0  16
#define LINE_X1  304
#define LINE_Y   160
#define LINE_MAX 120
#define ROW_Y    188
#define ROW_H    44
#define MINUS_X  8
#define PLUS_X   164
#define PM_W     52
#define START_X  228
#define START_W  84

// The Running page: one row for each timer.
#define RUN_Y  64
#define RUN_H  58 // 50 of row and 8 of gap
#define STOP_X 256
#define STOP_W 56

static int page;          // 0 New, 1 Running
static int selected = 15; // the selector's minutes, kept while the board is on
static int64_t drawn_at;

void app_timers_page(int p)
{
    page = p ? 1 : 0;
}

static int grid_x(int i)
{
    return 8 + (i % 4) * (GRID_W + 8);
}

static int grid_y(int i)
{
    return GRID_Y + (i / 4) * (GRID_H + 6);
}

static void dots(void)
{
    for (int i = 0; i < 2; i++) {
        gfx_circle(286 + i * 16, 28, 4, i == page ? C_BLUE : C_INK2);
    }
}

// ---- the New page ----

static int line_x(int minutes)
{
    return LINE_X0 + (LINE_X1 - LINE_X0) * (minutes > LINE_MAX ? LINE_MAX : minutes) / LINE_MAX;
}

static void draw_selector(void)
{
    gfx_rect(0, LINE_Y - 12, GFX_W, GFX_H - LINE_Y + 12, C_BG);
    gfx_rrect(LINE_X0, LINE_Y - 2, LINE_X1 - LINE_X0, 4, 2, C_BAND);
    gfx_rrect(LINE_X0, LINE_Y - 2, line_x(selected) - LINE_X0, 4, 2, C_BLUE);
    for (int m = 30; m <= LINE_MAX; m += 30) {
        char n[8];
        snprintf(n, sizeof(n), "%d", m);
        gfx_text_center(line_x(m) - (m == LINE_MAX ? 8 : 0), LINE_Y + 9, 1, C_INK2, -1, n);
    }
    gfx_circle(line_x(selected), LINE_Y, 8, C_BLUE);
    gfx_circle(line_x(selected), LINE_Y, 3, C_BG);

    const int cy = ROW_Y + ROW_H / 2;
    ui_pill(MINUS_X, ROW_Y, PM_W, ROW_H, C_BAND);
    gfx_line(MINUS_X + PM_W / 2 - 8, cy, MINUS_X + PM_W / 2 + 8, cy, 4, C_INK);
    ui_pill(PLUS_X, ROW_Y, PM_W, ROW_H, C_BAND);
    gfx_line(PLUS_X + PM_W / 2 - 8, cy, PLUS_X + PM_W / 2 + 8, cy, 4, C_INK);
    gfx_line(PLUS_X + PM_W / 2, cy - 8, PLUS_X + PM_W / 2, cy + 8, 4, C_INK);
    char n[8];
    snprintf(n, sizeof(n), "%d", selected);
    const int mid = (MINUS_X + PM_W + PLUS_X) / 2;
    gfx_text_center(mid, ROW_Y, 4, C_INK, -1, n);
    gfx_text_center(mid, ROW_Y + 32, 1, C_INK2, -1, "min");
    ui_button(START_X, ROW_Y, START_W, ROW_H, "Start", false);
}

static void draw_new(void)
{
    for (int i = 0; i < PRESETS; i++) {
        char n[8];
        snprintf(n, sizeof(n), "%d", presets[i]);
        ui_pill(grid_x(i), grid_y(i), GRID_W, GRID_H, C_BAND);
        gfx_text_center(grid_x(i) + GRID_W / 2, grid_y(i) + 3, 4, C_INK, -1, n);
    }
    draw_selector();
}

// ---- the Running page ----

static void draw_running(void)
{
    gfx_rect(0, UI_HEADER_H, GFX_W, GFX_H - UI_HEADER_H, C_BG);
    int slots[TIMERS_MAX];
    const int n = timers_running(slots);
    if (n == 0) {
        gfx_text_center(GFX_W / 2, 124, 2, C_INK2, -1, "No timer is running");
        return;
    }
    const int64_t now_ms = ui_now_ms();
    for (int i = 0; i < n; i++) {
        const int y = RUN_Y + i * RUN_H;
        ui_timer_row(8, y, STOP_X - 16, RUN_H - 8, timers_left_s(slots[i], now_ms),
                     timers_get(slots[i])->minutes);
        // Stop: a white cross on red.
        const int cx = STOP_X + STOP_W / 2, cy = y + (RUN_H - 8) / 2;
        gfx_rrect(STOP_X, y, STOP_W, RUN_H - 8, 12, C_RED);
        gfx_line(cx - 7, cy - 7, cx + 7, cy + 7, 4, C_WHITE);
        gfx_line(cx - 7, cy + 7, cx + 7, cy - 7, 4, C_WHITE);
    }
}

// ---- the app ----

static void draw(void)
{
    gfx_fill(C_BG);
    ui_header(page ? "Running" : "Timer");
    dots();
    if (page) {
        draw_running();
    } else {
        draw_new();
    }
    gfx_flush_all();
    drawn_at = esp_timer_get_time();
}

static void enter(void)
{
    draw();
}

static void tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (page == 1 && now - drawn_at > 250000) { // the countdowns
        drawn_at = now;
        draw_running();
        gfx_flush(UI_HEADER_H, GFX_H - UI_HEADER_H);
    }
}

// Start a timer and go back to the rest screen, where it counts down. With
// three already running, show them instead.
static void start(int minutes)
{
    if (timers_start(minutes, ui_now_ms()) >= 0) {
        sound_click();
        ui_home();
    } else {
        sound_beep(400, 200);
        page = 1;
        draw();
    }
}

static void touch(ui_event_t e, int x, int y)
{
    if (e == UI_SWIPE_UP || e == UI_SWIPE_DOWN) {
        if (page == (e == UI_SWIPE_UP)) {
            return; // the last page, or the first
        }
        page = !page;
        sound_click();
        draw();
        return;
    }
    if (e != UI_TAP) {
        return; // a swipe to the side must not start or stop a timer
    }
    if (page == 1) {
        int slots[TIMERS_MAX];
        const int n = timers_running(slots);
        const int i = (y - RUN_Y) / RUN_H;
        if (y >= RUN_Y && i < n && x >= STOP_X - 8) {
            timers_cancel(slots[i]);
            sound_click();
            draw_running();
            gfx_flush(UI_HEADER_H, GFX_H - UI_HEADER_H);
        }
        return;
    }
    for (int i = 0; i < PRESETS; i++) {
        if (ui_hit(x, y, grid_x(i) - 4, grid_y(i) - 3, GRID_W + 8, GRID_H + 6)) {
            start(presets[i]);
            return;
        }
    }
    if (y >= LINE_Y - 12 && y < ROW_Y - 6) { // the line: the nearest 5 minutes
        const int m = (x - LINE_X0) * LINE_MAX / (LINE_X1 - LINE_X0);
        selected = (m + 2) / 5 * 5;
        selected = selected < 5 ? 5 : selected > LINE_MAX ? LINE_MAX : selected;
    } else if (y >= ROW_Y - 6 && ui_hit(x, y, MINUS_X, ROW_Y - 6, PM_W + 8, ROW_H + 14)) {
        selected = selected > TIMER_MIN_MINUTES ? selected - 1 : selected;
    } else if (y >= ROW_Y - 6 && ui_hit(x, y, PLUS_X - 8, ROW_Y - 6, PM_W + 16, ROW_H + 14)) {
        selected = selected < TIMER_MAX_MINUTES ? selected + 1 : selected;
    } else if (y >= ROW_Y - 6 && x >= START_X - 8) {
        start(selected);
        return;
    } else {
        return;
    }
    sound_click();
    draw_selector();
    gfx_flush(LINE_Y - 12, GFX_H - LINE_Y + 12);
}

const app_t app_timers = {.name = "timers", .enter = enter, .tick = tick, .touch = touch};
