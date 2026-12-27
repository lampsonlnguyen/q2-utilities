/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef UTILITIES_APP_H
#define UTILITIES_APP_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "extra_tools.h"
#include "currency.h"

enum { WIDTH = 375, HEIGHT = 320, TASK_LIMIT = 32, TASK_LENGTH = 140, LAP_LIMIT = 4 };

enum screen { HOME, STOPWATCH, CALENDAR, TODO, CALCULATOR, WORLD_CLOCK, WC_DETAIL, EDIT_TASK, TASK_ACTIONS, WC_MAP,
              POMODORO, METRONOME, COUNTDOWN,
              CONVERTER, RANDOMIZER, DATE_CALC, ENGINEERING, EVENT_COUNTER, BINARY, CURRENCY, RINGTONE, CAL_SETTINGS, CAL_AGENDA };

enum { CONFIRM_NONE, CONFIRM_DELETE, CONFIRM_DISCONNECT, CONFIRM_RESET, CONFIRM_CITY };

struct task {
    bool done;
    char text[TASK_LENGTH + 1];
};

struct app {
    enum screen screen;
    int focus, home_focus, wheel, wheel_units;
    int64_t wheel_at;
    bool quit;
    bool still; /* Q2 Pod's Reduce Motion: nothing moves by itself */
    int touch_button, touch_y, touch_top;
    int finger_x, finger_y; /* where the finger was last */
    bool touch_turned; /* it has turned a number: it is no tap any more */
    int touch_steps; /* actual movement since touch-down, excluding travel past a limit */
    int list_top; /* To-Do List, World Clock: the first row shown */
    int list_shift; /* and how much of it a finger has moved out of the list */
    int confirm; /* what the pop-up asks, confirm_act on the act rather than Cancel */
    bool confirm_act;
    int64_t confirm_at; /* when it was asked */
    int64_t rolled_until; /* Random Generator: when the last roll comes to rest */
    struct {
        ConverterState keys; /* its kind is not used */
        CurrencyRates rates;
        int status;   /* enum currency_fetch: busy, or how the last one ended */
        bool request; /* Refresh was pressed */
    } currency;
    bool tool_edit; /* the wheel turns the chosen card's value; how many steps in a row were fast */
    int tool_run;
    int64_t tool_at;
    int stopwatch_mode;
    bool running;
    int64_t started, elapsed, laps[LAP_LIMIT], lap_mark; /* laps[]: newest first, each the time since the lap before */
    unsigned lap_count;
    int calendar_request, calendar_status, calendar_day, calendar_page;
    unsigned calendar_counts[32];
    char calendar_agenda[6][160];
    unsigned calendar_agenda_count;
    bool calendar_saved; /* the card has what a sync brought */
    bool calendar_connected; /* the last clear answer: an error is none */
    bool calendar_auto;
    char calendar_url[512], calendar_last[128];
    int year, month; /* Calendar: month is zero-based (0 = January). */
    struct task tasks[TASK_LIMIT];
    int task_count, task_index;
    bool save_failed, load_failed;
    /* T9 editor (Q2's kb_default_t9 layout): case and 123 pages, and the
     * open multi-tap key, its letter index and when it was pressed. */
    bool t9_upper, t9_digits;
    int t9_last, t9_tap;
    int64_t t9_at;
    char draft[TASK_LENGTH + 1];
    const char *task_path;
    int wc_selected;
    int wc_count, wc_saved[64];
    char wc_unknown[512]; /* saved cities that this version does not have, a line each */
    bool wc_save_failed, wc_load_failed;
    int wc_map; /* Map picker: position in WC_MAP_ORDER (west to east) */
    double total;
    char op;
    bool entering, error;
    char number[32];
    bool timer_edit, timer_alarm, timer_started, timer_silent; /* silent: no ringtone is saved */
    int clip_start, clip_length, clip_duration, clip_focus, clip_request, clip_status;
    bool clip_edit;
    int clip_drag, clip_drag_offset;
    int clip_keys; /* the input socket, for a Return while a song opens; 0 for none */
    bool clip_wave_ready;
    char clip_path[512];
    unsigned char clip_wave[320];
    char clip_title[256];
    char clip_error[96];
    void (*show)(struct app *app); /* puts the page on the screen: before a slow save; NULL in most tests */
    ExtraTools extra;
};

void app_wheel_config(struct app *app, const char *config);
/* Random Generator: how long the picture stays as it is while a roll is on its way, 0 at rest. */
int app_rolling(const struct app *app, int64_t now);
void app_theme(const char *config, const char *card, const char *popup, int minute);
/* The time as Q2 Pod writes it, in 12 or 24 hours. */
void app_time(char *text, size_t size, int hour, int min);
void app_init(struct app *app, const char *task_path);
void calendar_load_view(struct app *app, const char *path);
/* Open a tool from the menu, on its main button. */
void app_open_tool(struct app *app, enum screen tool);
/* The stopwatch outlives the app: what a file keeps of it, and that read back (false: not one of ours). */
void stopwatch_write(const struct app *app, char *text, size_t size);
bool stopwatch_read(struct app *app, const char *text, int64_t now);
void app_open_calendar(struct app *app, const struct tm *today);
/* What was typed in the Calculator or a new task, set in a tool or selected in the Ringtone Editor, as a line of text; false
 * when there is nothing to keep. A damaged line is refused. */
bool typed_write(const struct app *app, char *text, size_t size);
void typed_read(struct app *app, char *text);
void app_input(struct app *app, const char *message, int64_t now, const struct tm *today);
/* Draw an opaque frame into a portrait framebuffer. Stride is in pixels.
 * utc is the current UTC epoch (seconds) for World Clock; today is the
 * device's local date, for the calendar and day rollover. */
void app_draw(struct app *app, uint32_t *pixels, unsigned stride, int64_t now, time_t utc, const struct tm *today);
/* The same for the main loop's two buffers in turn. While the Stopwatch or the Metronome runs, only the rows that move are
 * drawn again, once *whole frames were drawn in full: 2 after anything but the time has changed. */
void app_draw_running(struct app *app, uint32_t *pixels, unsigned stride, int64_t now, time_t utc, const struct tm *today, int *whole);

#endif
