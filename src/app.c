/* SPDX-License-Identifier: GPL-3.0-only */
#include "app.h"
#include "card_settle.h"
#include "q2_lang.h"
#include "font.h"
#include "look.h"
#include "worldclock.h"

#include <errno.h>
#include <fcntl.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define T(text) q2l_text(text)
#define F(format) q2l_format(format)
/* A word that means more than one thing in English: "clip:Start" has its own translation. */
static const char *word(const char *key)
{
    const char *text = q2l_text(key);
    return text == key ? strchr(key, ':') + 1 : text;
}
/* "December" of "month:": the group's name and the English one. */
static const char *named(const char *group, const char *english)
{
    char key[40];
    snprintf(key, sizeof key, "%s:%s", group, english);
    const char *text = q2l_text(key);
    return text == key ? english : text;
}
#define DOT " " GLYPH_DOT " " /* between a second line's parts, as Weather's */

static Look LOOK;
static Popup POPUP;

void app_theme(const char *config, const char *card, const char *popup, int minute)
{
    look_read(&LOOK, config, card, minute);
    look_popup(&POPUP, &LOOK, popup);
}

enum { RETURN_KEY = 170, CENTRE_KEY = 218, WHEEL_FINE = 16,
       WHEEL_DEFAULT = 28 * WHEEL_FINE, WHEEL_IDLE_MS = 1000, TOUCH_SLOP = 12, DOUBLE_TAP_MS = 400,
       /* Tiny world map (WC_MAP): equirectangular, lon -180..180 across,
        * lat 84..-58 down, so 1 degree is about 1 pixel each way. */
       WC_MAP_X = 6, WC_MAP_Y = 30, WC_MAP_W = 363, WC_MAP_H = 170,
       WC_MAP_LAT_TOP = 84, WC_MAP_LAT_SPAN = 142,
       WC_MAP_STRIP_Y = 202, WC_MAP_INFO_Y = 230, WC_MAP_INFO_H = 72 };

struct button {
    int x, y, w, h, code;
    char label[TASK_LENGTH + 1];
};

/* The task's page: its name wraps onto up to TASK_LINES lines under the
 * title bar, and the action rows follow it. */
enum { TASK_LINE_H = 24, TASK_LINES = 6 };
static int wrap_lines(const char *text, int width, char lines[][TASK_LENGTH + 4], int max_lines);

/* Q2 Pod's pop-up, asking before a thing that cannot be undone: its title, then Cancel and the act. */
enum { POP_ROW = 32, POP_W = 281, POP_X = (WIDTH - POP_W) / 2, POP_ROWS = 2 };
static int pop_top(void) { return POPUP.style == POPUP_CLASSIC ? POP_ROW + 1 : POP_ROW + 6; }
static int pop_h(void) { return pop_top() + POP_ROWS * POP_ROW + (POPUP.style == POPUP_CLASSIC ? 0 : 8); }
static int pop_y(void) { return (HEIGHT - pop_h()) / 2; }

/* The task editor's keyboard: the Q2's own T9 keypad (Shanling's stock
 * kb_default_t9, a 4x4 AWTK keypad, as Q2 Pod shows it, EN being a case
 * key), as Books (q2-books' T9Keypad) draws it too:
 *
 *   ,      abc    def    Del
 *   ghi    jkl    mno    ABC   (case: abc on the capitals)
 *   pqrs   tuv    wxyz   123   (digits: each key types its number)
 *   .?!    space  Done   Clear
 *
 * Letters are multi-tap: the same key again within T9_REPEAT_MS replaces
 * the letter just typed with the key's next one; another key or a pause
 * keeps it. The letter is in the text from the first press, so no timer
 * is needed. Button codes are the key indexes. */
enum { T9_COMMA, T9_ABC, T9_DEF, T9_DEL, T9_GHI, T9_JKL, T9_MNO, T9_CASE,
       T9_PQRS, T9_TUV, T9_WXYZ, T9_DIGITS, T9_STOPS, T9_SPACE, T9_DONE, T9_CLEAR,
       T9_KEYS, T9_REPEAT_MS = 1200,
       KB_X = 14, KB_Y = 92, KB_W = 83, KB_H = 46, KB_GAP_X = 5, KB_GAP_Y = 5 };

/* The characters a key cycles through (empty for function keys). */
static void t9_letters(const struct app *app, int key, char *out, size_t size)
{
    static const char *const lower[T9_KEYS] = {",'-:;", "abc", "def", "", "ghi", "jkl", "mno", "",
                                               "pqrs", "tuv", "wxyz", "", ".?!", " ", "", ""};
    static const char digit[T9_KEYS] = {'1','2','3',0,'4','5','6',0,'7','8','9',0,'0',' ',0,0};
    out[0] = '\0';
    if (key < 0 || key >= T9_KEYS)
        return;
    if (app->t9_digits) {
        if (digit[key])
            snprintf(out, size, "%c", digit[key]);
        return;
    }
    snprintf(out, size, "%s", lower[key]);
    for (char *c = out; app->t9_upper && *c; ++c)
        if (*c >= 'a' && *c <= 'z')
            *c -= 'a' - 'A';
}

static void t9_label(const struct app *app, int key, char *out, size_t size)
{
    switch (key) {
    case T9_DEL: snprintf(out, size, "Del"); break;
    case T9_CASE: snprintf(out, size, "%s", app->t9_upper ? "abc" : "ABC"); break;
    case T9_DIGITS: snprintf(out, size, "%s", app->t9_digits ? "abc" : "123"); break;
    case T9_SPACE: snprintf(out, size, "space"); break;
    case T9_DONE: snprintf(out, size, "Done"); break;
    case T9_CLEAR: snprintf(out, size, "%s", word("key:Clear")); break;
    case T9_COMMA: snprintf(out, size, "%s", app->t9_digits ? "1" : ","); break;
    default: t9_letters(app, key, out, size); break;
    }
}

/* The key whose letters show above the keypad while a multi-tap is open
 * (-1 when none is); app->t9_tap is which of them is in the text. */
static int t9_pending(const struct app *app, int64_t now)
{
    char set[8];
    if (app->t9_last < 0 || now - app->t9_at > T9_REPEAT_MS)
        return -1;
    t9_letters(app, app->t9_last, set, sizeof set);
    return strlen(set) > 1 ? app->t9_last : -1;
}

static void t9_reset(struct app *app)
{
    app->t9_upper = app->t9_digits = false;
    app->t9_last = -1;
    app->t9_tap = 0;
}

struct layout {
    struct button items[40];
    int count;
};

static const char *const titles[] = {
    "Utilities", "Stopwatch", "Calendar", "To-Do List", "Calculator",
    "World Clock", "World Clock", "New Task", "Task", "Add Time Zone",
    "Pomodoro", "Metronome",
    "Timer", "Unit Converter", "Random Generator", "Date Calculator",
    "Engineering", "Event Counter", "Binary Calculator", "Currency Converter", "Edit Ringtone", "Google Calendar", "Calendar"
};

static const char *const months[] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

void app_wheel_config(struct app *app, const char *config)
{
    int percent = look_value(config, "Q2POD", "WHEELSENSITIVITY", 201, 50);
    if (percent < 10 || percent % 10)
        percent = 50;
    int units = (WHEEL_DEFAULT * 50 + percent / 2) / percent;
    app->wheel = app->wheel * units / app->wheel_units;
    app->wheel_units = units;
}

static void screen(struct app *app, enum screen next)
{
    app->screen = next;
    app->focus = app->wheel = app->list_top = app->list_shift = 0;
    app->confirm = CONFIRM_NONE;
    app->tool_edit = false;
    app->touch_button = -1;
    if (next == HOME)
        app->focus = app->home_focus;
}

/* To-Do List and World Clock: rows, the last one adding another, that scroll. */
static bool list_screen(const struct app *app)
{
    return app->screen == TODO || app->screen == WORLD_CLOCK;
}

static int list_rows(const struct app *app)
{
    return app->screen == WORLD_CLOCK ? app->wc_count + 1 : app->task_count + (app->task_count < TASK_LIMIT);
}

static int list_row_h(const struct app *app, int row)
{
    return app->screen == WORLD_CLOCK && row < app->wc_count ? LOOK.tall_h : LOOK.row_h;
}

/* The first row to show above row, whole. */
static int list_top_for(const struct app *app, int row)
{
    int top = row, room = LOOK.list_end - LOOK.bar_h - list_row_h(app, row);
    while (top > 0 && (room -= list_row_h(app, top - 1)) >= 0)
        --top;
    return top;
}

static void list_reveal(struct app *app)
{
    int first = list_top_for(app, app->focus);
    app->list_shift = 0;
    if (app->list_top > app->focus)
        app->list_top = app->focus;
    if (app->list_top < first)
        app->list_top = first;
}

static void list_open(struct app *app, enum screen next, int row)
{
    int last;
    screen(app, next);
    last = list_rows(app) - 1;
    app->focus = row < last ? row : last;
    list_reveal(app);
}

/* The list as it will be, on the screen before the card is written: that can take a while. */
static void show_first(struct app *app, enum screen list, int row)
{
    app->save_failed = app->wc_save_failed = false;
    list_open(app, list, row);
    if (app->show) app->show(app);
}

static void wc_load(struct app *app)
{
    char path[512], code[128];
    if (snprintf(path, sizeof path, "%s.clocks", app->task_path) >= (int)sizeof path) return;
    FILE *file = fopen(path, "r");
    if (!file) {
        app->wc_load_failed = errno != ENOENT;
        return;
    }
    while (!app->wc_load_failed && fscanf(file, "%127s", code) == 1) {
        int i = 0, j = 0;
        while (i < WC_CITY_COUNT && strcmp(code, WC_CITIES[i].code)) ++i;
        while (j < app->wc_count && app->wc_saved[j] != i) ++j;
        if (i == WC_CITY_COUNT) {
            /* Another version's, as the time zone table changes: it stays in the file for that one. */
            size_t used = strlen(app->wc_unknown), room = sizeof app->wc_unknown - used;
            app->wc_load_failed = snprintf(app->wc_unknown + used, room, "%s\n", code) >= (int)room;
        } else if (j == 64)
            app->wc_load_failed = true;
        else if (j == app->wc_count)
            app->wc_saved[app->wc_count++] = i;
    }
    if (ferror(file)) app->wc_load_failed = true;
    fclose(file);
}

/* Reuse the name after an interrupted save, but never write through an old link.
 * Create a private file just as mkstemp did, even with a permissive umask. */
static FILE *open_list_temp(const char *path)
{
    if (unlink(path) && errno != ENOENT) return NULL;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return NULL;
    FILE *file = fdopen(fd, "w");
    if (!file) {
        close(fd);
        unlink(path);
    }
    return file;
}

static bool wc_save(struct app *app)
{
    if (app->wc_load_failed) return false;
    char path[512], temp[520];
    if (snprintf(path, sizeof path, "%s.clocks", app->task_path) >= (int)sizeof path) return false;
    snprintf(temp, sizeof temp, "%s.tmp", path);
    FILE *file = open_list_temp(temp);
    if (!file) return false;
    int fd = fileno(file);
    bool ok = true;
    for (int i = 0; i < app->wc_count; ++i)
        if (fprintf(file, "%s\n", WC_CITIES[app->wc_saved[i]].code) < 0) ok = false;
    if (fputs(app->wc_unknown, file) < 0) ok = false;
    if (fflush(file) || fsync(fd)) ok = false;
    if (fclose(file)) ok = false;
    if (ok && rename(temp, path) == 0) {
        card_settle(path);
        return true;
    }
    unlink(temp);
    return false;
}

static void wc_add(struct app *app)
{
    int city = WC_MAP_ORDER[app->wc_map], row = 0;
    while (row < app->wc_count && app->wc_saved[row] != city) ++row;
    if (row == 64) { /* The list is full: say so, and find the same city again as below. */
        app->wc_save_failed = true;
        app->wc_selected = city;
    } else if (row == app->wc_count) {
        app->wc_saved[app->wc_count++] = city;
        if (!app->wc_load_failed) show_first(app, WORLD_CLOCK, row);
        app->wc_save_failed = !wc_save(app);
        if (app->wc_save_failed) {
            /* Leave Add Time Zone focused and reopen the same city on retry. */
            --app->wc_count;
            app->wc_selected = city;
        }
    }
    list_open(app, WORLD_CLOCK, row);
}

static void wc_remove(struct app *app)
{
    int row = 0;
    while (row < app->wc_count && app->wc_saved[row] != app->wc_selected) ++row;
    if (row == app->wc_count) return;
    int *at = app->wc_saved + row, city = *at;
    --app->wc_count;
    memmove(at, at + 1, (size_t)(app->wc_count - row) * sizeof *at);
    if (!app->wc_load_failed) show_first(app, WORLD_CLOCK, row);
    app->wc_save_failed = !wc_save(app);
    if (app->wc_save_failed) {
        memmove(at + 1, at, (size_t)(app->wc_count - row) * sizeof *at);
        *at = city;
        ++app->wc_count;
    }
    list_open(app, WORLD_CLOCK, row);
}

void app_init(struct app *app, const char *task_path)
{
    *app = (struct app){ .task_path = task_path, .touch_button = -1, .number = "0",
                         .wheel_units = WHEEL_DEFAULT };
    extra_init(&app->extra, task_path);
    app->currency.keys=(ConverterState){.to=1,.entry="1",.fresh=true}; /* dollars to euros */
    wc_load(app);
    FILE *file = fopen(task_path, "r");
    if (!file) {
        app->load_failed = errno != ENOENT;
        return;
    }
    char line[TASK_LENGTH + 5];
    while (app->task_count < TASK_LIMIT && fgets(line, sizeof line, file)) {
        size_t length = strcspn(line, "\r\n");
        if (length < 3 || length > TASK_LENGTH + 2 || !strchr("01", line[0]) ||
            line[1] != '\t' || strcmp(line + length + strspn(line + length, "\r"), "\n")) {
            app->load_failed = true;
            break;
        }
        line[length] = '\0';
        struct task *task = &app->tasks[app->task_count++];
        task->done = line[0] == '1';
        memcpy(task->text, line + 2, length - 1);
    }
    if (ferror(file) || (app->task_count == TASK_LIMIT && fgetc(file) != EOF))
        app->load_failed = true;
    fclose(file);
}

static bool save_tasks(const struct app *app)
{
    if (app->load_failed)
        return false;
    char temp[512];
    int length = snprintf(temp, sizeof temp, "%s.tmp", app->task_path);
    if (length < 0 || (size_t)length >= sizeof temp)
        return false;
    FILE *file = open_list_temp(temp);
    if (!file)
        return false;
    int fd = fileno(file);
    bool ok = true;
    for (int i = 0; i < app->task_count && ok; ++i)
        ok = fprintf(file, "%d\t%s\n", app->tasks[i].done, app->tasks[i].text) >= 0;
    ok = ok && fflush(file) == 0 && fsync(fd) == 0;
    if (fclose(file) != 0)
        ok = false;
    if (ok && rename(temp, app->task_path) == 0) {
        card_settle(app->task_path);
        return true;
    }
    unlink(temp);
    return false;
}

static int64_t elapsed(const struct app *app, int64_t now)
{
    return app->elapsed + (app->running ? now - app->started : 0);
}

void stopwatch_write(const struct app *app, char *text, size_t size)
{
    const int64_t *lap = app->laps;
    snprintf(text, size, "%d %lld %lld %lld %u %lld %lld %lld %lld\n", app->running, (long long)app->started,
             (long long)app->elapsed, (long long)app->lap_mark, app->lap_count,
             (long long)lap[0], (long long)lap[1], (long long)lap[2], (long long)lap[3]);
}
bool stopwatch_read(struct app *app, const char *text, int64_t now)
{
    enum { RUNNING, STARTED, ELAPSED, MARK, COUNT, LAPS };
    int64_t value[LAPS + LAP_LIMIT];
    for (int i = 0; i < LAPS + LAP_LIMIT; ++i) {
        if (i && *text++ != ' ') return false;
        if (*text < '0' || *text > '9') return false;
        char *end;
        errno = 0;
        value[i] = strtoll(text, &end, 10);
        if (errno) return false;
        text = end;
    }
    if ((*text && strcmp(text, "\n")) || value[RUNNING] > 1 || value[COUNT] >= UINT_MAX ||
        value[STARTED] > now || value[ELAPSED] > value[STARTED])
        return false;
    /* The next split starts at the last mark. Only older laps can be missing from the sum. */
    int64_t left = value[MARK];
    if (left > value[ELAPSED] + (value[RUNNING] ? now - value[STARTED] : 0)) return false;
    for (int i = 0; i < LAP_LIMIT; ++i) {
        if (value[LAPS + i] > left || (i >= value[COUNT] && value[LAPS + i])) return false;
        left -= value[LAPS + i];
    }
    if (value[COUNT] <= LAP_LIMIT && left) return false;
    app->running = value[RUNNING];
    app->started = value[STARTED];
    app->elapsed = value[ELAPSED];
    app->lap_mark = value[MARK];
    app->lap_count = value[COUNT];
    memcpy(app->laps, value + LAPS, sizeof app->laps);
    return true;
}

/* MM:SS.t under an hour, H:MM:SS.t after, so the readout stays short
 * enough to draw large. Liberation Sans digits share one advance, so
 * the running time never shifts sideways. */
static void format_elapsed(char *text, size_t size, int64_t ms)
{
    if (ms < 3600000)
        snprintf(text, size, "%02lld:%02lld.%02lld",
                 (long long)(ms / 60000), (long long)(ms / 1000 % 60),
                 (long long)(ms / 10 % 100));
    else
        snprintf(text, size, "%lld:%02lld:%02lld.%02lld",
                 (long long)(ms / 3600000), (long long)(ms / 60000 % 60),
                 (long long)(ms / 1000 % 60), (long long)(ms / 10 % 100));
}

static int days_in_month(int year, int month)
{
    static const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    return days[month] + (month == 1 && year % 4 == 0 &&
                         (year % 100 != 0 || year % 400 == 0));
}

static int first_weekday(int year, int month)
{
    /* Gregorian calendar, Sunday = 0. */
    static const int offsets[] = {0,3,2,5,0,3,5,1,4,6,2,4};
    year -= month < 2;
    return (year + year / 4 - year / 100 + year / 400 + offsets[month] + 1) % 7;
}

static void set_today(struct app *app, const struct tm *today)
{
    /* Keep the same zero-based month convention as struct tm. */
    app->year = today->tm_year >= -1899 && today->tm_year <= 8099
                    ? today->tm_year + 1900 : 1970;
    app->month = today->tm_mon >= 0 && today->tm_mon < 12 ? today->tm_mon : 0;
}

void app_open_calendar(struct app *app, const struct tm *today)
{
    screen(app, CALENDAR);
    set_today(app, today);
}

static void move_month(struct app *app, int delta)
{
    int month = app->year * 12 + app->month + delta;
    if (month >= 12 && month < 10000 * 12) {
        app->year = month / 12;
        app->month = month % 12;
    }
}

/* Drop what the rounding of doubles leaves behind: without this 48.3 - 31.1 - 17.2 is -3.55e-15. */
static double tidy_sum(double a, double b)
{
    double sum = a + b, size = fabs(a) + fabs(b);
    int places = 0;
    for (double left = size; left < 1e12 && places < 30; left *= 10) ++places;
    if (!places) return sum; /* Rounding to whole numbers can lose a real fraction. */
    char text[48]; /* up to 12 digits before the point and 30 after */
    snprintf(text, sizeof text, "%.*f", places, sum);
    double rounded = strtod(text, NULL);
    if (rounded == a || rounded == b) return sum; /* Keep a small addend. */
    /* A larger change would take real digits, such as the last ones of 10/3 - 3.333. */
    return fabs(rounded - sum) <= size * 2 * DBL_EPSILON ? rounded : sum;
}

static void calculate(struct app *app, int key)
{
    size_t length = strlen(app->number);
    if (key == 'C') {
        strcpy(app->number, "0");
        app->op = 0;
        app->total = 0;
        app->entering = app->error = false;
        return;
    }
    if (app->error)
        return;
    if (key == '<') {
        if (app->entering && length > 1)
            app->number[length - 1] = '\0';
        else if (app->entering)
            strcpy(app->number, "0");
        return;
    }
    if ((key >= '0' && key <= '9') || key == '.') {
        if (!app->entering) {
            strcpy(app->number, "0");
            app->entering = true;
            length = 1;
        }
        if (key == '.' && strchr(app->number, '.'))
            return;
        if (key != '.' && strcmp(app->number, "0") == 0)
            length = 0;
        if (length < 14) {
            app->number[length++] = (char)key;
            app->number[length] = '\0';
        }
        return;
    }
    if (app->entering || !app->op) {
        double value = app->entering ? strtod(app->number, NULL) : app->total;
        switch (app->op) {
        case '+': app->total = tidy_sum(app->total, value); break;
        case '-': app->total = tidy_sum(app->total, -value); break;
        case '*': app->total *= value; break;
        case '/':
            if (value == 0) {
                app->error = true;
                strcpy(app->number, "Divide by zero");
                return;
            }
            app->total /= value;
            break;
        default: app->total = value; break;
        }
        if (!isfinite(app->total)) {
            app->error = true;
            strcpy(app->number, "Out of range");
            return;
        }
        if (app->total == 0) app->total = 0; /* -2 * 0 is -0.0, which "%g" prints as "-0" */
        snprintf(app->number, sizeof app->number, "%.12g", app->total);
    } else if (key == '=') {
        return;
    }
    app->op = key == '=' ? 0 : (char)key;
    app->entering = false;
}

static const char *calculator_label(char key)
{
    static char one[2];
    switch (key) {
    case '/': return GLYPH_DIVIDE;
    case '*': return GLYPH_TIMES;
    case '-': return GLYPH_MINUS;
    case '<': return "Del";
    case 'C': return "AC"; /* as on the other number pads */
    default: one[0] = key; return one;
    }
}

static void button(struct layout *layout, int x, int y, int w, int h, int code, const char *label)
{
    struct button *item = &layout->items[layout->count++];
    *item = (struct button){ .x = x, .y = y, .w = w, .h = h, .code = code };
    snprintf(item->label, sizeof item->label, "%s", label);
}

/* Row i of a list of one-line rows. */
static void row_button(struct layout *layout, int i, int code, const char *label)
{
    button(layout, 0, LOOK.bar_h + i * LOOK.row_h, WIDTH, LOOK.row_h, code, label);
}

/* What spans a page is 347 px wide, 14 px from both sides of the screen: a card or a row of tabs, cards or keys.
 * The tools built of cards: tabs choose what is worked out, a card's value is the wheel's after Centre (as the
 * Timer's), and the rest are buttons. A button's code is extra_action()'s. */
enum { TAB = 10, CARD = 100, ACTIONS_Y = 248 };

static bool tool_screen(const struct app *app)
{
    return app->screen==POMODORO || app->screen==RANDOMIZER || app->screen==DATE_CALC || app->screen==ENGINEERING ||
           app->screen==EVENT_COUNTER || app->screen==BINARY || app->screen==CONVERTER || app->screen==CURRENCY || app->screen==METRONOME;
}
static ToolKind tool_kind(const struct app *app)
{
    return app->screen==POMODORO?TOOL_POMODORO:app->screen==RANDOMIZER?TOOL_RANDOM:app->screen==DATE_CALC?TOOL_DATE:
           app->screen==ENGINEERING?TOOL_ENGINEERING:app->screen==BINARY?TOOL_BINARY:
           app->screen==CONVERTER?TOOL_CONVERTER:app->screen==METRONOME?TOOL_METRONOME:TOOL_COUNTER;
}
static bool number_pad(const struct app *app) { return app->screen==CONVERTER || app->screen==CURRENCY; }
static bool is_card(const struct button *item) { return item->code>=CARD; }
static bool is_tab(const struct app *app,const struct button *item)
{
    return app->screen!=BINARY && !number_pad(app) && item->code>=TAB && item->code<CARD;
}

/* Three figures and the unit's prefix: "4.7 k", "40 m". */
static void with_unit(char *text,size_t size,double value,const char *unit)
{
    static const struct { double from; const char *name; } prefix[]={{1e9,"G"},{1e6,"M"},{1e3,"k"},{1,""},{1e-3,"m"},{0,GLYPH_MICRO}};
    int i=0;
    while(value<prefix[i].from*.9995) ++i;
    snprintf(text,size,"%.3g %s%s",value/(i==5?1e-6:prefix[i].from),prefix[i].name,unit);
}
static void engineering_text(const EngineeringState *e,int field,char *text,size_t size)
{
    double value=engineering_value(e,field);
    if(e->mode==ENG_BATTERY && field==0) {
        if(value<10000) snprintf(text,size,"%.0f mAh",value);
        else snprintf(text,size,"%.3g Ah",value/1000);
    } else if(e->mode==ENG_BATTERY) with_unit(text,size,value/1000,"A");
    else with_unit(text,size,value,e->mode==ENG_OHM?field?"A":GLYPH_OMEGA:field?GLYPH_OMEGA:"V");
}

static void tool_tabs(struct layout *layout,const char *const *names)
{
    for(int i=0;i<3;i++) button(layout,14+i*116,36,115,30,TAB+i,names[i]);
}
static void card(struct layout *layout,int x,int y,int w,int h,int i,const char *value)
{
    button(layout,x,y,w,h,CARD+i,value);
}
static void number_card(struct layout *layout,int x,int y,int w,int h,int i,const char *format,int value)
{
    char text[24];
    snprintf(text,sizeof text,value?format:"%d",value);
    card(layout,x,y,w,h,i,text);
}

/* A row's width is 18 parts, for six keys of 3; four of those keys are also three of 4, two of 6 or one of 12. */
static void binary_key(struct layout *layout,int part,int parts,int y,int h,int code,const char *label)
{
    int x=part*352/18;
    button(layout,14+x,y,(part+parts)*352/18-5-x,h,code,label);
}
/* Six keys a row: the logic, then the digits of the base beside the sums. */
static void binary_layout(const BinaryState *b,struct layout *layout)
{
    enum { Y=100, H=33, DOWN=37 };
    static const char *const logic[]={"AND","OR","XOR","NOT","<<",">>"};
    static const char *const sums[]={"+",GLYPH_MINUS,GLYPH_TIMES,GLYPH_DIVIDE,"AC","Del","","="};
    char digit[2]={0};
    for(int i=0;i<6;i++) binary_key(layout,i*3,3,Y,H,BIN_AND+i,logic[i]);
    for(int row=0;row<4;row++) {
        int y=Y+DOWN*(row+1);
        if(b->base==2 && row==0)
            for(int i=0;i<2;i++) binary_key(layout,i*6,6,y,3*DOWN+H,i,i?"1":"0");
        else if(b->base==10 && row==3) binary_key(layout,0,12,y,H,0,"0");
        else if(b->base>2)
            for(int i=0;i<(b->base==10?3:4);i++) {
                int value=b->base==10?7-3*row+i:12-4*row+i, parts=b->base==10?4:3;
                digit[0]="0123456789ABCDEF"[value];
                binary_key(layout,i*parts,parts,y,H,value,digit);
            }
        for(int i=0;i<2;i++) {
            int k=row*2+i;
            binary_key(layout,12+i*3,3,y,H,BIN_ADD+k,BIN_ADD+k==BIN_BASE?b->base==2?"Bin":b->base==10?"Dec":"Hex":sums[k]);
        }
    }
}

/* Four keys a row, the last column's one of its own. */
static void number_keys(struct layout *layout,int special,const char *name)
{
    const struct { const char *label; int code, wide; } keys[]={{"7",11,1},{"8",12,1},{"9",13,1},{"Del",17,1},
        {"4",8,1},{"5",9,1},{"6",10,1},{"AC",16,1},{"1",5,1},{"2",6,1},{"3",7,1},{name,special,1},{"0",4,2},{".",14,1},{"Swap",1,1}};
    for(int i=0,column=0,row=0;i<15;i++) {
        button(layout,14+column*88,144+row*36,83+(keys[i].wide-1)*88,31,keys[i].code,keys[i].label);
        column+=keys[i].wide;
        if(column==4) { column=0; row++; }
    }
}
/* The category, what is converted beside what it makes, and the keypad. */
static void converter_layout(const ConverterState *s,struct layout *layout)
{
    char text[24]=GLYPH_MINUS;
    double value;
    card(layout,72,33,231,28,0,converter_category(s));
    card(layout,14,74,170,58,1,s->entry);
    if(converter_result(s,&value)) snprintf(text,sizeof text,"%.9g",value);
    card(layout,191,74,170,58,2,text);
    number_keys(layout,15,"+/" GLYPH_MINUS);
}
/* How old the rates are, on the button that asks for new ones; then as the Unit Converter. */
enum { REFRESH=2 };
static void date_text(char *out,size_t size,int day,int month,int year,bool short_name);
static void currency_layout(const struct app *app,struct layout *layout)
{
    const ConverterState *s=&app->currency.keys;
    const CurrencyRates *r=&app->currency.rates;
    char text[96], day[40]="";
    double value;
    if(r->fetched) {
        time_t published=(time_t)r->published;
        struct tm date;
        if(gmtime_r(&published,&date)) date_text(day,sizeof day,date.tm_mday,date.tm_mon,date.tm_year+1900,true);
    }
    if(app->currency.status==CURRENCY_FETCH_BUSY) snprintf(text,sizeof text,"%s" GLYPH_ELLIPSIS,T("Updating"));
    else if(!r->fetched) snprintf(text,sizeof text,"%s%s%s",T(app->currency.status==CURRENCY_FETCH_FAILED?"No Connection":"Get Rates"),
        app->currency.status==CURRENCY_FETCH_FAILED?DOT:"",app->currency.status==CURRENCY_FETCH_FAILED?T("Try Again"):"");
    else if(app->currency.status==CURRENCY_FETCH_FAILED) snprintf(text,sizeof text,"%s" DOT "%s",T("Offline"),day);
    else snprintf(text,sizeof text,F("Rates of %s"),day);
    button(layout,14,33,347,22,REFRESH,text); /* as wide as both cards: "No Connection, Try Again" is long in many languages */
    currency_group(text,sizeof text,s->entry);
    card(layout,14,76,170,58,1,text);
    if(currency_convert(r,s->from,s->to,strtod(s->entry,NULL),&value)) currency_amount_text(text,sizeof text,value,r->rate[s->to]);
    else snprintf(text,sizeof text,GLYPH_MINUS);
    card(layout,191,76,170,58,2,text);
    number_keys(layout,18,"000");
}

static void tool_layout(const struct app *app,struct layout *layout)
{
    const ExtraTools *t=&app->extra;
    char text[24];
    switch(app->screen) {
    case POMODORO: {
        const PomodoroState *p=&t->pomo;
        bool whole=p->remaining_ms==(int64_t)(p->phase?p->break_minutes:p->work_minutes)*60000;
        number_card(layout,14,100,66,68,0,"%d",p->work_minutes);
        number_card(layout,295,100,66,68,1,"%d",p->break_minutes);
        button(layout,36,ACTIONS_Y,88,36,1,"Reset");
        button(layout,132,ACTIONS_Y,111,36,0,p->running?"Pause":whole?"Start":"Resume");
        button(layout,251,ACTIONS_Y,88,36,2,"Skip");
        break;
    }
    case METRONOME: {
        static const int keys[]={0,5,6,7,3,1,2,4}; /* Start, Beats, Tap and Mute; then the tempo's, down to up */
        number_card(layout,14,100,66,68,0,"%d",t->metro.bpm);
        for(int i=0;i<extra_button_count(TOOL_METRONOME);i++)
            button(layout,14+(i%4)*88,222+(i/4)*36,83,32,keys[i],extra_button_label(t,TOOL_METRONOME,keys[i]));
        break;
    }
    case RANDOMIZER: {
        static const char *const kinds[]={"Number","Dice","Coin"};
        const RandomState *r=&t->random;
        tool_tabs(layout,kinds);
        if(r->kind==RANDOM_NUMBER) {
            number_card(layout,14,104,66,68,0,"%d",r->lo);
            number_card(layout,295,104,66,68,1,"%d",r->hi);
        }
        if(r->kind==RANDOM_DICE) {
            button(layout,84,ACTIONS_Y,120,36,0,"Roll");
            button(layout,212,ACTIONS_Y,80,36,1,r->dice==2?"1 Die":"2 Dice");
        } else button(layout,107,ACTIONS_Y,161,36,0,r->kind==RANDOM_COIN?"Flip":"Generate");
        break;
    }
    case DATE_CALC:
        number_card(layout,14,66,111,72,0,"%+d",t->date.months);
        number_card(layout,132,66,111,72,1,"%+d",t->date.weeks);
        number_card(layout,250,66,111,72,2,"%+d",t->date.days);
        button(layout,127,ACTIONS_Y,121,36,0,"Today");
        break;
    case ENGINEERING: {
        static const char *const modes[]={"Ohm's Law","Divider","Battery"};
        int n=engineering_fields(&t->engineering);
        tool_tabs(layout,modes);
        for(int i=0;i<n;i++) {
            engineering_text(&t->engineering,i,text,sizeof text);
            if(n==2) card(layout,14+i*177,212,170,72,i,text);
            else card(layout,14+i*118,212,111,72,i,text);
        }
        break;
    }
    case EVENT_COUNTER:
        for(int i=0;i<4;i++) {
            snprintf(text,sizeof text,"%d",t->counter.values[i]);
            button(layout,14+i*88,38,83,48,TAB+i,text);
        }
        button(layout,36,ACTIONS_Y,80,36,1,GLYPH_MINUS "1");
        button(layout,124,ACTIONS_Y,127,36,0,"+1");
        button(layout,259,ACTIONS_Y,80,36,2,"Reset");
        break;
    case BINARY: binary_layout(&t->binary,layout); break;
    case CONVERTER: converter_layout(&t->converter,layout); break;
    case CURRENCY: currency_layout(app,layout); break;
    default: break;
    }
}

static void make_layout(const struct app *app, struct layout *layout)
{
    layout->count = 0;
    switch (app->screen) {
    case HOME: {
        /* World Clock sits after Stopwatch as the Clock grouping; the
         * other tools keep their relative order. */
        /* Q2 Pod's own menu lists every tool (browse.c); this one is for a start without a tool. */
        static const enum screen order[] = {STOPWATCH, COUNTDOWN, WORLD_CLOCK, CALENDAR, TODO, CALCULATOR};
        for (unsigned i = 0; i < sizeof order / sizeof order[0]; ++i)
            row_button(layout, (int)i, order[i], titles[order[i]]);
        break;
    }
    case RINGTONE: break;
    case COUNTDOWN:
        for (int i=0;i<3;i++) button(layout,12+i*117,45,117,146,i,"");
        button(layout,14,239,170,54,3,app->timer_alarm?"Dismiss":"Cancel");
        button(layout,191,239,170,54,4,app->timer_alarm?"Done":app->extra.countdown.running?"Pause":
                                        app->timer_started?"Resume":"Start");
        break;
    case METRONOME: case CONVERTER: case CURRENCY: case POMODORO: case RANDOMIZER: case DATE_CALC: case ENGINEERING: case EVENT_COUNTER: case BINARY:
        tool_layout(app,layout);
        break;
    case WORLD_CLOCK: case TODO: {
        int y = LOOK.bar_h - app->list_shift, rows = list_rows(app);
        for (int row = app->list_top; row < rows && y < HEIGHT; ++row) {
            int h = list_row_h(app, row);
            bool add = row == rows - 1 && row == (app->screen == TODO ? app->task_count : app->wc_count);
            button(layout, 0, y, WIDTH, h, row,
                   add ? app->screen == TODO ? "New Task" : "Add Time Zone"
                       : app->screen == TODO ? app->tasks[row].text : WC_CITIES[app->wc_saved[row]].name);
            y += h;
        }
        break;
    }
    case WC_DETAIL:
        button(layout, 0, LOOK.list_end - LOOK.row_h, WIDTH, LOOK.row_h, 0, "Remove Saved City");
        break;
    case WC_MAP:
        /* The map picker has no list buttons; its input is separate. */
        break;
    case STOPWATCH:
        button(layout, 265, 254, 96, 60, 0, app->running ? "Pause" : "Start");
        button(layout, 14, 254, 96, 60, app->running?1:2, app->running?"Lap":"Reset");
        break;
    case CALENDAR:
        for(int day=1;day<=days_in_month(app->year,app->month);++day) {
            int cell=first_weekday(app->year,app->month)+day-1;
            button(layout,19+cell%7*48,68+cell/7*24,48,24,100+day,"");
        }
        button(layout, 14, 232, 111, 36, -1, "Previous");
        button(layout, 132, 232, 111, 36, 0, "Today");
        button(layout, 250, 232, 111, 36, 1, "Next");
        button(layout, 88, 276, 199, 34, 2, "Google Calendar");
        break;
    case CAL_AGENDA:
        if(app->calendar_page>0) button(layout,14,274,140,36,-1,"Previous");
        if(app->calendar_agenda_count>(unsigned)(app->calendar_page+1)*6)
            button(layout,221,274,140,36,1,"Next");
        break;
    case CAL_SETTINGS:
        button(layout,0,LOOK.bar_h,WIDTH,LOOK.tall_h,1,app->calendar_connected?"Google Calendar":"Connect Google Calendar");
        button(layout,0,LOOK.bar_h+LOOK.tall_h,WIDTH,LOOK.tall_h,3,"Sync Now");
        button(layout,0,LOOK.bar_h+2*LOOK.tall_h,WIDTH,LOOK.row_h,5,"Disconnect");
        break;
    case TASK_ACTIONS: {
        /* List rows below the wrapped task text. */
        char lines[TASK_LINES][TASK_LENGTH + 4];
        int top = LOOK.bar_h + 8 + TASK_LINE_H *
                  wrap_lines(app->tasks[app->task_index].text, WIDTH - 2 * LOOK.text_x, lines, TASK_LINES) + 8;
        button(layout, 0, top, WIDTH, LOOK.row_h, 0,
               app->tasks[app->task_index].done ? "Mark Open" : "Mark Done");
        button(layout, 0, top + LOOK.row_h, WIDTH, LOOK.row_h, 1, "Delete Task");
        break;
    }
    case EDIT_TASK:
        /* T9 keypad under the field and the open key's letters. */
        for (int key = 0; key < T9_KEYS; ++key) {
            char label[48];
            t9_label(app, key, label, sizeof label);
            button(layout, KB_X + key % 4 * (KB_W + KB_GAP_X), KB_Y + key / 4 * (KB_H + KB_GAP_Y),
                   KB_W, KB_H, key, label);
        }
        break;
    case CALCULATOR: {
        const char *keys = "789/456*123-0.=+C<";
        for (int i = 0; keys[i]; ++i) {
            button(layout, 14 + i % 4 * 88, 96 + i / 4 * 39, 83, 34, keys[i], calculator_label(keys[i]));
        }
        break;
    }
    }
}

static void task_action(struct app *app, int code)
{
    int index = app->task_index;
    struct task old = app->tasks[index];
    if (code == 0) {
        app->tasks[index].done = !old.done;
    } else {
        --app->task_count;
        memmove(app->tasks + index, app->tasks + index + 1,
                (size_t)(app->task_count - index) * sizeof old);
    }
    if (!app->load_failed) show_first(app, TODO, index);
    app->save_failed = !save_tasks(app);
    if (app->save_failed) {
        if (code != 0) {
            memmove(app->tasks + index + 1, app->tasks + index,
                    (size_t)(app->task_count - index) * sizeof old);
            ++app->task_count;
        }
        app->tasks[index] = old;
    }
    list_open(app, TODO, index);
}

static void save_draft(struct app *app)
{
    size_t length = strlen(app->draft);
    const char *start = app->draft + strspn(app->draft, " ");
    while (length && app->draft[length - 1] == ' ')
        --length;
    if (app->draft + length <= start)
        return;
    struct task *task = &app->tasks[app->task_count++];
    *task = (struct task){0};
    memcpy(task->text, start, (size_t)(app->draft + length - start));
    if (!app->load_failed) show_first(app, TODO, app->task_count - 1);
    app->save_failed = !save_tasks(app);
    if (app->save_failed) {
        app->task_index = --app->task_count; /* New Task, where the list says so */
        screen(app, EDIT_TASK);
        app->focus = T9_DONE;
    } else
        list_open(app, TODO, app->task_count - 1);
}

static void edit_task(struct app *app, int key, int64_t now)
{
    size_t length = strlen(app->draft);
    bool repeat = key == app->t9_last && now - app->t9_at <= T9_REPEAT_MS;
    switch (key) {
    case T9_DEL:
        if (length)
            app->draft[length - 1] = '\0';
        app->t9_last = -1;
        return;
    case T9_CLEAR:
        app->draft[0] = '\0';
        app->t9_last = -1;
        return;
    case T9_CASE:
        app->t9_upper = !app->t9_upper;
        app->t9_digits = false;
        app->t9_last = -1;
        return;
    case T9_DIGITS:
        app->t9_digits = !app->t9_digits;
        app->t9_last = -1;
        return;
    case T9_DONE:
        app->t9_last = -1;
        save_draft(app);
        return;
    }
    char set[8];
    t9_letters(app, key, set, sizeof set);
    size_t count = strlen(set);
    if (!count)
        return;
    if (repeat && count > 1 && length) {
        app->t9_tap = (app->t9_tap + 1) % (int)count;
        app->draft[length - 1] = set[app->t9_tap];
    } else {
        if (length >= TASK_LENGTH)
            return;
        app->t9_tap = 0;
        app->draft[length] = set[0];
        app->draft[length + 1] = '\0';
    }
    app->t9_last = key;
    app->t9_at = now;
}

static void ask(struct app *app, int about, int64_t now)
{
    app->confirm = about;
    app->confirm_at = now;
    app->confirm_act = false; /* Cancel first */
    app->touch_button = -1;
}

static void activate(struct app *app, int code, int64_t now, const struct tm *today)
{
    switch (app->screen) {
    case HOME:
        app->home_focus = app->focus;
        if (code == CALENDAR)
            app_open_calendar(app, today);
        else
            screen(app, (enum screen)code);
        break;
    case METRONOME: case COUNTDOWN: case CONVERTER: case CURRENCY: case POMODORO: case RANDOMIZER: case DATE_CALC: case ENGINEERING: case EVENT_COUNTER: case BINARY:
        break; /* Dedicated input handlers. */
    case STOPWATCH:
        if (code == 0) {
            app->elapsed = elapsed(app, now);
            app->running = !app->running;
            app->started = now;
        } else if (code == 1 && app->running) {
            int64_t total = elapsed(app, now);
            memmove(app->laps + 1, app->laps, (LAP_LIMIT - 1) * sizeof app->laps[0]);
            app->laps[0] = total - app->lap_mark;
            app->lap_mark = total;
            ++app->lap_count;
        } else if (code == 2) {
            app->running = false;
            app->started = app->elapsed = app->lap_mark = app->lap_count = 0;
            memset(app->laps, 0, sizeof app->laps);
        }
        break;
    case CAL_AGENDA:
        if(code<0 && app->calendar_page>0) --app->calendar_page;
        if(code>0 && app->calendar_agenda_count>(unsigned)(app->calendar_page+1)*6) ++app->calendar_page;
        /* The wheel stays on the button just used, or on the one that is left. */
        app->focus=code>0 && app->calendar_agenda_count>(unsigned)(app->calendar_page+1)*6;
        break;
    case CAL_SETTINGS:
        if(code==4) app->calendar_auto=!app->calendar_auto;
        else if(code==5) ask(app,CONFIRM_DISCONNECT,now);
        else app->calendar_request=code;
        break;
    case CALENDAR:
        if(code>100) { app->calendar_day=code-100; app->calendar_page=0; screen(app,CAL_AGENDA); }
        else if(code==2) screen(app,CAL_SETTINGS);
        else {
            int days = days_in_month(app->year, app->month);
            if (code)
                move_month(app, code);
            else
                set_today(app, today);
            /* The buttons follow the day cells, so a month of another length moves them: keep the wheel on this one. */
            if (app->focus >= days)
                app->focus += days_in_month(app->year, app->month) - days;
        }
        break;
    case WORLD_CLOCK:
        app->wc_save_failed = false; /* it was about the last change */
        if (code == app->wc_count) {
            /* Add Time Zone: the map on the city the list was on
             * (wc_selected tracks the focused city; LAX at first). */
            int pos = wc_map_position(&WC_CITIES[app->wc_selected]);
            screen(app, WC_MAP);
            app->wc_map = pos;
            break;
        }
        /* code is the city index: open its detail view. */
        app->wc_selected = app->wc_saved[code];
        screen(app, WC_DETAIL);
        break;
    case WC_DETAIL: ask(app, CONFIRM_CITY, now); break;
    case WC_MAP:
        break;
    case TODO:
        app->save_failed = false; /* it was about the row opened before */
        if (code == app->task_count) {
            app->draft[0] = '\0';
            t9_reset(app);
            screen(app, EDIT_TASK);
            app->focus = T9_ABC; /* the wheel starts on abc, as Q2's T9 */
        } else {
            app->task_index = code;
            screen(app, TASK_ACTIONS);
        }
        break;
    case TASK_ACTIONS:
        if (code)
            ask(app, CONFIRM_DELETE, now);
        else
            task_action(app, code);
        break;
    case EDIT_TASK: edit_task(app, code, now); break;
    case CALCULATOR: calculate(app, code); break;
    case RINGTONE: break; /* Dedicated input handler. */
    }
}

/* The button at a point or, in the gap between two, the nearest one: no gap of a keypad is wider than 8 px. */
static int hit(const struct layout *layout, int x, int y)
{
    int best = -1, near = 5;
    for (int i = 0; i < layout->count; ++i) {
        const struct button *item = &layout->items[i];
        int right = item->x + item->w - 1, bottom = item->y + item->h - 1;
        int across = x < item->x ? item->x - x : x > right ? x - right : 0;
        int down = y < item->y ? item->y - y : y > bottom ? y - bottom : 0;
        int away = across > down ? across : down;
        if (away < near) {
            near = away;
            best = i;
        }
    }
    return best;
}

/* The rows a wheel message moves by, up being 1; what is short of one is kept for the next. */
static int wheel_steps(struct app *app, int travel, int64_t now)
{
    if (!travel)
        return 0;
    /* The card-app protocol sends signed travel, without wheel-lift events. */
    if (now - app->wheel_at >= WHEEL_IDLE_MS ||
        (app->wheel > 0 && travel < 0) || (app->wheel < 0 && travel > 0))
        app->wheel = 0;
    app->wheel_at = now;
    int64_t travel_fine = (int64_t)travel * WHEEL_FINE + app->wheel;
    app->wheel = (int)(travel_fine % app->wheel_units);
    return (int)(travel_fine / app->wheel_units);
}

/* Before the highlight moves: Add Time Zone opens the map on the city it leaves. */
static void wc_follow(struct app *app)
{
    if (app->screen == WORLD_CLOCK && app->focus < app->wc_count)
        app->wc_selected = app->wc_saved[app->focus];
}

static void wheel_move(struct app *app, int travel, int64_t now)
{
    int step = wheel_steps(app, travel, now);
    if (!step)
        return;
    if (app->screen == STOPWATCH) {
        int mode=(app->stopwatch_mode-step)%3;
        app->stopwatch_mode=mode<0?mode+3:mode;
        return;
    }
    if (app->screen == WC_MAP) {
        int next = app->wc_map - step;
        app->wc_map = next < 0 ? 0 : next >= WC_MAP_COUNT ? WC_MAP_COUNT - 1 : next;
        return;
    }

    struct layout layout;
    make_layout(app, &layout);
    int count = list_screen(app) ? list_rows(app) : layout.count;
    if (!count)
        return;
    wc_follow(app);
    int next = app->focus - step;
    app->focus = next < 0 ? 0 : next >= count ? count - 1 : next;
    if (list_screen(app))
        list_reveal(app);
}

/* The steps by which a finger has turned a number since the last look; the first takes a little more than the others. */
static int finger_steps(struct app *app, int y)
{
    int way = app->touch_y - y;
    if (!app->touch_turned && abs(way) <= TOUCH_SLOP) return 0;
    app->touch_turned = true;
    return way / TOUCH_SLOP - app->touch_steps;
}

/* To-Do List and World Clock: the rows move with a finger, and stop at a whole one; a tap opens one. */
static void list_input(struct app *app, const char *message, int64_t now)
{
    struct layout layout;
    make_layout(app, &layout);
    char phase;
    int a, b;
    if (sscanf(message, "t %c %d %d", &phase, &a, &b) == 3) {
        if (phase == 'd') {
            app->wheel = 0;
            app->touch_button = hit(&layout, a, b);
            app->touch_y = b;
            app->touch_top = app->list_top;
        } else if (phase == 'm' && (app->touch_button < 0 || abs(b - app->touch_y) > TOUCH_SLOP)) {
            int top = app->touch_top, by = app->touch_y - b, last = list_top_for(app, list_rows(app) - 1);
            for (; top < last && by >= list_row_h(app, top); ++top)
                by -= list_row_h(app, top);
            for (; top > 0 && by < 0; --top)
                by += list_row_h(app, top - 1);
            app->touch_button = -1;
            app->list_top = top > last ? last : top;
            app->list_shift = top < last && by > 0 ? by : 0;
        } else if (phase == 'u') {
            bool pressed = app->touch_button >= 0 && hit(&layout, a, b) == app->touch_button;
            app->touch_button = -1;
            if (2 * app->list_shift > list_row_h(app, app->list_top)) ++app->list_top;
            app->list_shift = 0;
            if (pressed) {
                wc_follow(app);
                app->focus = layout.items[hit(&layout, a, b)].code;
                activate(app, app->focus, now, NULL);
            }
        }
    } else if (sscanf(message, "k %c %d", &phase, &a) == 2 && phase == 'u') {
        if (a == CENTRE_KEY || a == RETURN_KEY)
            app->wheel = 0;
        if (a == CENTRE_KEY)
            activate(app, app->focus, now, NULL);
        else if (a == RETURN_KEY)
            screen(app, HOME);
    }
}

static void confirm_input(struct app *app, const char *message, int64_t now)
{
    char phase;
    int a, b, travel, about = app->confirm;
    bool chosen = false;
    if (sscanf(message, "w %d", &travel) == 1) {
        int step = wheel_steps(app, travel, now);
        if (step)
            app->confirm_act = step < 0;
        return;
    }
    if (sscanf(message, "t %c %d %d", &phase, &a, &b) == 3) {
        int y = b - pop_y() - pop_top();
        int row = a < POP_X || a >= POP_X + POP_W || y < 0 || y >= POP_ROWS * POP_ROW ? -1 : y / POP_ROW;
        if (phase == 'd') /* not the second half of a double tap: nobody has read the question yet */
            app->touch_button = now - app->confirm_at < DOUBLE_TAP_MS ? -1 : row;
        if (phase != 'u' || row < 0 || row != app->touch_button)
            return;
        app->confirm_act = row;
        chosen = true;
    } else if (sscanf(message, "k %c %d", &phase, &a) == 2 && phase == 'u') {
        if (a == RETURN_KEY)
            app->confirm = CONFIRM_NONE;
        chosen = a == CENTRE_KEY;
    }
    if (!app->confirm || chosen)
        app->touch_button = -1; /* it was a row of the question */
    if (!chosen)
        return;
    app->confirm = CONFIRM_NONE;
    if (!app->confirm_act)
        return;
    if (about == CONFIRM_DELETE)
        task_action(app, 1);
    else if (about == CONFIRM_CITY)
        wc_remove(app);
    else if (about == CONFIRM_RESET)
        extra_action(&app->extra, TOOL_COUNTER, 2, now, NULL);
    else
        app->calendar_request = 5;
}

/* World map picker input: the wheel steps the pin west to east through
 * the cities in longitude order (wc_map is a WC_MAP_ORDER position).
 * A tap on the map moves the pin to the nearest city, a tap on the GMT
 * strip below it picks by longitude alone. Return goes back to the list;
 * a tap on the info panel (or Centre) adds the city, if it is new, to the
 * list, focused on the pin's city. */
/* The place in the middle of a pixel. Without fractions a finger on Vienna's pin picked Prague. */
static double map_lon(int x)
{
    return (x - WC_MAP_X + .5) * 360 / WC_MAP_W - 180;
}

static double map_lat(int y)
{
    return WC_MAP_LAT_TOP - (y - WC_MAP_Y + .5) * WC_MAP_LAT_SPAN / WC_MAP_H;
}

static void world_clock_map_input(struct app *app, const char *message)
{
    char phase;
    int a, b;
    if (sscanf(message, "t %c %d %d", &phase, &a, &b) == 3) {
        /* Touch regions: 0 map, 1 GMT strip, 2 info panel, -1 elsewhere. */
        int region = -1;
        if (a >= WC_MAP_X && a < WC_MAP_X + WC_MAP_W &&
            b >= WC_MAP_Y && b < WC_MAP_Y + WC_MAP_H)
            region = 0;
        else if (a >= WC_MAP_X && a < WC_MAP_X + WC_MAP_W &&
                 b >= WC_MAP_STRIP_Y && b < WC_MAP_INFO_Y)
            region = 1;
        else if (b >= WC_MAP_INFO_Y && b < WC_MAP_INFO_Y + WC_MAP_INFO_H)
            region = 2;
        if (phase == 'd') {
            app->wheel = 0;
            app->touch_button = region;
            return;
        }
        if (phase != 'u')
            return;
        bool pressed = region >= 0 && region == app->touch_button;
        app->touch_button = -1;
        if (!pressed)
            return;
        if (region == 0)
            app->wc_map = wc_map_position(wc_nearest_city(map_lon(a), map_lat(b)));
        else if (region == 1)
            app->wc_map = wc_map_position(wc_nearest_longitude(map_lon(a)));
        else {
            wc_add(app);
        }
    } else if (sscanf(message, "k %c %d", &phase, &a) == 2 && phase == 'u') {
        if (a == CENTRE_KEY || a == RETURN_KEY)
            app->wheel = 0;
        if (a == CENTRE_KEY) {
            wc_add(app);
        } else if (a == RETURN_KEY) {
            list_open(app, WORLD_CLOCK, 0);
        }
    }
}

static void timer_adjust(struct app *app, int field, int delta)
{
    CountdownState *t=&app->extra.countdown;
    if (t->running || field<0 || field>2) return;
    int seconds=(int)(t->remaining_ms/1000);
    int parts[3]={seconds/3600,seconds/60%60,seconds%60};
    int limit=field==0?24:60;
    parts[field]=((parts[field]+delta)%limit+limit)%limit;
    t->remaining_ms=t->preset_ms=(int64_t)(parts[0]*3600+parts[1]*60+parts[2])*1000;
    app->timer_started=false;
    app->timer_alarm=false;
}

static void timer_action(struct app *app, int code, int64_t now)
{
    CountdownState *t=&app->extra.countdown;
    if(code<3) {
        if(!t->running && !app->timer_started && !app->timer_alarm) app->timer_edit=!app->timer_edit;
        return;
    }
    app->timer_edit=false;
    if(code==3) {
        t->running=false;
        t->remaining_ms=t->preset_ms;
        app->timer_started=app->timer_alarm=false;
        app->focus=0;
    } else if(app->timer_alarm) {
        app->timer_alarm=app->timer_started=false;
        t->remaining_ms=t->preset_ms;
        app->focus=0;
    } else if(t->running) {
        t->remaining_ms=t->due_ms>now?t->due_ms-now:0;
        t->running=false;
    } else if(t->remaining_ms>0) {
        t->due_ms=now+t->remaining_ms;
        t->running=true;
        app->timer_started=true;
        app->focus=4;
    }
}

static void timer_input(struct app *app,const char *message,int64_t now)
{
    int travel, a,b; char phase;
    if(sscanf(message,"w %d",&travel)==1) {
        int step=wheel_steps(app,travel,now);
        if(app->timer_edit) timer_adjust(app,app->focus,-step);
        else {
            int min=app->timer_started||app->timer_alarm?3:0;
            int next=app->focus-step;
            app->focus=next<min?min:next>4?4:next;
        }
    } else if(sscanf(message,"k %c %d",&phase,&a)==2 && phase=='u') {
        if(a==CENTRE_KEY) timer_action(app,app->focus,now);
        else if(a==RETURN_KEY) {
            if(app->timer_edit) app->timer_edit=false;
            else screen(app,HOME);
        }
    } else if(sscanf(message,"t %c %d %d",&phase,&a,&b)==3) {
        struct layout layout; make_layout(app,&layout);
        int index=hit(&layout,a,b);
        if(phase=='d') {
            app->touch_button=index;
            app->touch_y=b;
        } else if(phase=='m' || phase=='u') {
            int field=app->touch_button;
            if(phase=='u') app->touch_button=-1;
            if(field<0) return;
            if(field<3 && !app->timer_started && !app->timer_alarm) {
                int steps=finger_steps(app,b);
                if(!steps && phase=='m') return;
                app->focus=field;
                if(steps) {
                    timer_adjust(app,field,steps);
                    app->touch_steps+=steps; /* timer fields wrap */
                }
                else if(app->touch_turned || index!=field) return;
                else if(b<77) timer_adjust(app,field,-1);
                else if(b>=159) timer_adjust(app,field,1);
                else app->timer_edit=!app->timer_edit;
            } else if(phase=='u' && field>=3 && index==field) {
                app->focus=field;
                timer_action(app,field,now);
            }
        }
    }
}


/* The wheel to the control with this code, or to the one it is on when there is none. */
static void tool_focus(struct app *app,int code)
{
    struct layout layout;
    make_layout(app,&layout);
    for(int i=0;i<layout.count;i++)
        if(layout.items[i].code==code) app->focus=i;
}
void app_open_tool(struct app *app,enum screen tool)
{
    screen(app,tool);
    if(tool_screen(app)) tool_focus(app,tool==DATE_CALC?CARD+2:tool==ENGINEERING||tool==CONVERTER?CARD:tool==CURRENCY?CARD+1:tool==BINARY?1:0);
}

bool typed_write(const struct app *app, char *text, size_t size)
{
    if (app->screen == EDIT_TASK && *app->draft)
        snprintf(text, size, "%s\n", app->draft);
    else if (app->screen == CALCULATOR && !app->error && (app->op || strcmp(app->number, "0")))
        snprintf(text, size, "%.17g %c %d %s\n", app->total, app->op ? app->op : '=', app->entering, app->number);
    else if (app->screen == RINGTONE && app->clip_duration)
        snprintf(text, size, "%d %d %s\n", app->clip_start, app->clip_length, app->clip_path);
    else if (app->screen == WC_MAP)
        snprintf(text, size, "%s\n", WC_CITIES[WC_MAP_ORDER[app->wc_map]].code);
    else if (app->screen == CURRENCY)
        snprintf(text, size, "%d %s\n", app->currency.keys.fresh, app->currency.keys.entry);
    else if (app->screen == COUNTDOWN && !app->extra.countdown.running && !app->timer_started && !app->timer_alarm)
        snprintf(text, size, "%d\n", (int)(app->extra.countdown.remaining_ms / 1000));
    else
        return extra_write(&app->extra, tool_kind(app), text, size);
    return true;
}

void typed_read(struct app *app, char *text)
{
    size_t length = strcspn(text, "\n");
    if (!length || strcmp(text + length, "\n"))
        return;
    text[length] = '\0';
    if (app->screen == TODO && length <= TASK_LENGTH && !app->load_failed && app->task_count < TASK_LIMIT) {
        for (size_t i = 0; i < length; ++i)
            if (text[i] < ' ' || text[i] > '~')
                return;
        t9_reset(app);
        screen(app, EDIT_TASK);
        app->focus = T9_ABC;
        strcpy(app->draft, text);
    } else if (app->screen == CALCULATOR) {
        char *end, op = 0, number[32] = "", more;
        int entering = 0;
        double total = strtod(text, &end);
        if (end == text || !isfinite(total) || sscanf(end, " %c %d %31s %c", &op, &entering, number, &more) != 3 ||
            !strchr("+-*/=", op) || (entering != 0 && entering != 1) || strlen(number) > (entering ? 14 : 20) ||
            number[strspn(number, entering ? "0123456789." : "0123456789.+-e")])
            return;
        app->total = total;
        app->op = op == '=' ? 0 : op;
        app->entering = entering;
        strcpy(app->number, number);
    } else if (app->screen == RINGTONE) { /* for the same song only, and as long as it has this part */
        int start, clip, path = 0;
        if (sscanf(text, "%d %d %n", &start, &clip, &path) == 2 && path && !strcmp(text + path, app->clip_path) &&
            clip >= 5 && clip <= 30 && start >= 0 && start <= app->clip_duration - clip) {
            app->clip_start = start;
            app->clip_length = clip;
        }
    } else if (app->screen == WORLD_CLOCK && !app->wc_load_failed) {
        for (int i = 0; i < WC_MAP_COUNT; ++i)
            if (!strcmp(text, WC_CITIES[WC_MAP_ORDER[i]].code)) {
                screen(app, WC_MAP);
                app->wc_map = i;
            }
    } else if (app->screen == CURRENCY)
        converter_read(&app->currency.keys, text);
    else if (app->screen == COUNTDOWN) { /* whole seconds up to 23:59:59, as the pickers have */
        char *end;
        long seconds = strtol(text, &end, 10);
        if (end != text && !*end && seconds >= 0 && seconds <= 86399 && !app->timer_started && !app->extra.countdown.running)
            app->extra.countdown.remaining_ms = app->extra.countdown.preset_ms = seconds * INT64_C(1000);
    } else if (extra_read(&app->extra, tool_kind(app), text) && app->screen == BINARY)
        tool_focus(app, 1); /* another base has other keys */
}
enum { ROLL_MS=320, ROLL_STEP=64 };
int app_rolling(const struct app *app,int64_t now)
{
    int64_t left=app->screen==RANDOMIZER?app->rolled_until-now:0;
    return left>0?(int)((left-1)%ROLL_STEP)+1:0;
}
static void tool_action(struct app *app,const struct button *item,int64_t now,const struct tm *today)
{
    if(is_card(item)) {
        app->tool_edit=!app->tool_edit;
        app->tool_run=0;
        return;
    }
    app->tool_edit=false;
    if(app->screen==CURRENCY) {
        if(item->code==REFRESH) app->currency.request=true;
        else converter_key(&app->currency.keys,item->code);
        return;
    }
    if(app->screen==EVENT_COUNTER && item->code==2) {
        if(app->extra.counter.values[app->extra.counter.selected]) ask(app,CONFIRM_RESET,now);
        return;
    }
    extra_action(&app->extra,tool_kind(app),item->code,now,today);
    if(app->screen==RANDOMIZER) app->rolled_until=item->code || app->still?0:now+ROLL_MS;
    if(app->screen==BINARY && item->code==BIN_BASE) tool_focus(app,BIN_BASE); /* the keys before it changed */
}
static int tool_adjust(struct app *app,int card,int steps,int64_t now)
{
    if(app->screen==METRONOME) {
        int old=app->extra.metro.bpm;
        metronome_turn(&app->extra.metro,steps,now);
        return app->extra.metro.bpm-old;
    }
    if(app->screen!=CURRENCY) return extra_adjust(&app->extra,tool_kind(app),card,steps);
    int *which=card==1?&app->currency.keys.from:&app->currency.keys.to, count=currency_count();
    *which=((*which+steps)%count+count)%count; /* the list goes round */
    return steps;
}
/* A value with a long way to go speeds up while the wheel keeps turning fast. */
static void tool_turn(struct app *app,int card,int steps,int64_t now)
{
    int size=steps<0?-steps:steps, times=1;
    app->tool_run=now-app->tool_at<150*(int64_t)size?app->tool_run+size:0;
    app->tool_at=now;
    if(app->screen==RANDOMIZER) times=app->tool_run>=24?100:app->tool_run>=8?10:1;
    else if(app->screen==DATE_CALC && card==2) times=app->tool_run>=8?10:1;
    else if(app->screen==ENGINEERING || app->screen==METRONOME) times=app->tool_run>=8?5:1;
    else if(app->screen==CURRENCY) times=app->tool_run>=14?3:1;
    tool_adjust(app,card,steps*times,now);
}
static void tool_input(struct app *app,const char *message,int64_t now,const struct tm *today)
{
    struct layout layout;
    int travel,a,b; char phase;
    make_layout(app,&layout);
    if(app->focus>=layout.count) app->focus=layout.count-1;
    const struct button *on=&layout.items[app->focus];
    if(sscanf(message,"w %d",&travel)==1) {
        int step=wheel_steps(app,travel,now);
        if(!step) return;
        if(app->tool_edit && is_card(on)) tool_turn(app,on->code-CARD,-step,now);
        else {
            int next=app->focus-step;
            app->focus=next<0?0:next>=layout.count?layout.count-1:next;
        }
    } else if(sscanf(message,"k %c %d",&phase,&a)==2 && phase=='u') {
        if(a==CENTRE_KEY || a==RETURN_KEY) app->wheel=0;
        if(a==CENTRE_KEY) tool_action(app,on,now,today);
        else if(a==RETURN_KEY) {
            if(app->tool_edit) app->tool_edit=false;
            else screen(app,HOME);
        }
    } else if(sscanf(message,"t %c %d %d",&phase,&a,&b)==3) {
        int index=hit(&layout,a,b);
        if(phase=='d') {
            app->wheel=0;
            app->touch_button=index;
            app->touch_y=b;
        } else if(phase=='m' || phase=='u') {
            int from=app->touch_button;
            if(phase=='u') app->touch_button=-1;
            if(from<0 || from>=layout.count) return;
            const struct button *item=&layout.items[from];
            /* A drag turns a card too, at once; but passing over a category would lose the units chosen in this one. */
            bool late=app->screen==CONVERTER && item->code==CARD && phase=='m';
            if(late && abs(app->touch_y-b)>TOUCH_SLOP) {
                app->focus=from; /* it is lit, as the others are */
                app->tool_edit=false;
                app->touch_turned=true;
            }
            int steps=is_card(item) && !late?finger_steps(app,b):0;
            if(steps) {
                app->focus=from;
                app->tool_edit=false;
                app->touch_steps+=tool_adjust(app,item->code-CARD,steps,now);
            } else if(phase=='u' && index==from && !app->touch_turned) {
                if(app->focus!=from) app->tool_edit=false;
                app->focus=from;
                tool_action(app,item,now,today);
            }
        }
    }
}

static int clip_clamp(int n,int lo,int hi)
{
    return n<lo?lo:n>hi?hi:n;
}
/* The song lies on a card, 6 px inside it: so its first and last sounds and the handles are clear of the edges. */
enum { SONG_X=20, SONG_W=335 };
static int song_x(const struct app *app,int second) { return SONG_X+(int)((int64_t)SONG_W*second/app->clip_duration); }
/* Use the visible edges for touch as well. Narrow parts have stacked handles. */
static bool song_edges(const struct app *app,int *left,int *right)
{
    *left=song_x(app,app->clip_start);
    *right=song_x(app,app->clip_start+app->clip_length);
    if(*right-*left<3) *right=*left+3;
    if(*right>SONG_X+SONG_W) { *right=SONG_X+SONG_W; *left=*right-3; }
    return *right-*left<12;
}
static void clip_adjust(struct app *app,int field,int target)
{
    int end=app->clip_start+app->clip_length;
    if(field==0) {
        app->clip_start=clip_clamp(target,end>30?end-30:0,end-5);
        app->clip_length=end-app->clip_start;
    } else {
        int limit=app->clip_start+30;
        if(limit>app->clip_duration) limit=app->clip_duration;
        app->clip_length=clip_clamp(target,app->clip_start+5,limit)-app->clip_start;
    }
    app->clip_status=0;
}
static int clip_button(int x,int y)
{
    if(y>=205&&y<233) return x<129?1:x<247?0:2; /* Start, the length, End */
    if(y>=251&&y<=303) return x<WIDTH/2?3:4; /* Preview, Save */
    return -1;
}
static void clip_input(struct app *app,const char *message,int64_t now)
{
    int travel,x,y; char phase;
    if(app->clip_duration<5) {
        if(sscanf(message,"k %c %d",&phase,&x)==2 && phase=='u' && x==RETURN_KEY) app->quit=true;
        return;
    }
    if(sscanf(message,"w %d",&travel)==1) {
        int step=wheel_steps(app,travel,now);
        if(app->clip_edit && app->clip_focus<3) {
            if(app->clip_focus==0) {
                app->clip_start=clip_clamp(app->clip_start-step,0,app->clip_duration-app->clip_length);
                app->clip_status=0;
            } else {
                int field=app->clip_focus-1;
                clip_adjust(app,field,app->clip_start+(field?app->clip_length:0)-step);
            }
        } else app->clip_focus=clip_clamp(app->clip_focus-step,0,4);
    } else if(sscanf(message,"k %c %d",&phase,&x)==2 && phase=='u') {
        if(x==RETURN_KEY) {
            if(app->clip_edit) app->clip_edit=false;
            else app->quit=true;
        } else if(x==CENTRE_KEY) {
            if(app->clip_focus<3) app->clip_edit=!app->clip_edit;
            else app->clip_request=app->clip_focus-2;
        }
    } else if(sscanf(message,"t %c %d %d",&phase,&x,&y)==3) {
        int target=clip_clamp((int)((int64_t)(x-SONG_X)*app->clip_duration/SONG_W),0,app->clip_duration);
        if(phase=='d') {
            app->touch_button=clip_button(x,y);
            app->clip_drag=0;
            if(y>=85&&y<=202) {
                int left,right;
                bool stacked=song_edges(app,&left,&right);
                int dl=abs(x-left),dr=abs(x-right);
                if(stacked && dl<=8 && dr<=8) app->clip_drag=y<143?1:2;
                else if(dl<=8 && dl<=dr) app->clip_drag=1;
                else if(dr<=8) app->clip_drag=2;
                else app->clip_drag=3;
                if(app->clip_drag==3)
                    app->clip_drag_offset=(x>=left&&x<=right)?target-app->clip_start:app->clip_length/2;
                else app->clip_drag_offset=x;
            }
        }
        if(app->clip_drag && (phase=='d'||phase=='m'||phase=='u')) {
            if(app->clip_drag==3) {
                app->clip_start=clip_clamp(target-app->clip_drag_offset,0,app->clip_duration-app->clip_length);
                app->clip_status=0;
            } else {
                app->clip_focus=app->clip_drag;
                /* A tap selects the handle. Converting its rounded pixel back
                   to seconds can shift the selection even without a drag. */
                if(x!=app->clip_drag_offset) {
                    clip_adjust(app,app->clip_focus-1,target);
                    app->clip_drag_offset=x;
                }
            }
            if(phase=='u') app->clip_drag=0;
        } else if(phase=='u') {
            int button=clip_button(x,y);
            bool pressed=button>=0 && button==app->touch_button;
            app->touch_button=-1;
            if(pressed) {
                app->clip_focus=button;
                app->clip_edit=button<3;
                if(button>2) app->clip_request=button-2;
            }
        }
    }
}
void app_input(struct app *app, const char *message, int64_t now, const struct tm *today)
{
    sscanf(message, "t %*c %d %d", &app->finger_x, &app->finger_y);
    if (!strncmp(message, "t d", 3)) {
        app->touch_turned = false;
        app->touch_steps = 0;
    }
    if(app->confirm) { confirm_input(app,message,now); return; }
    if(app->screen==RINGTONE) { clip_input(app,message,now); return; }
    if(app->screen==COUNTDOWN) { timer_input(app,message,now); return; }
    if(tool_screen(app)) { tool_input(app,message,now,today); return; }
    int travel;
    if (sscanf(message, "w %d", &travel) == 1) {
        wheel_move(app, travel, now);
        return;
    }

    if (list_screen(app)) {
        list_input(app, message, now);
        return;
    }
    if (app->screen == WC_MAP) {
        world_clock_map_input(app, message);
        return;
    }
    struct layout layout;
    make_layout(app, &layout);
    char phase;
    int a, b;
    if (sscanf(message, "t %c %d %d", &phase, &a, &b) == 3) {
        int index = hit(&layout, a, b);
        if (phase == 'd') {
            app->wheel = 0;
            app->touch_button = index;
        }
        if (phase == 'u') {
            bool pressed = index >= 0 && index == app->touch_button;
            app->touch_button = -1;
            if (pressed) {
                app->focus = index;
                activate(app, layout.items[index].code, now, today);
            }
        }
    } else if (sscanf(message, "k %c %d", &phase, &a) == 2 && phase == 'u') {
        if (a == CENTRE_KEY || a == RETURN_KEY)
            app->wheel = 0;
        if (a == CENTRE_KEY && app->screen == STOPWATCH)
            activate(app,0,now,today);
        else if (a == CENTRE_KEY && app->focus < layout.count)
            activate(app, layout.items[app->focus].code, now, today);
        if (a == RETURN_KEY) {
            if (app->screen == HOME)
                app->quit = true;
            else if ((app->screen == CAL_SETTINGS || app->screen == CAL_AGENDA))
                screen(app,CALENDAR);
            else if (app->screen == WC_DETAIL) {
                /* Back to the list, focused on the city just viewed. */
                int row = 0;
                while (row < app->wc_count && app->wc_saved[row] != app->wc_selected) ++row;
                list_open(app, WORLD_CLOCK, row);
            } else if (app->screen == EDIT_TASK || app->screen == TASK_ACTIONS)
                list_open(app, TODO, app->screen == TASK_ACTIONS ? app->task_index : app->task_count);
            else
                screen(app, HOME);
        }
    }
}

/* Q2 Pod's own faces, by what they write: rows and lines, second lines, the bar's title, buttons, a
 * pop-up's title and its rows, a tool's result, the clocks' digits. */
enum role { BODY, SMALL, TITLE, BUTTON, POP_TITLE, POP_TEXT, BIG, DIGITS };
enum align { LEFT, CENTRE, RIGHT };
enum { PHRASE_SIZE = 256 };

static const Face *face(enum role role)
{
    static const Face faces[2][8] = {
        {FACE_R17, FACE_R14, FACE_R17, FACE_R18, FACE_R17, FACE_R15, FACE_R28, FACE_RD},
        {FACE_H19, FACE_R14, FACE_H15, FACE_H15, FACE_H15, FACE_H16, FACE_H26, FACE_HD},
    };
    static const Face modern_title = FACE_B18;
    return role == TITLE && LOOK.theme == 2 ? &modern_title : &faces[LOOK.classic][role];
}

static uint32_t blend(uint32_t bg, uint32_t fg, unsigned alpha)
{
    unsigned rb = ((bg & 0xff00ff) * (255 - alpha) + (fg & 0xff00ff) * alpha) >> 8;
    unsigned g = ((bg & 0x00ff00) * (255 - alpha) + (fg & 0x00ff00) * alpha) >> 8;
    return (rb & 0xff00ff) | (g & 0x00ff00);
}

static int first_row = 0, end_row = HEIGHT; /* what is drawn: all, but for app_draw_running() */
static void fill(uint32_t *pixels, unsigned stride, int x, int y, int w, int h, uint32_t color)
{
    /* Logical (x, y) is (HEIGHT - 1 - y, x) in the Q2 portrait buffer. */
    int left = y + h > end_row ? HEIGHT - end_row : HEIGHT - y - h;
    int right = y < first_row ? HEIGHT - first_row : HEIGHT - y;
    for (int column = x < 0 ? 0 : x; column < x + w && column < WIDTH; ++column) {
        uint32_t *row = pixels + column * stride;
        for (int px = left; px < right; ++px)
            row[px] = 0xff000000u | color;
    }
}

static void plot(uint32_t *pixels, unsigned stride, int x, int y, uint32_t color, unsigned alpha)
{
    if (!alpha || x < 0 || x >= WIDTH || y < first_row || y >= end_row)
        return;
    uint32_t *pixel = &pixels[x * stride + HEIGHT - 1 - y];
    *pixel = 0xff000000u | (alpha == 255 ? color : blend(*pixel, color, alpha));
}

/* Coverage of a rounded box's pixel, four samples each way at the corners. */
static unsigned round_alpha(int x, int y, int w, int h, int radius)
{
    if (x < 0 || y < 0 || x >= w || y >= h)
        return 0;
    int cx = x < radius ? radius : x >= w - radius ? w - radius : -1;
    int cy = y < radius ? radius : y >= h - radius ? h - radius : -1;
    if (cx < 0 || cy < 0)
        return 255;
    int hits = 0, from = 2 * x + 1 - 2 * cx, down = 2 * y + 1 - 2 * cy, away = from * from + down * down;
    if (away <= (2 * radius - 2) * (2 * radius - 2) || away >= (2 * radius + 2) * (2 * radius + 2))
        return away <= radius * radius * 4 ? 255 : 0; /* well inside or outside */
    for (int sy = 0; sy < 4; sy++)
        for (int sx = 0; sx < 4; sx++) {
            int dx = x * 8 + sx * 2 + 1 - cx * 8, dy = y * 8 + sy * 2 + 1 - cy * 8;
            hits += dx * dx + dy * dy <= radius * radius * 64;
        }
    return (unsigned)(hits * 255 / 16);
}

static void round_fill(uint32_t *pixels, unsigned stride, int x, int y, int w, int h, int radius, uint32_t color)
{
    if (y >= end_row || y + h <= first_row) return;
    for (int col = 0; col < w; col++) {
        int edge = 0;
        for (unsigned alpha; edge < h / 2 && (alpha = round_alpha(col, edge, w, h, radius)) < 255; ++edge) {
            plot(pixels, stride, x + col, y + edge, color, alpha);
            plot(pixels, stride, x + col, y + h - 1 - edge, color, alpha);
        }
        fill(pixels, stride, x + col, y + edge, 1, h - 2 * edge, color);
    }
}

static void disc(uint32_t *pixels, unsigned stride, int cx, int cy, int r, uint32_t color)
{
    round_fill(pixels, stride, cx - r, cy - r, 2 * r + 1, 2 * r + 1, r, color);
}

/* A line with round ends, width px thick (under 5). A pixel is measured only within 3 px of the
 * line's course; most of its box is not even looked at. */
static void stroke(uint32_t *pixels, unsigned stride, int x0, int y0, int x1, int y1, float width, uint32_t color)
{
    int dx = x1 - x0, dy = y1 - y0, length2 = dx * dx + dy * dy;
    int top = (y0 < y1 ? y0 : y1) - 3, bottom = (y0 > y1 ? y0 : y1) + 3;
    int beside = dx ? 3 * abs(dy) / abs(dx) + 5 : bottom - top; /* at least 3 px from the course, in rows */
    for (int x = (x0 < x1 ? x0 : x1) - 3; x <= (x0 > x1 ? x0 : x1) + 3; ++x) {
        int course = y0 + (dx ? (x - x0) * dy / dx : 0);
        int from = course - beside > top ? course - beside : top, to = course + beside < bottom ? course + beside : bottom;
        for (int y = from; y <= to; ++y) {
            int px = x - x0, py = y - y0, off = px * dy - py * dx;
            if ((int64_t)off * off > 9 * (int64_t)length2)
                continue;
            float t = length2 ? (float)(px * dx + py * dy) / (float)length2 : 0;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            float ax = (float)px - t * (float)dx, ay = (float)py - t * (float)dy;
            float cover = width / 2 + 0.5f - sqrtf(ax * ax + ay * ay);
            plot(pixels, stride, x, y, color, cover <= 0 ? 0 : cover >= 1 ? 255 : (unsigned)(cover * 255));
        }
    }
}

static int glyph(const Face *f, char c)
{
    unsigned char code = (unsigned char)c;
    if (code < f->first || code > f->last)
        code = f->last > '?' ? '?' : f->first; /* the digits have no question mark */
    return code - f->first;
}

/* Text in Q2 Pod's language is drawn from its own file (q2_lang.h), at the size the role has in the
 * app's faces or a smaller one that fits. English, and what the owner typed, are the app's own. */
static const struct { unsigned char size, slot_cap; } PHRASE[] = {
    [BODY] = {17, 12}, [SMALL] = {14, 10}, [TITLE] = {17, 12}, [BUTTON] = {18, 13},
    [POP_TITLE] = {17, 12}, [POP_TEXT] = {15, 11}, [BIG] = {28, 20}, [DIGITS] = {28, 20},
};
static bool verbatim; /* what is drawn now is the owner's own words */

/* The next character of UTF-8, with its bytes in letter; 0xfffd for half of one. */
static unsigned next_letter(const char **text, char letter[5])
{
    const unsigned char *p = (const unsigned char *)*text;
    unsigned code = *p++;
    int more = code < 0xc0 ? 0 : code < 0xe0 ? 1 : code < 0xf0 ? 2 : 3;
    if (more)
        code &= 0x3fu >> more;
    else if (code >= 0x80)
        code = 0xfffd;
    for (; more && (*p & 0xc0) == 0x80; --more)
        code = code << 6 | (*p++ & 0x3fu);
    size_t n = (size_t)((const char *)p - *text);
    memcpy(letter, *text, n);
    letter[n] = 0;
    *text += n;
    return more ? 0xfffd : code;
}

static void add_ink(void *context, int x, int y, unsigned alpha)
{
    unsigned *sum = context;
    *sum = *sum * 31 + (unsigned)(x * WIDTH + y) * 16 + alpha;
}
/* Whether the language's file has this letter: q2l_draw() does not say so, but gives the picture of "?" without it, and
 * none of either in English. */
static bool has_letter(const char *letter)
{
    unsigned ink = 0, none = 0;
    int size = PHRASE[BODY].size;
    q2l_draw(letter, size, size, 0, 0, WIDTH, add_ink, &ink);
    q2l_draw("?", size, size, 0, 0, WIDTH, add_ink, &none);
    return ink != none;
}

/* The owner's own words in letters that there are pictures of. English has only ASCII, and a language's file no more than its
 * own texts need. Any other letter is drawn without its accent, and one that has no such form as a single "?". */
static void readable(char *out, size_t size, const char *text)
{
    static const struct { unsigned short first, last; const char *with; } plain[] = {
        {0xa0, 0xa1, " !"}, {0xb5, 0xb5, GLYPH_MICRO}, {0xb7, 0xb7, GLYPH_DOT},
        {0xc0, 0x17f, "AAAAAA?CEEEEIIIIDNOOOOO" GLYPH_TIMES "OUUUUY??aaaaaa?ceeeeiiiidnooooo" GLYPH_DIVIDE "ouuuuy?y"
                      "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIi??JjKkkLlLlLlLlLlNnNnNnnNnOoOoOo??RrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs"},
        {0x1a0, 0x1a1, "Oo"}, {0x1af, 0x1b0, "Uu"}, {0x218, 0x21b, "SsTt"},
        {0x1ea0, 0x1ef9, "AaAaAaAaAaAaAaAaAaAaAaAaEeEeEeEeEeEeEeEeIiIiOoOoOoOoOoOoOoOoOoOoOoOoUuUuUuUuUuUuUuYyYyYyYy"},
        {0x2010, 0x2015, "------"}, {0x2018, 0x201f, "''''\"\"\"\""}, {0x2022, 0x2022, GLYPH_DOT}, {0x2026, 0x2026, GLYPH_ELLIPSIS},
        {0x202f, 0x202f, " "}, {0x2212, 0x2212, GLYPH_MINUS}, {0x3000, 0x3000, " "}};
    static const struct { unsigned short code; const char *with; } pairs[] = {
        {0xc6, "AE"}, {0xde, "Th"}, {0xdf, "ss"}, {0xe6, "ae"}, {0xfe, "th"}, {0x132, "IJ"}, {0x133, "ij"}, {0x152, "OE"}, {0x153, "oe"}};
    size_t n = 0;
    while (*text) {
        char letter[5];
        const char *as = letter;
        unsigned code = next_letter(&text, letter);
        if ((letter[0] & 0x80) && !has_letter(letter)) {
            strcpy(letter, "?");
            for (unsigned i = 0; i < sizeof plain / sizeof *plain; ++i)
                if (code >= plain[i].first && code <= plain[i].last)
                    letter[0] = plain[i].with[code - plain[i].first];
            for (unsigned i = 0; i < sizeof pairs / sizeof *pairs; ++i)
                if (code == pairs[i].code)
                    as = pairs[i].with;
            /* an accent of its own, or what joins two emoji or picks their form, belongs to the letter before it */
            if ((code >= 0x300 && code < 0x370) || (code >= 0x200b && code < 0x2010) || (code >= 0xfe00 && code < 0xfe10))
                as = "";
        }
        size_t w = strlen(as);
        if (n + w >= size)
            break;
        memcpy(out + n, as, w);
        n += w;
    }
    out[n] = 0;
}

/* text as q2_lang.h draws it, its signs as Unicode, or false when the app's own face does. */
static bool translated(char *out, size_t size, const char *text)
{
    static const char *const signs[] = {[031] = "\u00b5", [032] = "\u03a9", [033] = "\u2026", [034] = "\u00f7",
                                        [035] = "\u00d7", [036] = "\u2212", [037] = "\u00b7"};
    if (!q2l_on())
        return false;
    const char *phrase = verbatim ? text : q2l_text(text);
    bool foreign = phrase != text;
    size_t n = 0;
    for (const char *c = phrase; *c; ++c) {
        unsigned char code = (unsigned char)*c;
        const char *sign = code >= 031 && code <= 037 ? signs[code] : NULL;
        size_t w = sign ? strlen(sign) : 1;
        if (n + w >= size)
            break;
        memcpy(out + n, sign ? sign : c, w);
        n += w;
        foreign = foreign || code >= 0x80;
    }
    out[n] = 0;
    return foreign;
}
/* The size for w pixels; the text loses its end, for an ellipsis, when even the smallest is too wide. */
static int phrase_fit(char *text, size_t size, enum role role, int w)
{
    int fit = q2l_fit(text, PHRASE[role].size, w);
    if (q2l_width(text, fit) <= w)
        return fit;
    size_t n = strlen(text);
    if (n > size - 4)
        n = size - 4;
    do {
        while (n && ((unsigned char)text[n - 1] & 0xc0) == 0x80)
            --n;
        if (n)
            --n;
        strcpy(text + n, "\u2026");
    } while (n && q2l_width(text, fit) > w);
    return fit;
}
static int text_width(enum role role, const char *text);
/* The width label() gives text in w pixels. */
static int label_width(enum role role, const char *text, int w)
{
    char phrase[PHRASE_SIZE];
    if (!translated(phrase, sizeof phrase, text))
        return text_width(role, text);
    return q2l_width(phrase, phrase_fit(phrase, sizeof phrase, role, w));
}

static int text_width(enum role role, const char *text)
{
    const Face *f = face(role);
    int width = 0;
    for (; *text; ++text)
        width += f->advance[glyph(f, *text)];
    return width;
}

static void draw_text(uint32_t *pixels, unsigned stride, enum role role, int x, int y, const char *text, uint32_t color)
{
    const Face *f = face(role);
    for (; *text; ++text) {
        int index = glyph(f, *text), w = f->advance[index] + 2;
        const unsigned char *bitmap = f->pixels + f->offset[index];
        for (int row = 0, i = 0; row < f->height; ++row)
            for (int col = 0; col < w; ++col, ++i)
                plot(pixels, stride, x - 1 + col, y + row, color, (bitmap[i / 2] >> i % 2 * 4 & 15) * 17u);
        x += w - 2;
    }
}

/* Copy text into out, cut with an ellipsis so it fits max_width; tail keeps
 * the end instead (the task editor shows what was just typed). */
static void fit_text(char *out, size_t size, enum role role, const char *text, int max_width, bool tail)
{
    const Face *f = face(role);
    size_t length = strlen(text);
    if (text_width(role, text) <= max_width) {
        snprintf(out, size, "%s", text);
        return;
    }
    int room = max_width - text_width(role, GLYPH_ELLIPSIS), used = 0;
    size_t n = 0;
    while (n < length && n + 2 < size) {
        int w = f->advance[glyph(f, text[tail ? length - 1 - n : n])];
        if (used + w > room)
            break;
        used += w;
        ++n;
    }
    if (tail)
        snprintf(out, size, GLYPH_ELLIPSIS "%s", text + length - n);
    else
        snprintf(out, size, "%.*s" GLYPH_ELLIPSIS, (int)n, text);
}

/* Greedy word wrap into at most max_lines lines; a word wider than the
 * line breaks between letters, and overflow ends the last line in an
 * ellipsis. Returns the line count (at least 1). */
static int wrap_lines(const char *text, int width, char lines[][TASK_LENGTH + 4], int max_lines)
{
    const Face *f = face(BODY);
    char own[TASK_LENGTH + 4];
    bool foreign = false; /* label() draws a line with such a letter from the language's file, and one without in the app's face */
    int count = 0;
    readable(own, sizeof own, text);
    text = own;
    for (const char *c = own; *c; ++c)
        foreign = foreign || (*c & 0x80);
    while (count < max_lines) {
        while (*text == ' ')
            ++text;
        size_t n = 0, cut = 0;
        int used = 0;
        while (text[n]) {
            char letter[5];
            const char *next = text + n;
            next_letter(&next, letter);
            int w = f->advance[glyph(f, letter[0])], theirs = foreign ? q2l_width(letter, PHRASE[BODY].size) : 0;
            if (theirs > w)
                w = theirs;
            if (n && used + w > width)
                break;
            used += w;
            n = (size_t)(next - text);
            if (text[n - 1] == ' ')
                cut = n - 1;
        }
        if (text[n] && text[n] != ' ' && cut)
            n = cut;
        snprintf(lines[count++], TASK_LENGTH + 4, "%.*s", (int)n, text);
        text += n;
        while (*text == ' ')
            ++text;
        if (!*text)
            return count;
    }
    /* More text than lines: mark the cut on the last line. */
    char last[2 * TASK_LENGTH + 8];
    snprintf(last, sizeof last, "%s%s", lines[count - 1], text);
    if (foreign) {
        phrase_fit(last, sizeof last, BODY, width);
        snprintf(lines[count - 1], TASK_LENGTH + 4, "%.*s", TASK_LENGTH + 3, last);
    } else
        fit_text(lines[count - 1], TASK_LENGTH + 4, BODY, last, width, false);
    return count;
}

struct ink { uint32_t *pixels; unsigned stride; uint32_t color; };
static void put_ink(void *context, int x, int y, unsigned alpha)
{
    const struct ink *ink = context;
    plot(ink->pixels, ink->stride, x, y, ink->color, alpha);
}
static int q2l_cap(int size) { return size >= 28 ? 20 : size * 3 / 4; }

/* Text in a box, centred in its height and cut to its width. Return the spare width after fitting. */
static int label(uint32_t *pixels, unsigned stride, enum role role, enum align align,
                  int x, int y, int w, int h, const char *text, uint32_t color)
{
    if (y - 24 >= end_row || y + h + 24 <= first_row) return 0; /* a letter may be taller than its field */
    char phrase[PHRASE_SIZE], own[PHRASE_SIZE];
    if (verbatim) {
        readable(own, sizeof own, text);
        text = own;
    }
    if (role != DIGITS && translated(phrase, sizeof phrase, text)) {
        int size = phrase_fit(phrase, sizeof phrase, role, w), room = w - q2l_width(phrase, size);
        struct ink ink = {pixels, stride, color};
        /* its capitals on the rows of the face's own */
        q2l_draw(phrase, size, size, x + (align == LEFT ? 0 : align == CENTRE ? room / 2 : room),
                 y + (h - face(role)->height) / 2 + face(role)->height / 2 - q2l_cap(size) / 2, WIDTH, put_ink, &ink);
        return room;
    }
    char cut[176];
    fit_text(cut, sizeof cut, role, text, w, false);
    int room = w - text_width(role, cut);
    draw_text(pixels, stride, role, x + (align == LEFT ? 0 : align == CENTRE ? room / 2 : room),
              y + (h - face(role)->height) / 2, cut, color);
    return room;
}

/* One bit per pixel, high bit on the left. A tool keeps its sign on its other pages. */
static void heading(uint32_t *pixels, unsigned stride, enum screen screen, const char *title)
{
    static const uint16_t signs[sizeof titles / sizeof *titles][16] = {
        [STOPWATCH]   = {0x07e0,0x07e0,0x0186,0x0ffc,0x1c38,0x318c,0x6186,0x6186,0x6186,0x6006,0x6006,0x6006,0x300c,0x1c38,0x0ff0,0x03c0},
        [CALENDAR]    = {0x0c30,0x0c30,0x7ffe,0xffff,0xcc33,0xc003,0xffff,0xffff,0xc003,0xcc33,0xcc33,0xc003,0xcc33,0xcc33,0xffff,0x7ffe},
        [TODO]        = {0,0x0400,0x0c00,0x99ff,0xf1ff,0x6000,0,0x6000,0x61ff,0x01ff,0,0,0x6000,0x61ff,0x01ff,0},
        [CALCULATOR]  = {0x3ffc,0x7ffe,0x6006,0x6006,0x7ffe,0x7ffe,0x6006,0x6db6,0x6006,0x6db6,0x6006,0x6db6,0x6006,0x6db6,0x7ffe,0x3ffc},
        [WORLD_CLOCK] = {0x07e0,0x1ff8,0x399c,0x33cc,0x6246,0x6246,0xc423,0xffff,0xffff,0xc423,0x6246,0x6246,0x33cc,0x399c,0x1ff8,0x07e0},
        [POMODORO]    = {0x0180,0x19b0,0x0ff0,0x0180,0x3ffc,0x7ffe,0xe007,0xc603,0xcc03,0xc803,0xc003,0xc003,0x6006,0x700e,0x3ffc,0x0ff0},
        [METRONOME]   = {0x03c0,0x07e0,0x0660,0x0663,0x0c36,0x0c3c,0x0c38,0x1878,0x18d8,0x1998,0x318c,0x300c,0x3ffc,0x6006,0x7ffe,0x7ffe},
        [COUNTDOWN]   = {0x7ffe,0x7ffe,0x300c,0x300c,0x1ff8,0x0ff0,0x0660,0x03c0,0x03c0,0x0660,0x0c30,0x1998,0x33cc,0x37ec,0x7ffe,0x7ffe},
        [CONVERTER]   = {0,0x0018,0x000c,0x7ffe,0x7ffe,0x000c,0x0018,0,0,0x1800,0x3000,0x7ffe,0x7ffe,0x3000,0x1800,0},
        [RANDOMIZER]  = {0x3ffc,0x7ffe,0xe007,0xd803,0xd803,0xc003,0xc003,0xc183,0xc183,0xc003,0xc003,0xc01b,0xc01b,0xe007,0x7ffe,0x3ffc},
        [DATE_CALC]   = {0x0c30,0x0c30,0x7ffe,0xffff,0xcc33,0xc003,0xffff,0xffff,0xc003,0xc183,0xc183,0xc7e3,0xc183,0xc183,0xffff,0x7ffe},
        [ENGINEERING] = {0x0030,0x0070,0x00e0,0x01c0,0x0380,0x0700,0x0e00,0x1ff8,0x1ff8,0x0070,0x00e0,0x01c0,0x0380,0x0700,0x0e00,0x0c00},
        [EVENT_COUNTER] = {0,0,0x6666,0x6666,0x6666,0x6667,0x667f,0x67fe,0x7fe6,0xfe66,0xe666,0x6666,0x6666,0x6666,0,0},
        [BINARY]      = {0,0,0x3c18,0x7e38,0x6678,0x6618,0x6618,0x6618,0x6618,0x6618,0x6618,0x6618,0x7e7e,0x3c7e,0,0},
        [CURRENCY]    = {0,0,0x7ffe,0xffff,0xf00f,0xe3c7,0xc663,0xc423,0xc423,0xc663,0xe3c7,0xf00f,0xffff,0x7ffe,0,0},
        [RINGTONE]    = {0,0x0180,0x0180,0x0180,0x0198,0x1998,0x1998,0xdbdb,0xdbdb,0x1998,0x1998,0x0198,0x0180,0x0180,0x0180,0}
    };
    int room = label(pixels, stride, TITLE, CENTRE, 18, 0, WIDTH - 36, LOOK.bar_h, title, LOOK.ink);
    /* Leave the title where it is, even for a long translation or a save warning. */
    int top = (LOOK.bar_h - 16) / 2;
    if (first_row >= top + 16 || 18 + room / 2 < 14 + 16 + 8 || screen == HOME) return;
    if (screen == CAL_SETTINGS || screen == CAL_AGENDA) screen = CALENDAR;
    if (screen == WC_DETAIL || screen == WC_MAP) screen = WORLD_CLOCK;
    if (screen == EDIT_TASK || screen == TASK_ACTIONS) screen = TODO;
    uint32_t color = blend(LOOK.ink, LOOK.lit, 104);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
            if (signs[screen][y] & (0x8000u >> x))
                plot(pixels, stride, 14 + x, top + y, color, 255);
}

/* A line of text centred on the screen, y its middle. */
static void line(uint32_t *pixels, unsigned stride, enum role role, int y, const char *text, uint32_t color)
{
    label(pixels, stride, role, CENTRE, 18, y - 12, WIDTH - 36, 24, text, color);
}

/* A clock's digits, y their top: 64 px ones, or a result's if they are too many. */
static void big_digits(uint32_t *pixels, unsigned stride, int y, const char *text, uint32_t color)
{
    enum role role = text_width(DIGITS, text) <= WIDTH - 24 ? DIGITS : BIG;
    label(pixels, stride, role, CENTRE, 0, y, WIDTH, face(DIGITS)->height, text, color);
}

static void chevron(uint32_t *pixels, unsigned stride, int middle, uint32_t color)
{
    int x = LOOK.classic ? 319 : 323, w = LOOK.classic ? 6 : 8;
    float width = LOOK.classic ? 3.4f : 2.0f;
    stroke(pixels, stride, x, middle - w, x + w, middle, width, color);
    stroke(pixels, stride, x + w, middle, x, middle + w, width, color);
}

/* By code: the control that a finger is on, and the one that does the page's work. */
static int held, leading;
static const char *typed; /* on a page that is a keypad for numbers: what is typed with it */

static uint32_t tab_tone(void) { return blend(LOOK.rest, LOOK.ink, 60); }

/* A control's colour, or that under a finger: some way to its text's. */
static uint32_t tone(int code, uint32_t tile, uint32_t ink) { return code == held ? blend(tile, ink, 52) : tile; }

static int under_finger(const struct app *app, const struct layout *layout)
{
    int touched = app->touch_button;
    if (touched < 0 || app->confirm) return INT_MIN;
    if (app->screen == RINGTONE) return clip_button(app->finger_x, app->finger_y) == touched ? touched : INT_MIN;
    return !app->touch_turned && hit(layout, app->finger_x, app->finger_y) == touched ? layout->items[touched].code : INT_MIN;
}

/* On a keypad, what works on the number stands apart from what is typed into it. */
static bool key_works(const char *text)
{
    return !(strchr(typed, *text) && (!text[1] || *text == '0'));
}

static int main_button(const struct app *app)
{
    switch (app->screen) {
    case POMODORO: case METRONOME: case RANDOMIZER: case EVENT_COUNTER: return 0;
    case COUNTDOWN: case RINGTONE: return 4; /* Start; Save */
    case BINARY: return BIN_EQUALS;
    case CALCULATOR: return '=';
    case EDIT_TASK: return T9_DONE;
    default: return INT_MIN;
    }
}

/* What a row is, in the margin before its text. */
enum sign { NO_SIGN, OPEN_TASK, DONE_TASK, DAY, NIGHT, ADD };
enum { SUN_GOLD = 0xd9a821 };
static void row_sign(uint32_t *pixels, unsigned stride, enum sign sign, int y, bool selected, uint32_t back)
{
    static const signed char rays[8][2] = {{0, -4}, {3, -3}, {4, 0}, {3, 3}, {0, 4}, {-3, 3}, {-4, 0}, {-3, -3}};
    int x = LOOK.classic ? 10 : 23, r = LOOK.classic ? 6 : 8; /* Classic's margin is narrow */
    uint32_t ink = selected ? LOOK.row_ink : LOOK.ink, soft = selected ? LOOK.row_quiet : LOOK.second;
    uint32_t sun = selected ? ink : LOOK.light ? blend(SUN_GOLD, 0, 52) : SUN_GOLD;
    switch (sign) {
    case NO_SIGN: break;
    case OPEN_TASK:
        disc(pixels, stride, x, y, r, soft);
        disc(pixels, stride, x, y, r - 2, back);
        break;
    case DONE_TASK:
        disc(pixels, stride, x, y, r, selected ? ink : LOOK.lit);
        stroke(pixels, stride, x - r / 2, y, x - 1, y + r / 2 - 1, 2, selected ? back : LOOK.lit_ink);
        stroke(pixels, stride, x - 1, y + r / 2 - 1, x + r / 2, y - r / 2 + 1, 2, selected ? back : LOOK.lit_ink);
        break;
    case DAY:
        disc(pixels, stride, x, y, r / 2, sun);
        for (int i = 0; i < 8; ++i) disc(pixels, stride, x + rays[i][0] * r / 4, y + rays[i][1] * r / 4, 1, sun);
        break;
    case NIGHT:
        disc(pixels, stride, x, y, r - 1, soft);
        disc(pixels, stride, x + r / 2, y - r / 2 + 1, r - 2, back);
        break;
    case ADD:
        stroke(pixels, stride, x - r + 2, y, x + r - 2, y, 2, ink);
        stroke(pixels, stride, x, y - r + 2, x, y + r - 2, 2, ink);
        break;
    }
}

/* A list's row, as Q2 Pod's pages draw theirs: its text, a second line under it in a tall row, a
 * value at its end. */
static void draw_row(uint32_t *pixels, unsigned stride, const struct button *item, bool selected,
                     const char *detail, const char *value, bool opens, enum sign sign)
{
    int x = LOOK.text_x, end = LOOK.classic ? 353 : 336, y = item->y;
    uint32_t ink = selected ? LOOK.row_ink : LOOK.ink, back = tone(item->code, selected ? LOOK.row : LOOK.page, ink);
    if ((selected || item->code == held) && LOOK.pill)
        round_fill(pixels, stride, 6, y, WIDTH - 12, item->h, item->h / 2, back);
    else if (selected || item->code == held) {
        fill(pixels, stride, 0, y, WIDTH, item->h, back);
        if (selected) fill(pixels, stride, 0, y, WIDTH, 1, LOOK.row_line);
    } else if (LOOK.classic && item->h == LOOK.tall_h && y + item->h <= HEIGHT)
        fill(pixels, stride, 0, y + item->h - 1, WIDTH, 1, LOOK.rest);
    if (opens) {
        if (selected || !LOOK.classic)
            chevron(pixels, stride, y + item->h / 2, ink);
        end = LOOK.classic ? 306 : 312;
    }
    int first_y = detail ? y + (LOOK.classic ? -1 : 4) : y, first_h = detail ? LOOK.classic ? 28 : 32 : item->h;
    row_sign(pixels, stride, sign, first_y + first_h / 2, selected, back);
    if (value && *value) {
        label(pixels, stride, BODY, RIGHT, x, first_y, end - x, first_h, value, ink);
        end -= label_width(BODY, value, end - x) + 12;
    }
    if (sign == DONE_TASK) ink = selected ? LOOK.row_quiet : LOOK.second;
    label(pixels, stride, BODY, LEFT, x, first_y, end - x, first_h, item->label, ink);
    if (detail)
        label(pixels, stride, SMALL, LEFT, x, y + (LOOK.classic ? 28 : 36), (opens ? 306 : end) - x,
              LOOK.classic ? 18 : 24, detail, selected ? LOOK.row_quiet : LOOK.second);
}

/* A button or a key: lit under the wheel; the one that does the work has some of that colour always. */
static void control(uint32_t *pixels, unsigned stride, int x, int y, int w, int h, int radius, int code, bool lit, const char *text)
{
    /* The text on it stays easy to read: a card theme's page makes it lighter already. */
    uint32_t tile = lit ? LOOK.lit : code == leading ? blend(LOOK.rest, LOOK.lit, LOOK.light ? 85 : LOOK.page && LOOK.lit_ink != 0xffffff ? 40 : 110) :
                    typed && key_works(text) ? blend(LOOK.rest, LOOK.ink, 24) : LOOK.rest;
    round_fill(pixels, stride, x, y, w, h, radius, tone(code, tile, lit ? LOOK.lit_ink : LOOK.ink));
    int edge = q2l_on() && radius > 12 ? 8 : 3; /* a longer word keeps clear of the round ends */
    label(pixels, stride, BUTTON, CENTRE, x + edge, y, w - 2 * edge, h, text, lit ? LOOK.lit_ink : LOOK.ink);
}

static void pill(uint32_t *pixels, unsigned stride, const struct button *item, bool lit)
{
    control(pixels, stride, item->x, item->y + (item->h - 36) / 2, item->w, 36, 18, item->code, lit, item->label);
}

/* A pop-up's text: under Minimal capitals, 2 px apart. */
static void popup_text(uint32_t *pixels, unsigned stride, enum role role, int x, int y, int w, enum align align,
                       const char *text, uint32_t color)
{
    char phrase[PHRASE_SIZE];
    if (POPUP.style != POPUP_MINIMAL || translated(phrase, sizeof phrase, text)) {
        label(pixels, stride, role, align, x, y, w, POP_ROW, text, color);
        return;
    }
    int width = (int)strlen(text) * 2 - 2;
    char letter[2] = {0};
    for (int pass = 0; pass < 2; ++pass) {
        int at = x + (align == CENTRE ? (w - width) / 2 : 0);
        for (const char *c = text; *c; ++c) {
            letter[0] = *c >= 'a' && *c <= 'z' ? *c - ('a' - 'A') : *c;
            if (pass)
                draw_text(pixels, stride, role, at, y + (POP_ROW - face(role)->height) / 2, letter, color);
            else
                width += text_width(role, letter);
            at += text_width(role, letter) + 2;
        }
    }
}

static void draw_popup(const struct app *app, uint32_t *pixels, unsigned stride)
{
    static const char *const titled[] = {"", "Delete Task?", "Disconnect?", "Reset Counter?", "Remove Saved City?"};
    static const char *const acts[] = {"", "Delete", "Disconnect", "Reset", "Delete"};
    const char *title = titled[app->confirm];
    const char *rows[POP_ROWS] = {"Cancel", acts[app->confirm]};
    bool classic = POPUP.style == POPUP_CLASSIC, minimal = POPUP.style == POPUP_MINIMAL;
    int y = pop_y(), h = pop_h(), radius = minimal ? 6 : 12;
    for (int i = 0; i < WIDTH; ++i)
        for (int j = 0; j < HEIGHT; ++j)
            pixels[i * stride + j] = 0xff000000u | (pixels[i * stride + j] >> 1 & 0x7f7f7f);
    if (classic)
        round_fill(pixels, stride, POP_X - 1, y - 1, POP_W + 2, h + 2, radius + 1, POPUP.frame);
    else
        round_fill(pixels, stride, POP_X, y, POP_W, h, radius, POPUP.frame);
    if (classic) {
        round_fill(pixels, stride, POP_X, y, POP_W, h, radius, POPUP.box);
        round_fill(pixels, stride, POP_X, y, POP_W, 2 * radius, radius, LOOK.bar);
        fill(pixels, stride, POP_X, y + radius, POP_W, POP_ROW - radius, LOOK.bar);
        fill(pixels, stride, POP_X, y + POP_ROW, POP_W, 1, POPUP.frame);
    } else
        round_fill(pixels, stride, POP_X + 2, y + 2, POP_W - 4, h - 4, radius - 2, POPUP.box);
    popup_text(pixels, stride, POP_TITLE, POP_X + 12, y + (classic ? 0 : 4), POP_W - 24, CENTRE, title, POPUP.title);
    for (int i = 0; i < POP_ROWS; ++i) {
        int ry = y + pop_top() + i * POP_ROW, x = POP_X + (classic ? 16 : minimal ? 92 : 12);
        bool on = i == app->confirm_act;
        if (on && minimal)
            round_fill(pixels, stride, POP_X + 76, ry + (POP_ROW - 6) / 2, 6, 6, 3, POPUP.pick);
        else if (on && classic && i == POP_ROWS - 1) { /* the box's round corners */
            round_fill(pixels, stride, POP_X, ry, POP_W, POP_ROW, radius, POPUP.pick);
            fill(pixels, stride, POP_X, ry, POP_W, radius, POPUP.pick);
        } else if (on && classic)
            fill(pixels, stride, POP_X, ry, POP_W, POP_ROW, POPUP.pick);
        else if (on)
            round_fill(pixels, stride, POP_X + 10, ry + 1, POP_W - 20, POP_ROW - 2, 6, POPUP.pick);
        popup_text(pixels, stride, POP_TEXT, x, ry, POP_X + POP_W - 12 - x, classic || minimal ? LEFT : CENTRE, rows[i],
                   on ? POPUP.pick_text : POPUP.text);
    }
}

/* A date in the language's own order: "24 December 2026", without a year when it is 0. English is
 * always the first. short_name: "Dec". */
static void date_text(char *out, size_t size, int day, int month, int year, bool short_name)
{
    char name[4];
    snprintf(name, sizeof name, "%.3s", months[month]);
    const char *phrase = short_name ? named("mon", name) : named("month", months[month]);
    if (year)
        snprintf(out, size, F("%d %s %d"), day, phrase, year);
    else
        snprintf(out, size, F("%d %s"), day, phrase);
}

static void draw_calendar(const struct app *app, uint32_t *pixels, unsigned stride, const struct tm *today)
{
    static const char *const weekdays[] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
    char text[32];
    for (int i = 0; i < 7; ++i)
        label(pixels, stride, SMALL, CENTRE, 19 + i * 48, 42, 48, 24, named("col", weekdays[i]), LOOK.quiet);
    int first = first_weekday(app->year, app->month);
    int days = days_in_month(app->year, app->month);
    /* A Gregorian month occupies at most six rows. */
    bool current_month = app->year == today->tm_year + 1900 && app->month == today->tm_mon;
    for (int day = 1; day <= days; ++day) {
        int cell = first + day - 1;
        int x = 19 + cell % 7 * 48, y = 68 + cell / 7 * 24;
        bool current = current_month && day == today->tm_mday;
        bool selected=app->focus==day-1;
        uint32_t ink = selected ? LOOK.lit_ink : LOOK.ink;
        if (current || selected || held == 100 + day)
            round_fill(pixels, stride, x + 7, y, 34, 24, 12, tone(100 + day, selected ? LOOK.lit : current ? tab_tone() : LOOK.page, ink));
        snprintf(text, sizeof text, "%d", day);
        label(pixels, stride, BODY, CENTRE, x, y, 48, app->calendar_counts[day] ? 21 : 24, text, ink);
        if(app->calendar_counts[day]) round_fill(pixels,stride,x+22,y+19,4,4,2,selected||current?ink:LOOK.lit);
    }
}


/* --- World Clock drawing (GNOME Clocks two-line rows, Casio codes) --- */

static void format_offset(char *text, size_t size, int minutes)
{
    int sign = minutes < 0 ? '-' : '+';
    int abs_min = minutes < 0 ? -minutes : minutes;
    if (abs_min % 60)
        snprintf(text, size, "UTC%c%d:%02d", sign, abs_min / 60, abs_min % 60);
    else
        snprintf(text, size, "UTC%c%d", sign, abs_min / 60);
}

void app_time(char *text, size_t size, int hour, int min)
{
    if (LOOK.hours24)
        snprintf(text, size, "%02d:%02d", hour, min);
    else
        snprintf(text, size, "%d:%02d %s", (hour + 11) % 12 + 1, min, T(hour < 12 ? "AM" : "PM"));
}

static void draw_world_clock_row(struct app *app, uint32_t *pixels, unsigned stride,
                                 const struct button *item, int64_t utc,
                                 const struct tm *today)
{
    const struct wc_city *city = &WC_CITIES[app->wc_saved[item->code]];
    int year, month, mday, hour, min, sec, wday;
    wc_local_time(city, utc, &year, &month, &mday, &hour, &min, &sec, &wday);
    static const char *const wd[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    char time[24], sub[160], date[48], offset[16];
    app_time(time, sizeof time, hour, min);
    format_offset(offset, sizeof offset, wc_offset_minutes(city, utc));
    int64_t city_day = wc_days_from_civil(year, (unsigned)month, (unsigned)mday);
    int64_t home_day = wc_days_from_civil(today->tm_year + 1900, (unsigned)today->tm_mon + 1,
                                          (unsigned)today->tm_mday);
    const char *roll = city_day > home_day ? T("+1 Day") : city_day < home_day ? T("-1 Day") : "";
    date_text(date, sizeof date, mday, month - 1, 0, true);
    /* draw_row's room: without the weekday, the day mark is not cut */
    for (int whole = 1; whole >= 0; --whole) {
        snprintf(sub, sizeof sub, "%s%s%s" DOT "%s%s%s%s", whole ? named("wd", wd[wday]) : "", whole ? " " : "", date,
                 offset, wc_is_dst(city, utc) ? " DST" : "", *roll ? DOT : "", roll);
        char phrase[PHRASE_SIZE];
        if ((translated(phrase, sizeof phrase, sub) ? q2l_width(phrase, 12) : text_width(SMALL, sub)) <= 306 - LOOK.text_x)
            break;
    }
    draw_row(pixels, stride, item, item->code == app->focus, sub, time, true, hour >= 6 && hour < 18 ? DAY : NIGHT);
}

/* --- Tiny world map picker (WC_MAP) ---
 * The map is drawn from coarse lon/lat continent polygons, filled by a
 * scanline fill in the map's equirectangular projection (1 degree is
 * about 1 pixel). No image files are loaded: the Q2 ships no map art
 * and the card app has no assets. The Q2 is a colour screen, so each
 * landmass gets its own soft atlas colour — one fixed palette, picked
 * mid-tone so it reads on both the light and the dark paper — instead
 * of the theme's ink. Vertical lines mark the 24 one-hour GMT bands,
 * the pin city's band is tinted with the theme accent, and the info
 * panel below reads like Ubuntu's Date & Time tooltip: city and
 * country, abbreviation and UTC offset with the local time, then the
 * date and the difference from Los Angeles. */
static const short POLY_NORTH_AMERICA[][2] = {
    {-168, 66}, {-160, 58}, {-153, 58}, {-145, 60}, {-137, 58}, {-130, 54},
    {-125, 49}, {-124, 40}, {-121, 34}, {-117, 33}, {-114, 29}, {-110, 23},
    {-105, 20}, {-101, 18}, {-97, 16}, {-94, 16}, {-91, 14}, {-87, 13},
    {-83, 9}, {-77, 8}, {-80, 10}, {-83, 11}, {-86, 12}, {-88, 15},
    {-88, 17}, {-90, 21}, {-94, 18}, {-97, 19}, {-97, 22}, {-97, 26},
    {-93, 30}, {-89, 30}, {-84, 30}, {-81, 26}, {-80, 32}, {-76, 35},
    {-74, 40}, {-70, 42}, {-66, 45}, {-60, 47}, {-55, 52}, {-59, 55},
    {-64, 58}, {-68, 58}, {-73, 62}, {-78, 62}, {-85, 66}, {-92, 66},
    {-95, 69}, {-105, 68}, {-115, 69}, {-125, 70}, {-137, 70}, {-150, 71},
    {-162, 71},
};
static const short POLY_HAWAII[][2] = {
    {-155, 19}, {-156, 20}, {-159, 21}, {-160, 22}, {-156, 19},
};
static const short POLY_GREENLAND[][2] = {
    {-58, 64}, {-52, 60}, {-44, 60}, {-40, 64}, {-32, 68}, {-25, 70},
    {-20, 73}, {-22, 76}, {-30, 78}, {-45, 80}, {-58, 78}, {-62, 74},
    {-60, 70},
};
static const short POLY_SOUTH_AMERICA[][2] = {
    {-79, 9}, {-75, 11}, {-71, 12}, {-64, 10}, {-60, 8}, {-53, 5},
    {-50, 0}, {-44, -3}, {-37, -6}, {-35, -9}, {-39, -13}, {-40, -20},
    {-41, -23}, {-48, -27}, {-52, -32}, {-57, -38}, {-62, -41}, {-65, -45},
    {-68, -50}, {-70, -54}, {-73, -50}, {-73, -44}, {-73, -37}, {-72, -30},
    {-71, -22}, {-70, -18}, {-75, -15}, {-79, -8}, {-81, -4}, {-80, 0},
    {-80, 4},
};
static const short POLY_EUROPE[][2] = {
    {-10, 36}, {-9, 43}, {-2, 48}, {0, 50}, {3, 53}, {8, 57}, {10, 59},
    {18, 56}, {21, 55}, {24, 59}, {28, 60}, {30, 62}, {30, 66}, {27, 70},
    {22, 70}, {18, 69}, {13, 66}, {11, 62}, {6, 58}, {5, 55}, {8, 54},
    {10, 54}, {12, 51}, {10, 48}, {8, 45}, {7, 44}, {3, 42}, {0, 40},
    {-2, 37}, {-6, 36},
};
static const short POLY_BRITAIN[][2] = {
    {-5, 50}, {-3, 53}, {-5, 56}, {-3, 58}, {-1, 57}, {0, 53}, {1, 51},
    {-3, 50},
};
static const short POLY_AFRICA[][2] = {
    {-6, 35}, {-10, 31}, {-15, 27}, {-17, 21}, {-17, 15}, {-15, 11},
    {-12, 8}, {-8, 5}, {-4, 5}, {0, 6}, {6, 4}, {9, 4}, {9, -1},
    {12, -5}, {13, -10}, {12, -17}, {14, -22}, {16, -28}, {18, -34},
    {20, -35}, {25, -34}, {28, -33}, {32, -29}, {35, -24}, {36, -18},
    {40, -15}, {40, -10}, {41, -4}, {42, 0}, {46, 2}, {51, 11}, {48, 11},
    {44, 13}, {41, 16}, {39, 21}, {37, 25}, {35, 28}, {33, 31}, {30, 31},
    {25, 32}, {20, 32}, {15, 33}, {11, 34}, {10, 37}, {5, 37}, {0, 36},
};
static const short POLY_ASIA[][2] = {
    {28, 36}, {30, 36}, {33, 36}, {36, 36}, {39, 38}, {42, 40}, {44, 41},
    {48, 42}, {50, 44}, {52, 46}, {55, 47}, {58, 49}, {60, 51}, {63, 53},
    {66, 55}, {68, 58}, {70, 60}, {72, 63}, {74, 66}, {76, 69}, {78, 71},
    {82, 73}, {86, 74}, {90, 75}, {95, 76}, {100, 77}, {105, 77},
    {110, 76}, {115, 74}, {120, 73}, {126, 72}, {132, 72}, {138, 72},
    {144, 71}, {150, 70}, {156, 69}, {162, 68}, {168, 67}, {174, 66},
    {178, 65}, {178, 64}, {170, 60}, {164, 60}, {160, 58}, {158, 53},
    {156, 51}, {150, 59}, {146, 59}, {142, 55}, {141, 50}, {140, 45},
    {138, 42}, {135, 40}, {132, 38}, {129, 35}, {127, 34}, {124, 32},
    {122, 30}, {120, 27}, {117, 23}, {113, 22}, {110, 20}, {108, 18},
    {106, 10}, {104, 8}, {101, 7}, {99, 10}, {98, 14}, {96, 16}, {94, 18},
    {92, 21}, {90, 22}, {88, 22}, {86, 20}, {84, 19}, {82, 16}, {80, 13},
    {78, 8}, {76, 9}, {74, 14}, {72, 20}, {70, 23}, {67, 25}, {64, 25},
    {61, 25}, {58, 26}, {59, 23}, {57, 19}, {53, 16}, {48, 14}, {44, 13},
    {43, 16}, {41, 20}, {39, 24}, {38, 28}, {39, 31}, {36, 36}, {33, 36},
    {30, 36},
};
static const short POLY_JAPAN[][2] = {
    {130, 31}, {131, 33}, {133, 34}, {136, 35}, {138, 35}, {140, 36},
    {141, 38}, {141, 41}, {142, 44}, {144, 44}, {143, 42}, {141, 39},
    {139, 37}, {137, 35}, {134, 34}, {131, 32},
};
static const short POLY_SUMATRA[][2] = {
    {95, 5}, {100, 0}, {104, -3}, {106, -6}, {103, -5}, {99, 0},
};
static const short POLY_BORNEO[][2] = {
    {109, 1}, {113, 4}, {117, 6}, {119, 1}, {117, -3}, {113, -4}, {110, -2},
};
static const short POLY_NEW_GUINEA[][2] = {
    {131, -1}, {136, -2}, {141, -3}, {146, -6}, {150, -8}, {147, -9},
    {143, -8}, {138, -7}, {134, -4},
};
static const short POLY_AUSTRALIA[][2] = {
    {114, -22}, {114, -30}, {115, -34}, {118, -35}, {122, -34}, {126, -32},
    {129, -32}, {132, -32}, {135, -35}, {138, -35}, {140, -38}, {144, -38},
    {147, -39}, {150, -37}, {153, -32}, {153, -27}, {151, -24}, {149, -20},
    {146, -19}, {143, -15}, {142, -11}, {140, -12}, {137, -12}, {135, -15},
    {132, -12}, {130, -13}, {127, -14}, {124, -16}, {121, -18}, {118, -20},
    {115, -21},
};
static const short POLY_NEW_ZEALAND[][2] = {
    {167, -45}, {169, -43}, {171, -42}, {173, -41}, {175, -38}, {177, -38},
    {178, -37}, {176, -39}, {174, -41}, {172, -43}, {169, -46},
};

static int map_px(double lon)
{
    return WC_MAP_X + (int)((lon + 180.0) * WC_MAP_W / 360.0);
}

static int map_py(double lat)
{
    return WC_MAP_Y + (int)((WC_MAP_LAT_TOP - lat) * WC_MAP_H / WC_MAP_LAT_SPAN);
}

static void fill_poly(uint32_t *pixels, unsigned stride, const short (*pts)[2], int n, uint32_t color)
{
    for (int py = 0; py < WC_MAP_H; ++py) {
        double lat = WC_MAP_LAT_TOP - (py + 0.5) * WC_MAP_LAT_SPAN / WC_MAP_H;
        double xs[32];
        int m = 0;
        for (int i = 0; i < n; ++i) {
            int j = (i + 1) % n;
            double lat1 = pts[i][1], lat2 = pts[j][1];
            if ((lat1 <= lat && lat < lat2) || (lat2 <= lat && lat < lat1)) {
                double lon = pts[i][0] + (lat - lat1) * (pts[j][0] - pts[i][0]) / (lat2 - lat1);
                if (m < 32)
                    xs[m++] = lon;
            }
        }
        for (int i = 1; i < m; ++i) {
            double v = xs[i];
            int k = i - 1;
            while (k >= 0 && xs[k] > v) {
                xs[k + 1] = xs[k];
                --k;
            }
            xs[k + 1] = v;
        }
        for (int k = 0; k + 1 < m; k += 2) {
            int xa = map_px(xs[k]), xb = map_px(xs[k + 1]);
            if (xa < WC_MAP_X)
                xa = WC_MAP_X;
            if (xb > WC_MAP_X + WC_MAP_W)
                xb = WC_MAP_X + WC_MAP_W;
            if (xb > xa)
                fill(pixels, stride, xa, WC_MAP_Y + py, xb - xa, 1, color);
        }
    }
}

/* Convex-quad fill (scanline): the pyramid body, face, base and the
 * pendulum's sliding weight are all quads, drawn with the firmware's
 * own fill primitive — no image files, like the World Clock map.
 * A pixel that a slanted side crosses gets the part inside it. */
static void fill_quad(uint32_t *pixels, unsigned stride,
                      int x0, int y0, int x1, int y1,
                      int x2, int y2, int x3, int y3, uint32_t color)
{
    const int xs[4] = {x0, x1, x2, x3}, ys[4] = {y0, y1, y2, y3};
    int ymin = ys[0], ymax = ys[0];
    for (int i = 1; i < 4; ++i) {
        if (ys[i] < ymin) ymin = ys[i];
        if (ys[i] > ymax) ymax = ys[i];
    }
    for (int y = ymin; y <= ymax; ++y) {
        int xmin = 1 << 30, xmax = -(1 << 30); /* in 1/256 px, from the first pixel's left side */
        for (int i = 0; i < 4; ++i) {
            int j = (i + 1) % 4;
            int ya = ys[i], yb = ys[j];
            if ((ya <= y && y < yb) || (yb <= y && y < ya)) {
                int x = xs[i] * 256 + 128 + (xs[j] - xs[i]) * 256 * (y - ya) / (yb - ya);
                if (x < xmin) xmin = x;
                if (x > xmax) xmax = x;
            }
        }
        int first = xmin >> 8, last = xmax >> 8;
        if (last > first) {
            plot(pixels, stride, first, y, color, 255 - (unsigned)(xmin & 255));
            fill(pixels, stride, first + 1, y, last - first - 1, 1, color);
            plot(pixels, stride, last, y, color, (unsigned)(xmax & 255));
        }
    }
}

/* --- Classic metronome (Wittner pyramid) ---
 * Trapezoid body with a blue-tinted face, a dark slotted base, tempo
 * ticks down the face (40-208 BPM, log scale), and a gold pendulum
 * pivoted at the base that swings at the beat: its angle comes from
 * metro_pendulum_angle_deg, so the beat ticks as it crosses centre,
 * and the sliding weight sits on the current BPM's scale mark. The
 * palette is fixed mid-tone like the World Clock map's atlas colours
 * (blue face, gold rod) so it reads on the light and dark paper;
 * only the body and base follow the theme. No image files. */
enum {
    METRO_CX = 187, METRO_TOP_Y = 54, METRO_TOP_HALF = 31,
    METRO_BOT_Y = 180, METRO_BOT_HALF = 56,
    METRO_BASE_TOP_Y = 178, METRO_BASE_BOT_Y = 198, METRO_BASE_BOT_HALF = 62,
    METRO_PIVOT_Y = 192, METRO_ROD_LEN = 122,
    METRO_FACE_TOP_Y = 60, METRO_FACE_TOP_HALF = 26,
    METRO_FACE_BOT_Y = 174, METRO_FACE_BOT_HALF = 50,
    METRO_GOLD = SUN_GOLD, METRO_GOLD_BRIGHT = 0xe8b93a, METRO_FACE_IVORY = 0xf4e5c5,
};

static void draw_metronome(const struct app *app, uint32_t *pixels, unsigned stride, int64_t now)
{
    char beat[300];
    int n = snprintf(beat, sizeof beat, F("Beat %d of %d"), metro_beat(&app->extra.metro, now), app->extra.metro.beats_per_bar);
    if (app->extra.metro.muted)
        snprintf(beat + n, sizeof beat - (size_t)n, "   %s", T("Muted"));
    line(pixels, stride, BODY, 41, beat, LOOK.ink); /* a g or a p ends above the body */
    /* Body, then the inset face. */
    fill_quad(pixels, stride,
              METRO_CX - METRO_TOP_HALF, METRO_TOP_Y,
              METRO_CX + METRO_TOP_HALF, METRO_TOP_Y,
              METRO_CX + METRO_BOT_HALF, METRO_BOT_Y,
              METRO_CX - METRO_BOT_HALF, METRO_BOT_Y,
              0x87452d);
    fill_quad(pixels, stride,
              METRO_CX - METRO_FACE_TOP_HALF, METRO_FACE_TOP_Y,
              METRO_CX + METRO_FACE_TOP_HALF, METRO_FACE_TOP_Y,
              METRO_CX + METRO_FACE_BOT_HALF, METRO_FACE_BOT_Y,
              METRO_CX - METRO_FACE_BOT_HALF, METRO_FACE_BOT_Y,
              METRO_FACE_IVORY);
    /* Tempo scale: ticks at the face edges for 40..208 BPM. */
    static const int marks[] = {40, 60, 80, 100, 120, 140, 160, 180, 208};
    for (unsigned i = 0; i < sizeof marks / sizeof marks[0]; ++i) {
        int y = metro_scale_y(marks[i], METRO_PIVOT_Y);
        int half = METRO_FACE_TOP_HALF +
                   (METRO_FACE_BOT_HALF - METRO_FACE_TOP_HALF) *
                   (y - METRO_FACE_TOP_Y) / (METRO_FACE_BOT_Y - METRO_FACE_TOP_Y);
        fill(pixels, stride, METRO_CX - half - 6, y, 9, 2, LOOK.ink);
        fill(pixels, stride, METRO_CX + half - 3, y, 9, 2, LOOK.ink);
    }
    /* Dark base with three vent slots, wider towards the bottom. */
    uint32_t base = LOOK.light ? 0x1c1c1c : 0x3a3a3a;
    fill_quad(pixels, stride,
              METRO_CX - METRO_BOT_HALF, METRO_BASE_TOP_Y,
              METRO_CX + METRO_BOT_HALF, METRO_BASE_TOP_Y,
              METRO_CX + METRO_BASE_BOT_HALF, METRO_BASE_BOT_Y,
              METRO_CX - METRO_BASE_BOT_HALF, METRO_BASE_BOT_Y,
              base);
    static const int vents[][2] = {{183, 56}, {188, 68}, {193, 80}};
    for (unsigned i = 0; i < sizeof vents / sizeof vents[0]; ++i)
        fill(pixels, stride, METRO_CX - vents[i][1] / 2, vents[i][0],
             vents[i][1], 3, LOOK.page);
    /* Outlines: body, then base. */
    stroke(pixels, stride, METRO_CX - METRO_TOP_HALF, METRO_TOP_Y,
           METRO_CX + METRO_TOP_HALF, METRO_TOP_Y, 1, LOOK.ink);
    stroke(pixels, stride, METRO_CX + METRO_TOP_HALF, METRO_TOP_Y,
           METRO_CX + METRO_BOT_HALF, METRO_BOT_Y, 1, LOOK.ink);
    stroke(pixels, stride, METRO_CX - METRO_TOP_HALF, METRO_TOP_Y,
           METRO_CX - METRO_BOT_HALF, METRO_BOT_Y, 1, LOOK.ink);
    stroke(pixels, stride, METRO_CX - METRO_BOT_HALF, METRO_BASE_TOP_Y,
           METRO_CX - METRO_BASE_BOT_HALF, METRO_BASE_BOT_Y, 1, LOOK.ink);
    stroke(pixels, stride, METRO_CX + METRO_BOT_HALF, METRO_BASE_TOP_Y,
           METRO_CX + METRO_BASE_BOT_HALF, METRO_BASE_BOT_Y, 1, LOOK.ink);
    stroke(pixels, stride, METRO_CX - METRO_BASE_BOT_HALF, METRO_BASE_BOT_Y,
           METRO_CX + METRO_BASE_BOT_HALF, METRO_BASE_BOT_Y, 1, LOOK.ink);
    /* Pendulum: at rest it hangs vertical; running, it swings at the
     * beat. The weight rides on the current BPM's scale mark. */
    const MetronomeState *m = &app->extra.metro;
    double angle = m->running
                       ? metro_pendulum_angle_deg(m->bpm, now - m->start_ms) : 0.0;
    double sx, cy;
    metro_rod_dir(angle, &sx, &cy);
    int tip_x = METRO_CX + (int)(METRO_ROD_LEN * sx);
    int tip_y = METRO_PIVOT_Y - (int)(METRO_ROD_LEN * cy);
    stroke(pixels, stride, METRO_CX, METRO_PIVOT_Y, tip_x, tip_y, 4.9f, 0xb9bec4);
    disc(pixels, stride, tip_x, tip_y, 3, METRO_GOLD);
    double dist = metro_weight_dist(m->bpm);
    double wx = METRO_CX + dist * sx, wy = METRO_PIVOT_Y - dist * cy;
    /* Weight block: 18 px along the rod, 16 across it. */
    int wcx[4], wcy[4];
    const double along[4] = {-9, 9, 9, -9}, across[4] = {-8, -8, 8, 8};
    for (int i = 0; i < 4; ++i) {
        wcx[i] = (int)(wx + along[i] * sx + across[i] * cy + 0.5);
        wcy[i] = (int)(wy - along[i] * cy + across[i] * sx + 0.5);
    }
    fill_quad(pixels, stride, wcx[0], wcy[0], wcx[1], wcy[1],
              wcx[2], wcy[2], wcx[3], wcy[3], METRO_GOLD_BRIGHT);
    for (int i = 0; i < 4; ++i)
        stroke(pixels, stride, wcx[i], wcy[i], wcx[(i + 1) % 4], wcy[(i + 1) % 4], 1, LOOK.ink);
    disc(pixels, stride, METRO_CX, METRO_PIVOT_Y, 4, LOOK.ink);
    disc(pixels, stride, METRO_CX, METRO_PIVOT_Y, 2, METRO_GOLD);
}

/* How far a city is from the first, minutes ahead of it. */
static void from_home(char *out, size_t size, int minutes)
{
    int away = minutes < 0 ? -minutes : minutes;
    const char *home = T(WC_CITIES[0].name);
    char span[48];
    if (!away) {
        snprintf(out, size, F("Same time as %s"), home);
        return;
    }
    if (away % 60)
        snprintf(span, sizeof span, F("%dh %02dm"), away / 60, away % 60);
    else
        snprintf(span, sizeof span, F("%dh"), away / 60);
    if (minutes > 0)
        snprintf(out, size, F("%s ahead of %s"), span, home);
    else
        snprintf(out, size, F("%s behind %s"), span, home);
}

static void draw_world_clock_map(struct app *app, uint32_t *pixels, unsigned stride,
                                 int64_t utc)
{
    const struct wc_city *city = &WC_CITIES[WC_MAP_ORDER[app->wc_map]];
    uint32_t grid = blend(LOOK.page, LOOK.quiet, 64);
    /* The pin city's GMT band: one hour is 15 degrees of longitude,
     * tinted with the theme accent so it follows the accent colour. */
    int band = (int)((city->lon + 180.0) / 15.0);
    if (band < 0)
        band = 0;
    if (band > 23)
        band = 23;
    fill(pixels, stride, WC_MAP_X + band * WC_MAP_W / 24, WC_MAP_Y,
         WC_MAP_W / 24 + 1, WC_MAP_INFO_Y - WC_MAP_Y, blend(LOOK.page, LOOK.lit, 48));
    /* GMT grid: a line every hour of longitude, one every 30 degrees
     * of latitude. */
    for (int k = 0; k <= 24; ++k)
        fill(pixels, stride, WC_MAP_X + k * WC_MAP_W / 24, WC_MAP_Y, 1, WC_MAP_H, grid);
    static const int lats[] = {60, 30, 0, -30};
    for (unsigned i = 0; i < sizeof lats / sizeof lats[0]; ++i)
        fill(pixels, stride, WC_MAP_X, map_py(lats[i]), WC_MAP_W, 1, grid);
    /* Land in soft atlas colours, one per landmass: teal North America,
     * ice-blue Greenland, leaf-green South America, lavender Europe,
     * sandy Africa, rose Asia, tropical green Indonesia / New Guinea,
     * and ochre Australia / New Zealand. Mid-tone, so the same palette
     * reads on the light paper and the dark paper. */
    enum {
        MAP_NORTH_AMERICA = 0x63b3a5, MAP_GREENLAND = 0x93c4de,
        MAP_SOUTH_AMERICA = 0x8fc06a, MAP_EUROPE = 0xa58bd0,
        MAP_AFRICA = 0xd89a4e, MAP_ASIA = 0xd97f7f, MAP_TROPICAL = 0x66bb8a,
        MAP_OCEANIA = 0xcfa53b
    };
    static const struct { const short (*pts)[2]; int n; uint32_t color; } polys[] = {
        {POLY_NORTH_AMERICA, (int)(sizeof POLY_NORTH_AMERICA / sizeof POLY_NORTH_AMERICA[0]), MAP_NORTH_AMERICA},
        {POLY_HAWAII, (int)(sizeof POLY_HAWAII / sizeof POLY_HAWAII[0]), MAP_NORTH_AMERICA},
        {POLY_GREENLAND, (int)(sizeof POLY_GREENLAND / sizeof POLY_GREENLAND[0]), MAP_GREENLAND},
        {POLY_SOUTH_AMERICA, (int)(sizeof POLY_SOUTH_AMERICA / sizeof POLY_SOUTH_AMERICA[0]), MAP_SOUTH_AMERICA},
        {POLY_EUROPE, (int)(sizeof POLY_EUROPE / sizeof POLY_EUROPE[0]), MAP_EUROPE},
        {POLY_BRITAIN, (int)(sizeof POLY_BRITAIN / sizeof POLY_BRITAIN[0]), MAP_EUROPE},
        {POLY_AFRICA, (int)(sizeof POLY_AFRICA / sizeof POLY_AFRICA[0]), MAP_AFRICA},
        {POLY_ASIA, (int)(sizeof POLY_ASIA / sizeof POLY_ASIA[0]), MAP_ASIA},
        {POLY_JAPAN, (int)(sizeof POLY_JAPAN / sizeof POLY_JAPAN[0]), MAP_ASIA},
        {POLY_SUMATRA, (int)(sizeof POLY_SUMATRA / sizeof POLY_SUMATRA[0]), MAP_TROPICAL},
        {POLY_BORNEO, (int)(sizeof POLY_BORNEO / sizeof POLY_BORNEO[0]), MAP_TROPICAL},
        {POLY_NEW_GUINEA, (int)(sizeof POLY_NEW_GUINEA / sizeof POLY_NEW_GUINEA[0]), MAP_TROPICAL},
        {POLY_AUSTRALIA, (int)(sizeof POLY_AUSTRALIA / sizeof POLY_AUSTRALIA[0]), MAP_OCEANIA},
        {POLY_NEW_ZEALAND, (int)(sizeof POLY_NEW_ZEALAND / sizeof POLY_NEW_ZEALAND[0]), MAP_OCEANIA},
    };
    for (unsigned i = 0; i < sizeof polys / sizeof polys[0]; ++i)
        fill_poly(pixels, stride, polys[i].pts, polys[i].n, polys[i].color);
    /* Antarctica is south of the map: no dots there, and its pin stands on the map's edge, not on the scale below. */
    for (int i = 0; i < WC_CITY_COUNT; ++i)
        if (map_py(WC_CITIES[i].lat) < WC_MAP_Y + WC_MAP_H)
            fill(pixels, stride, map_px(WC_CITIES[i].lon) - 1, map_py(WC_CITIES[i].lat) - 1,
                 3, 3, LOOK.ink);
    int py = map_py(city->lat);
    if (py >= WC_MAP_Y + WC_MAP_H)
        py = WC_MAP_Y + WC_MAP_H - 1;
    disc(pixels, stride, map_px(city->lon), py, 6, LOOK.page);
    disc(pixels, stride, map_px(city->lon), py, 5, LOOK.lit);
    disc(pixels, stride, map_px(city->lon), py, 2, LOOK.page);
    /* GMT strip: a tick every hour, labelled every four hours. */
    for (int k = 0; k <= 24; ++k)
        fill(pixels, stride, WC_MAP_X + k * WC_MAP_W / 24, WC_MAP_STRIP_Y, 1, 6, LOOK.quiet);
    static const int strip_lon[] = {-180, -120, -60, 0, 60, 120, 180};
    static const char *const strip_label[] = {"-12", "-8", "-4", "0", "+4", "+8", "+12"};
    for (unsigned i = 0; i < sizeof strip_lon / sizeof strip_lon[0]; ++i) {
        int cx = map_px(strip_lon[i]);
        int w = text_width(SMALL, strip_label[i]);
        int x = i == 0 ? WC_MAP_X : i + 1 == sizeof strip_lon / sizeof strip_lon[0]
                             ? WC_MAP_X + WC_MAP_W - w
                             : cx - w / 2;
        draw_text(pixels, stride, SMALL, x, WC_MAP_STRIP_Y + 7, strip_label[i], LOOK.quiet);
    }
    /* Info panel, Ubuntu tooltip style: city and country, abbreviation
     * and offset with the local time, date and difference from home. */
    int year, month, mday, hour, min, sec, wday;
    wc_local_time(city, utc, &year, &month, &mday, &hour, &min, &sec, &wday);
    static const char *const wd[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    char offset[16], time[24], text[200], date[48];
    format_offset(offset, sizeof offset, wc_offset_minutes(city, utc));
    snprintf(text, sizeof text, "%s, %s", T(city->name), T(city->country));
    line(pixels, stride, BODY, WC_MAP_INFO_Y + 12, text, LOOK.ink);
    app_time(time, sizeof time, hour, min);
    snprintf(text, sizeof text, "%s (%s)" DOT "%s", wc_abbreviation(city, utc), offset, time);
    line(pixels, stride, BODY, WC_MAP_INFO_Y + 35, text, LOOK.ink);
    int diff = wc_offset_minutes(city, utc) - wc_offset_minutes(&WC_CITIES[0], utc);
    char difftext[120];
    from_home(difftext, sizeof difftext, diff);
    date_text(date, sizeof date, mday, month - 1, 0, true);
    snprintf(text, sizeof text, "%s %s" DOT "%s", named("wd", wd[wday]), date, difftext);
    line(pixels, stride, SMALL, WC_MAP_INFO_Y + 57, text, LOOK.quiet);
}

static void draw_world_clock_detail(struct app *app, uint32_t *pixels, unsigned stride,
                                    int64_t utc)
{
    const struct wc_city *city = &WC_CITIES[app->wc_selected];
    int year, month, mday, hour, min, sec, wday;
    wc_local_time(city, utc, &year, &month, &mday, &hour, &min, &sec, &wday);
    static const char *const wd[] = {"Sunday", "Monday", "Tuesday", "Wednesday",
                                     "Thursday", "Friday", "Saturday"};
    char value[200], date[64], offset[16];
    if (LOOK.hours24)
        snprintf(value, sizeof value, "%02d:%02d:%02d", hour, min, sec);
    else
        snprintf(value, sizeof value, "%d:%02d:%02d", (hour + 11) % 12 + 1, min, sec);
    big_digits(pixels, stride, 84, value, LOOK.ink);
    if (!LOOK.hours24)
        line(pixels, stride, BODY, 148, hour < 12 ? "AM" : "PM", LOOK.ink);
    date_text(date, sizeof date, mday, month - 1, year, false);
    snprintf(value, sizeof value, "%s, %s", named("day", wd[wday]), date);
    line(pixels, stride, BODY, 178, value, LOOK.ink);
    format_offset(offset, sizeof offset, wc_offset_minutes(city, utc));
    snprintf(value, sizeof value, "%s" DOT "%s" DOT "%s", offset,
             T(wc_is_dst(city, utc) ? "Daylight Saving" : "Standard Time"),
             T(hour >= 6 && hour < 18 ? "Day" : "Night"));
    line(pixels, stride, SMALL, 206, value, LOOK.quiet);
    from_home(value, sizeof value, wc_offset_minutes(city, utc) - wc_offset_minutes(&WC_CITIES[0], utc));
    line(pixels, stride, SMALL, 228, value, LOOK.quiet);
}

static int64_t tool_remaining(int64_t due,int64_t cached,int64_t now,bool running)
{
    if(!running)return cached;
    return due>now?due-now:0;
}

/* A ring's first part, clockwise from its top, lit. */
static void ring(uint32_t *pixels,unsigned stride,int cx,int cy,int r,float thick,double part)
{
    double sine,cosine;
    metro_rod_dir(part*360,&sine,&cosine);
    for(int x=-r-1;x<=r+1;x++)
        for(int y=-r-1;y<=r+1;y++) {
            int away=x*x+y*y;
            if(away>(r+2)*(r+2) || away<(r-10)*(r-10)) continue;
            float fx=(float)x, fy=(float)y, off=sqrtf(fx*fx+fy*fy)-((float)r-thick/2), cover=thick/2+.5f-(off<0?-off:off);
            if(cover<=0) continue;
            /* up is -y: past the first half only when the lit part is, else on the lit side of its end */
            bool second=x<0, lit=part>=1 || (part>0 && (second!=(part>.5)?!second:sine*-y-cosine*x>=0));
            plot(pixels,stride,cx+x,cy+y,lit?LOOK.lit:LOOK.rest,cover>=1?255:(unsigned)(cover*255));
        }
}

/* What is left of a time: the ring runs down around it. With hours, the seconds go under the rest. */
static void draw_left(uint32_t *pixels,unsigned stride,int64_t left,int64_t whole,bool hours,const char *name)
{
    int seconds=(int)((left+999)/1000);
    char text[24];
    ring(pixels,stride,187,134,100,7,left>=whole?1:(double)left/(double)whole);
    label(pixels,stride,BODY,CENTRE,120,72,134,24,name,LOOK.quiet);
    hours=hours && seconds>=3600;
    if(hours) snprintf(text,sizeof text,"%d:%02d",seconds/3600,seconds/60%60);
    else snprintf(text,sizeof text,"%02d:%02d",seconds/60,seconds%60);
    label(pixels,stride,DIGITS,CENTRE,100,108,174,face(DIGITS)->height,text,LOOK.ink);
    if(!hours) return;
    snprintf(text,sizeof text,"%02d",seconds%60);
    label(pixels,stride,BIG,CENTRE,120,166,134,32,text,LOOK.quiet);
}

static void draw_pomodoro(const PomodoroState *p,uint32_t *pixels,unsigned stride,int64_t now)
{
    int64_t whole=(int64_t)(p->phase?p->break_minutes:p->work_minutes)*60000,left=tool_remaining(p->due_ms,p->remaining_ms,now,p->running);
    int done=p->phase && p->sessions?(p->sessions-1)%4+1:p->sessions%4;
    draw_left(pixels,stride,left,whole,false,!p->running && left<whole?"Paused":p->phase?"Break":"Focus");
    for(int i=0;i<4;i++) {
        disc(pixels,stride,157+i*20,178,4,i<done?LOOK.lit:tab_tone());
        if(i>=done) disc(pixels,stride,157+i*20,178,2,LOOK.page);
    }
}

static void die(uint32_t *pixels,unsigned stride,int x,int face)
{
    /* The places of its spots, in rows of three. */
    static const unsigned short spots[]={0020,0104,0124,0505,0525,0555};
    round_fill(pixels,stride,x,88,100,100,18,LOOK.ink);
    for(int i=0;i<9;i++)
        if(spots[face-1]>>i&1) disc(pixels,stride,x+24+i%3*26,112+i/3*26,8,LOOK.page);
}
/* What a roll shows on its way: with the same number twice, nothing would seem to have happened. */
static RandomState on_its_way(RandomState r,int steps)
{
    RandomState other=r;
    other.seed=~r.seed; /* not what the next press will bring */
    for(int i=0;i<steps;i++) random_action(&other,0);
    r.result=other.result;
    memcpy(r.face,other.face,sizeof r.face);
    *(r.heads?&r.heads_count:&r.tails_count)-=1; /* it is not down yet */
    r.heads=r.heads==(steps%2==0);
    return r;
}

static void draw_random(const RandomState *r,uint32_t *pixels,unsigned stride)
{
    char text[160];
    if(r->kind==RANDOM_NUMBER) {
        snprintf(text,sizeof text,"%d",r->result);
        label(pixels,stride,DIGITS,CENTRE,84,116,207,face(DIGITS)->height,text,LOOK.ink);
        if(!r->before_count) return;
        int n=snprintf(text,sizeof text,"%s ",T("Before:"));
        for(int i=0;i<r->before_count;i++) n+=snprintf(text+n,sizeof text-(size_t)n,"%s%d",i?", ":"",r->before[i]);
        line(pixels,stride,SMALL,212,text,LOOK.quiet);
    } else if(r->kind==RANDOM_DICE) {
        if(r->dice==1) { die(pixels,stride,137,r->face[0]); return; }
        die(pixels,stride,78,r->face[0]);
        die(pixels,stride,197,r->face[1]);
        snprintf(text,sizeof text,F("Total %d"),r->face[0]+r->face[1]);
        line(pixels,stride,SMALL,212,text,LOOK.quiet);
    } else {
        uint32_t edge=blend(LOOK.ink,LOOK.page,40);
        disc(pixels,stride,187,138,58,edge);
        disc(pixels,stride,187,138,53,LOOK.ink);
        disc(pixels,stride,187,138,47,edge);
        disc(pixels,stride,187,138,46,LOOK.ink);
        label(pixels,stride,BIG,CENTRE,137,120,101,36,r->heads?"Heads":"Tails",LOOK.page);
        int n=snprintf(text,sizeof text,F("Heads %d"),r->heads_count);
        n+=snprintf(text+n,sizeof text-(size_t)n,DOT);
        snprintf(text+n,sizeof text-(size_t)n,F("Tails %d"),r->tails_count);
        line(pixels,stride,SMALL,214,text,LOOK.quiet);
    }
}

static void draw_date(const DateState *s,uint32_t *pixels,unsigned stride,const struct tm *today)
{
    static const char *const days[]={"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
    int year,month,day,weekday;
    char text[200],date[64],full[120];
    date_result(&(DateState){0},today,&year,&month,&day,&weekday);
    date_text(date,sizeof date,day,month-1,0,false);
    snprintf(full,sizeof full,"%s %s",named("day",days[weekday]),date);
    snprintf(text,sizeof text,F("From Today, %s"),full);
    line(pixels,stride,SMALL,44,text,LOOK.quiet);
    long long away=date_result(s,today,&year,&month,&day,&weekday);
    line(pixels,stride,BODY,164,named("day",days[weekday]),LOOK.quiet);
    date_text(text,sizeof text,day,month-1,year,false);
    line(pixels,stride,BIG,190,text,LOOK.ink);
    if(!away) snprintf(text,sizeof text,"Today");
    else if(q2l_on() && away>0) snprintf(text,sizeof text,F("In %lld days"),away);
    else if(q2l_on()) snprintf(text,sizeof text,F("%lld days ago"),-away);
    else snprintf(text,sizeof text,away>0?"In %lld %s":"%lld %s ago",away>0?away:-away,away==1||away==-1?"day":"days");
    line(pixels,stride,SMALL,218,text,LOOK.quiet);
}

static void wire(uint32_t *pixels,unsigned stride,int x0,int y0,int x1,int y1) { stroke(pixels,stride,x0,y0,x1,y1,2,LOOK.quiet); }
/* A battery cell between the wires at x, from y=84 to 190; a resistor 39 px long. */
static void circuit_cell(uint32_t *pixels,unsigned stride,int x)
{
    wire(pixels,stride,x,84,x,133);
    stroke(pixels,stride,x-12,133,x+12,133,2.5f,LOOK.ink);
    stroke(pixels,stride,x-6,141,x+6,141,2.5f,LOOK.ink);
    wire(pixels,stride,x,141,x,190);
}
static void resistor(uint32_t *pixels,unsigned stride,int x,int y)
{
    static const signed char bend[][2]={{0,0},{-7,4},{7,11},{-7,18},{7,25},{-7,32},{0,39}};
    for(int i=0;i<6;i++)
        stroke(pixels,stride,x+bend[i][0],y+bend[i][1],x+bend[i+1][0],y+bend[i+1][1],2,LOOK.ink);
}
static void result(uint32_t *pixels,unsigned stride,int x,int y,const char *name,const char *value)
{
    label(pixels,stride,SMALL,LEFT,x,y,360-x,18,name,LOOK.quiet);
    label(pixels,stride,BIG,LEFT,x,y+16,360-x,34,value,LOOK.ink);
}
static void draw_engineering(const EngineeringState *e,uint32_t *pixels,unsigned stride)
{
    double a=engineering_value(e,0),b=engineering_value(e,1);
    char text[64];
    if(e->mode==ENG_BATTERY) {
        round_fill(pixels,stride,42,100,120,70,14,LOOK.ink);
        round_fill(pixels,stride,45,103,114,64,11,LOOK.page);
        round_fill(pixels,stride,165,121,7,28,3,LOOK.ink);
        for(int i=0;i<4;i++) round_fill(pixels,stride,50+i*26,108,23,54,6,LOOK.lit);
        double hours=a/b;
        if(hours<1) snprintf(text,sizeof text,F("%.3g min"),hours*60);
        else if(hours<72) snprintf(text,sizeof text,F(hours<1.005?"%.3g hour":"%.3g hours"),hours);
        else if(hours<8760) snprintf(text,sizeof text,F("%.3g days"),hours/24);
        else snprintf(text,sizeof text,F(hours<8760*1.005?"%.3g year":"%.3g years"),hours/8760);
        result(pixels,stride,206,102,"Runs About",text);
        label(pixels,stride,SMALL,LEFT,206,154,154,18,"Ideal, without losses",LOOK.quiet);
        return;
    }
    circuit_cell(pixels,stride,52);
    if(e->mode==ENG_OHM) {
        wire(pixels,stride,52,84,150,84);
        wire(pixels,stride,52,190,150,190);
        wire(pixels,stride,150,84,150,117);
        resistor(pixels,stride,150,117);
        wire(pixels,stride,150,156,150,190);
        label(pixels,stride,BODY,LEFT,166,126,30,22,"R",LOOK.quiet);
        with_unit(text,sizeof text,a*b,"V");
        result(pixels,stride,206,84,"Voltage",text);
        with_unit(text,sizeof text,a*b*b,"W");
        result(pixels,stride,206,142,"Power",text);
    } else {
        double c=engineering_value(e,2);
        wire(pixels,stride,52,84,140,84);
        wire(pixels,stride,52,190,196,190);
        wire(pixels,stride,140,84,140,91);
        resistor(pixels,stride,140,91);
        wire(pixels,stride,140,130,140,144);
        resistor(pixels,stride,140,144);
        wire(pixels,stride,140,183,140,190);
        wire(pixels,stride,140,137,196,137);
        disc(pixels,stride,140,137,3,LOOK.ink);
        disc(pixels,stride,198,137,4,LOOK.lit);
        disc(pixels,stride,198,190,4,LOOK.quiet);
        label(pixels,stride,SMALL,LEFT,154,101,30,18,"R1",LOOK.quiet);
        label(pixels,stride,SMALL,LEFT,154,155,30,18,"R2",LOOK.quiet);
        with_unit(text,sizeof text,a*c/(b+c),"V");
        result(pixels,stride,222,110,"Output",text);
    }
}

static void draw_counter(const EventCounterState *e,uint32_t *pixels,unsigned stride)
{
    char text[96];
    snprintf(text,sizeof text,"%d",e->values[e->selected]);
    big_digits(pixels,stride,124,text,LOOK.ink);
    snprintf(text,sizeof text,F("Counter %c"),'A'+e->selected);
    if(e->save_error || e->load_failed) line(pixels,stride,SMALL,196,e->save_error?"Not Saved":"Not Loaded",LOOK.ink);
    else line(pixels,stride,SMALL,196,text,LOOK.quiet);
}

/* A number in a base, binary in groups of four. */
static void in_base(char *text,size_t size,unsigned value,int base)
{
    if(base!=2) { snprintf(text,size,base==16?"%X":"%u",value); return; }
    char *at=text;
    for(int i=15;i>=0;i--) {
        *at++=(char)('0'+(value>>i&1));
        if(i && i%4==0) *at++=' ';
    }
    *at=0;
}
static void draw_binary(const BinaryState *b,uint32_t *pixels,unsigned stride)
{
    static const char *const ops[]={"AND","OR","XOR","","","","+",GLYPH_MINUS,GLYPH_TIMES,GLYPH_DIVIDE};
    char two[24],ten[24],sixteen[24],text[200];
    unsigned shown=b->op && !b->operand?b->held:b->value;
    in_base(two,sizeof two,shown,2);
    in_base(ten,sizeof ten,shown,10);
    in_base(sixteen,sizeof sixteen,shown,16);
    if(b->error) { label(pixels,stride,BIG,RIGHT,24,34,327,36,"Divide by zero",LOOK.ink); return; }
    label(pixels,stride,BIG,RIGHT,24,34,327,36,b->base==2?two:b->base==10?ten:sixteen,LOOK.ink);
    int n=b->base==2?snprintf(text,sizeof text,F("Decimal %s"),ten):snprintf(text,sizeof text,F("Binary %s"),two);
    n+=snprintf(text+n,sizeof text-(size_t)n,DOT);
    if(b->base==16) snprintf(text+n,sizeof text-(size_t)n,F("Decimal %s"),ten);
    else snprintf(text+n,sizeof text-(size_t)n,F("Hex %s"),sixteen);
    label(pixels,stride,SMALL,RIGHT,24,72,327,20,text,LOOK.quiet);
    /* Beside the number, or where a binary one leaves room. */
    if(b->op) label(pixels,stride,b->base==2?BODY:BIG,LEFT,28,b->base==2?70:34,90,b->base==2?24:36,ops[b->op-BIN_AND],LOOK.quiet);
}

/* What one of the first buys, and whose rates they are, as their terms ask. */
static void draw_currency(const struct app *app,uint32_t *pixels,unsigned stride)
{
    static const char *const by[CURRENCY_SOURCES]={"Rates By exchangerate-api.com","Rates By frankfurter.dev"};
    const ConverterState *s=&app->currency.keys;
    char number[32], text[120];
    double rate;
    if(!app->currency.rates.fetched) return;
    line(pixels,stride,SMALL,299,by[app->currency.rates.source],LOOK.quiet);
    if(app->tool_edit) return; /* a card's arrow is where the rate goes */
    if(currency_convert(&app->currency.rates,s->from,s->to,1,&rate)) {
        currency_rate_text(number,sizeof number,rate);
        snprintf(text,sizeof text,"1 %s = %s %s",currency_code(s->from),number,currency_code(s->to));
    } else snprintf(text,sizeof text,F("No Rate for %s"),currency_code(app->currency.rates.rate[s->from]>0?s->to:s->from));
    line(pixels,stride,SMALL,66,text,LOOK.quiet);
}

static const char *card_name(const struct app *app,int i,char *text,size_t size)
{
    if(app->screen==CURRENCY) {
        int which=i==1?app->currency.keys.from:app->currency.keys.to;
        snprintf(text,size,"%s" DOT "%s",currency_code(which),T(currency_name(which)));
        return text;
    }
    if(app->screen==METRONOME) return "BPM";
    const ConverterState *c=&app->extra.converter;
    if(app->screen==CONVERTER) return i==2 && !converter_result(c,&(double){0})?converter_limit(c):converter_unit(c,i==2);
    static const char *const names[][3]={{"Focus","Break",""},{"From","To",""},{"Months","Weeks","Days"},
        {"Resistance","Current",""},{"Input","R1","R2"},{"Capacity","Load",""}};
    return names[app->screen==POMODORO?0:app->screen==RANDOMIZER?1:app->screen==DATE_CALC?2:3+app->extra.engineering.mode][i];
}
static void draw_tool(const struct app *app,uint32_t *pixels,unsigned stride,const struct layout *layout,int64_t now,const struct tm *today)
{
    const ExtraTools *t=&app->extra;
    char name[160];
    int chosen=app->screen==RANDOMIZER?t->random.kind:app->screen==ENGINEERING?t->engineering.mode:t->counter.selected;
    switch(app->screen) {
    case POMODORO: draw_pomodoro(&t->pomo,pixels,stride,now); break;
    case METRONOME: draw_metronome(app,pixels,stride,now); break;
    case RANDOMIZER: {
        RandomState shown=t->random;
        if(app_rolling(app,now)) shown=on_its_way(shown,(int)((app->rolled_until-now-1)/ROLL_STEP)+1);
        draw_random(&shown,pixels,stride);
        break;
    }
    case DATE_CALC: draw_date(&t->date,pixels,stride,today); break;
    case ENGINEERING: draw_engineering(&t->engineering,pixels,stride); break;
    case EVENT_COUNTER: draw_counter(&t->counter,pixels,stride); break;
    case CONVERTER: break; /* cards and keys only */
    case CURRENCY: draw_currency(app,pixels,stride); break;
    default: draw_binary(&t->binary,pixels,stride);
    }
    if(app->screen==RANDOMIZER || app->screen==ENGINEERING) round_fill(pixels,stride,14,36,347,30,15,LOOK.rest);
    for(int i=0;i<layout->count;i++) {
        const struct button *item=&layout->items[i];
        int x=item->x,y=item->y,w=item->w,h=item->h;
        bool on=i==app->focus;
        uint32_t ink=on?LOOK.lit_ink:LOOK.ink, quiet=on?LOOK.lit_ink:LOOK.quiet;
        if(is_card(item) && h<40) { /* a name alone, turned from its sides */
            round_fill(pixels,stride,x,y,w,h,h/2,tone(item->code,on?LOOK.lit:LOOK.rest,ink));
            label(pixels,stride,BODY,CENTRE,x+24,y,w-48,h,item->label,ink);
            if(on && app->tool_edit)
                for(int side=-1;side<=1;side+=2) {
                    int edge=side<0?x-6:x+w+5, mid=y+h/2;
                    stroke(pixels,stride,edge,mid-6,edge+side*5,mid,2,LOOK.lit);
                    stroke(pixels,stride,edge+side*5,mid,edge,mid+6,2,LOOK.lit);
                }
        } else if(is_card(item)) {
            round_fill(pixels,stride,x,y,w,h,12,tone(item->code,on?LOOK.lit:LOOK.rest,ink));
            label(pixels,stride,text_width(BIG,item->label)<=w-6?BIG:text_width(BODY,item->label)<=w-6?BODY:SMALL,CENTRE,x+2,y+6,w-4,h-28,item->label,ink);
            label(pixels,stride,SMALL,CENTRE,x+2,y+h-24,w-4,18,card_name(app,item->code-CARD,name,sizeof name),quiet);
            if(on && app->tool_edit) /* the wheel turns it */
                for(int side=-1;side<=1;side+=2) {
                    int edge=side<0?y-4:y+h+3, mid=x+w/2;
                    stroke(pixels,stride,mid-6,edge,mid,edge+side*5,2,LOOK.lit);
                    stroke(pixels,stride,mid,edge+side*5,mid+6,edge,2,LOOK.lit);
                }
        } else if(is_tab(app,item)) {
            bool open=item->code-TAB==chosen;
            uint32_t text=on?LOOK.lit_ink:open?LOOK.ink:LOOK.quiet;
            if(app->screen==EVENT_COUNTER) {
                round_fill(pixels,stride,x,y,w,h,12,tone(item->code,on?LOOK.lit:open?tab_tone():LOOK.rest,text));
                label(pixels,stride,SMALL,CENTRE,x,y+3,w,18,(const char[]){(char)('A'+item->code-TAB),0},text);
                label(pixels,stride,BODY,CENTRE,x+2,y+21,w-4,22,item->label,text);
            } else {
                if(on || open || item->code==held) round_fill(pixels,stride,x+2,y+2,w-4,h-4,(h-4)/2,tone(item->code,on?LOOK.lit:open?tab_tone():LOOK.rest,text));
                label(pixels,stride,SMALL,CENTRE,x,y,w,h,item->label,text);
            }
        } else if(app->screen==BINARY && h>40) {
            round_fill(pixels,stride,x,y,w,h,14,tone(item->code,on?LOOK.lit:LOOK.rest,ink));
            label(pixels,stride,DIGITS,CENTRE,x,y,w,h,item->label,ink);
        } else control(pixels,stride,x,y,w,h,app->screen==BINARY||app->screen==METRONOME||(number_pad(app)&&h>24)?10:h<36?h/2:18,item->code,on,item->label);
    }
}

static void draw_timer(const struct app *app,uint32_t *pixels,unsigned stride,const struct layout *layout,int64_t now)
{
    const CountdownState *t=&app->extra.countdown;
    char text[24];
    if(app->timer_alarm||t->running||app->timer_started) {
        draw_left(pixels,stride,tool_remaining(t->due_ms,t->remaining_ms,now,t->running),t->preset_ms,true,
                  app->timer_alarm?"Time's Up":t->running?"Running":"Paused");
    } else {
        int sec=(int)(t->remaining_ms/1000);
        int parts[]={sec/3600,sec/60%60,sec%60};
        static const char *const units[]={"Hours","Minutes","Seconds"};
        for(int col=0;col<3;col++) {
            int x=14+col*117,limit=col==0?24:60;
            bool on=app->focus==col;
            /* the values either side, plainer until the wheel turns them */
            uint32_t beside=on && app->timer_edit?LOOK.ink:LOOK.quiet, ink=on?LOOK.lit_ink:LOOK.ink;
            snprintf(text,sizeof text,"%02d",(parts[col]+limit-1)%limit);
            label(pixels,stride,BODY,CENTRE,x,49,113,24,text,beside);
            round_fill(pixels,stride,x,77,113,82,12,tone(col,on?LOOK.lit:LOOK.rest,ink));
            snprintf(text,sizeof text,"%02d",parts[col]);
            label(pixels,stride,DIGITS,CENTRE,x,84,113,face(DIGITS)->height,text,ink);
            label(pixels,stride,SMALL,CENTRE,x,136,113,18,units[col],ink);
            snprintf(text,sizeof text,"%02d",(parts[col]+1)%limit);
            label(pixels,stride,BODY,CENTRE,x,164,113,24,text,beside);
        }
    }
    for(int i=3;i<5;i++) pill(pixels,stride,&layout->items[i],app->focus==i);
    if(app->timer_silent) line(pixels,stride,SMALL,300,"Silent: No Ringtone Saved",LOOK.quiet);
}


/* Fixed-point dial geometry: no libm or per-frame heap allocations. */
static const int watch_sin[60]={0,107,213,316,416,512,602,685,761,828,887,935,974,1002,1018,1024,1018,1002,974,935,887,828,761,685,602,512,416,316,213,107,0,-107,-213,-316,-416,-512,-602,-685,-761,-828,-887,-935,-974,-1002,-1018,-1024,-1018,-1002,-974,-935,-887,-828,-761,-685,-602,-512,-416,-316,-213,-107};
static void watch_point(int cx,int cy,int r,int tick,int *x,int *y)
{
    tick=(tick%60+60)%60;
    *x=cx+r*watch_sin[tick]/1024;
    *y=cy-r*watch_sin[(tick+15)%60]/1024;
}
static void watch_hand(uint32_t *pixels,unsigned stride,int cx,int cy,int r,int tick,uint32_t color)
{
    int x,y;
    watch_point(cx,cy,r,tick,&x,&y);
    stroke(pixels,stride,cx,cy,x,y,2.5f,color);
    disc(pixels,stride,cx,cy,3,color);
}
static void watch_dial(uint32_t *pixels,unsigned stride,int cx,int cy,int r,int tick,bool big)
{
    disc(pixels,stride,cx,cy,r,LOOK.rest);
    for(int i=0;i<60;i++) {
        if(!big && i%5) continue;
        int x,y,x2,y2;
        watch_point(cx,cy,r-4,i,&x,&y);
        watch_point(cx,cy,r-(i%5?8:13),i,&x2,&y2);
        stroke(pixels,stride,x,y,x2,y2,i%5?1.0f:1.6f,i%5?LOOK.quiet:LOOK.ink);
        if(big && i%10==0) {
            char text[16];
            snprintf(text,sizeof text,"%d",i?i:60);
            watch_point(cx,cy,r-28,i,&x,&y); /* clear of its mark */
            label(pixels,stride,SMALL,CENTRE,x-15,y-11,30,22,text,LOOK.ink);
        }
    }
    watch_hand(pixels,stride,cx,cy,r-17,tick,LOOK.lit);
}
static void watch_controls(struct app *app,uint32_t *pixels,unsigned stride,const struct layout *layout)
{
    /* Centre starts and pauses, whatever the wheel is on: it turns the faces. */
    for(int i=0;i<2;i++) pill(pixels,stride,&layout->items[i],i==0);
    static const char *const modes[]={"Digital","Analog","Hybrid"};
    line(pixels,stride,SMALL,276,modes[app->stopwatch_mode],LOOK.quiet);
    for(int i=0;i<3;i++) disc(pixels,stride,177+i*10,296,3,i==app->stopwatch_mode?LOOK.ink:LOOK.quiet);
}
static void draw_stopwatch(struct app *app,uint32_t *pixels,unsigned stride,const struct layout *layout,int64_t now)
{
    int64_t ms=elapsed(app,now);
    char value[64];
    format_elapsed(value,sizeof value,ms);
    if(app->stopwatch_mode==1) {
        watch_dial(pixels,stride,187,139,106,(int)(ms/1000%60),true);
        watch_hand(pixels,stride,187,139,49,(int)(ms/60000%60),LOOK.quiet);
        label(pixels,stride,BODY,CENTRE,110,174,154,24,value,LOOK.ink);
    } else if(app->stopwatch_mode==2) {
        watch_dial(pixels,stride,78,78,37,(int)(ms/3600000%60),false);
        watch_dial(pixels,stride,187,78,37,(int)(ms/60000%60),false);
        watch_dial(pixels,stride,296,78,37,(int)(ms/1000%60),false);
        big_digits(pixels,stride,140,value,LOOK.ink);
        fill(pixels,stride,14,249,347,1,LOOK.rest);
        int lastx=0,lasty=0;
        unsigned count=app->lap_count<LAP_LIMIT?app->lap_count:LAP_LIMIT;
        int64_t max=1;
        for(unsigned i=0;i<count;i++)
            if(app->laps[i]>max) max=app->laps[i];
        for(unsigned i=0;i<count;i++) {
            int x=46+(int)i*92,y=240-(int)(app->laps[i]*30/max);
            if(lastx) stroke(pixels,stride,lastx,lasty,x,y,2,LOOK.lit);
            disc(pixels,stride,x,y,3,LOOK.lit);
            lastx=x;lasty=y;
        }
    } else {
        big_digits(pixels,stride,app->lap_count?54:118,value,LOOK.ink);
        unsigned count=app->lap_count<LAP_LIMIT?app->lap_count:LAP_LIMIT;
        for(unsigned i=0;i<count;i++) {
            char lap[96],num[32];
            format_elapsed(num,sizeof num,app->laps[i]);
            snprintf(lap,sizeof lap,F("Lap %u"),app->lap_count-i);
            int y=126+(int)i*30;
            fill(pixels,stride,14,y,347,1,LOOK.rest);
            label(pixels,stride,BODY,LEFT,19,y,160,30,lap,LOOK.quiet);
            label(pixels,stride,BODY,RIGHT,156,y,200,30,num,LOOK.ink);
        }
    }
    watch_controls(app,pixels,stride,layout);
}


static void draw_clip(struct app *app,uint32_t *pixels,unsigned stride)
{
    char text[96], preparing[96];
    snprintf(preparing,sizeof preparing,"%s" GLYPH_ELLIPSIS,T("Preparing audio"));
    verbatim=true;
    line(pixels,stride,BODY,48,app->clip_title,LOOK.ink);
    verbatim=false;
    if(app->clip_duration<5) {
        line(pixels,stride,SMALL,74,app->clip_status==2?preparing:"This song can't be read or is under 5 seconds",LOOK.quiet);
        return;
    }
    snprintf(text,sizeof text,"%d:%02d",app->clip_duration/60,app->clip_duration%60);
    line(pixels,stride,SMALL,70,text,LOOK.quiet);
    int left,right,end_x=SONG_X+SONG_W;
    bool stacked=song_edges(app,&left,&right);
    /* Both regions share the same rounded mask. At a song end the part goes on to the card's edge. */
    int from=left>SONG_X?left-14:0, to=right<end_x?right-14:347;
    for(int y=0;y<112;y++) for(int x=0;x<347;x++)
        plot(pixels,stride,x+14,y+87,x>=from&&x<to?LOOK.lit:LOOK.rest,round_alpha(x,y,347,112,12));
    if(app->clip_wave_ready) {
        enum { BAR=5, BARS=SONG_W/BAR };
        for(int i=0;i<BARS;i++) {
            int x=SONG_X+1+i*BAR; /* the part's scale: a sound is drawn where it is chosen */
            unsigned peak=0;
            int first=i*320/BARS,last=(i+1)*320/BARS;
            for(int j=first;j<last;j++) if(app->clip_wave[j]>peak) peak=app->clip_wave[j];
            int height=3+(int)peak*86/255;
            round_fill(pixels,stride,x,143-height/2,3,height,1,
                       x+1>=left&&x+1<right?LOOK.lit_ink:LOOK.quiet);
        }
    }
    int lx=left-4,rx=right-6; /* a mirror image: right is the first dot after the part */
    /* Separate vertically when a very short selection makes handles overlap. */
    int ly=129,ry=129;
    if(stacked) { ly=111; ry=151; }
    for(int i=0;i<2;i++) {
        int x=i?rx:lx,y=i?ry:ly;
        round_fill(pixels,stride,x-1,y-1,12,30,6,LOOK.page);
        round_fill(pixels,stride,x,y,10,28,5,LOOK.ink);
    }
    /* The clip's length, its start and its end: the wheel's one on a pill, lit as it changes it. */
    int end=app->clip_start+app->clip_length;
    for(int i=0;i<3;i++) {
        static const struct { int x,w; } chip[]={{132,111},{14,111},{250,111}};
        bool on=app->clip_focus==i, lit=on && app->clip_edit;
        if(i==0) snprintf(text,sizeof text,F("%d sec"),app->clip_length);
        else snprintf(text,sizeof text,"%s %d:%02d",word(i==1?"clip:Start":"clip:End"),(i==1?app->clip_start:end)/60,(i==1?app->clip_start:end)%60);
        uint32_t ink=lit?LOOK.lit_ink:LOOK.ink;
        if(on || held==i) round_fill(pixels,stride,chip[i].x,205,chip[i].w,28,14,tone(i,lit?LOOK.lit:on?LOOK.rest:LOOK.page,ink));
        label(pixels,stride,BODY,CENTRE,chip[i].x,205,chip[i].w,28,text,ink);
    }
    line(pixels,stride,SMALL,245,app->clip_status<0&&app->clip_error[0]?app->clip_error:
         app->clip_status==1?"Playing the preview":app->clip_status==2?preparing:
         app->clip_wave_ready?"":"No waveform",LOOK.quiet);
    for(int i=0;i<2;i++)
        control(pixels,stride,14+i*177,258,170,36,18,i+3,app->clip_focus==i+3,i?"Save":"Preview");
}
static const char *month_title(int month, int year)
{
    static char text[80];
    static const char key[] = "title:%s %d";
    const char *form = q2l_format(key);
    if (form == key)
        snprintf(text, sizeof text, "%s %d", named("title", months[month]), year);
    else
        snprintf(text, sizeof text, form, named("title", months[month]), year);
    return text;
}

void app_draw(struct app *app, uint32_t *pixels, unsigned stride, int64_t now, time_t utc, const struct tm *today)
{
    extra_tick(&app->extra,now);
    if(app->screen==COUNTDOWN && app->timer_started && !app->extra.countdown.running && !app->extra.countdown.remaining_ms) {
        app->timer_alarm=true;
        app->timer_edit=false;
        if(app->focus<3) app->focus=4;
    }
    /* Recover before indexing the month-name and day-count tables. */
    if (app->screen == CALENDAR &&
        (app->month < 0 || app->month >= 12 || app->year < 1 || app->year > 9999))
        set_today(app, today);
    struct layout layout;
    make_layout(app, &layout);
    held = under_finger(app, &layout);
    leading = main_button(app);
    typed = app->screen == BINARY ? "0123456789ABCDEF" : number_pad(app) || app->screen == CALCULATOR ? ".0123456789" : NULL;
    fill(pixels, stride, 0, 0, WIDTH, HEIGHT, LOOK.page);
    fill(pixels, stride, 0, 0, WIDTH, LOOK.bar_h, LOOK.bar);
    fill(pixels, stride, 0, LOOK.bar_h - 1, WIDTH, 1, LOOK.bar_line);
    /* What failed is in the title, always in sight: rows scroll, and 32 tasks leave no New Task to say it beside. */
    const char *notice = app->screen == WORLD_CLOCK && app->wc_save_failed ? "Not Saved" :
                         (app->screen == WORLD_CLOCK && app->wc_load_failed) || (app->screen == TODO && app->load_failed) ? "Not Loaded" : NULL;
    char title[120];
    if (notice)
        snprintf(title, sizeof title, "%s" DOT "%s", T(titles[app->screen]), T(notice));
    else if (app->screen == CALENDAR)
        snprintf(title, sizeof title, "%s", month_title(app->month, app->year));
    else if(app->screen==CAL_AGENDA)
        {
        if(q2l_on()) date_text(title,sizeof title,app->calendar_day,app->month,0,false);
        else snprintf(title,sizeof title,"%s %d",months[app->month],app->calendar_day);
    }
    else if (app->screen == WC_DETAIL)
        snprintf(title, sizeof title, "%s", WC_CITIES[app->wc_selected].name);
    else
        snprintf(title, sizeof title, "%s", titles[app->screen]);
    heading(pixels, stride, app->screen, title);
    char value[160];
    if(app->screen==RINGTONE) { draw_clip(app,pixels,stride); return; }
    if(app->screen==COUNTDOWN) { draw_timer(app,pixels,stride,&layout,now); return; }
    if(tool_screen(app)) {
        draw_tool(app,pixels,stride,&layout,now,today);
        if(app->confirm) draw_popup(app,pixels,stride);
        return;
    }

    switch (app->screen) {
    case STOPWATCH:
        draw_stopwatch(app,pixels,stride,&layout,now);
        return;
    case CALENDAR:
        draw_calendar(app, pixels, stride, today);
        break;
    case TODO:
        first_row = LOOK.bar_h;
        for (int i = 0; i < layout.count; ++i) {
            const struct button *item = &layout.items[i];
            bool task = item->code < app->task_count;
            const char *state = app->save_failed && item->code == app->task_index ? "Not Saved" : "";
            verbatim = task;
            draw_row(pixels, stride, item, item->code == app->focus, NULL, task && *state ? T(state) : state, true,
                     !task ? ADD : app->tasks[item->code].done ? DONE_TASK : OPEN_TASK);
            verbatim = false;
        }
        first_row = 0;
        return;
    case TASK_ACTIONS: {
        char lines[TASK_LINES][TASK_LENGTH + 4];
        int count = wrap_lines(app->tasks[app->task_index].text, WIDTH - 2 * LOOK.text_x, lines, TASK_LINES);
        verbatim = true;
        for (int i = 0; i < count; ++i)
            label(pixels, stride, BODY, LEFT, LOOK.text_x, LOOK.bar_h + 8 + i * TASK_LINE_H, WIDTH - 2 * LOOK.text_x,
                  TASK_LINE_H, lines[i], LOOK.ink);
        verbatim = false;
        break;
    }
    case EDIT_TASK: {
        /* The field: long names keep their end, where typing happens, in
         * view; the caret follows the text, or underlines the letter a
         * multi-tap can still change. */
        int pending = t9_pending(app, now);
        char shown[TASK_LENGTH + 8];
        fit_text(shown, sizeof shown, BODY, app->draft[0] ? app->draft : "Task name", 300, true);
        verbatim = app->draft[0];
        round_fill(pixels, stride, 14, 34, 347, 30, 8, LOOK.rest);
        label(pixels, stride, BODY, LEFT, 24, 34, 300, 30, shown, app->draft[0] ? LOOK.ink : LOOK.quiet);
        verbatim = false;
        int caret = app->draft[0] ? 24 + text_width(BODY, shown) : 21;
        if (pending >= 0 && app->draft[0]) {
            int w = text_width(BODY, shown + strlen(shown) - 1);
            fill(pixels, stride, caret - w, 59, w, 2, LOOK.lit);
        } else
            fill(pixels, stride, caret + 1, 39, 2, 20, LOOK.lit);
        /* The open key's letters, the one in the text lit; else how long the name is. */
        if (pending >= 0) {
            char set[8];
            t9_letters(app, pending, set, sizeof set);
            for (int i = 0; set[i]; ++i) {
                char one[2] = {set[i], 0};
                int x = 18 + i * 26;
                bool on = i == app->t9_tap;
                if (on)
                    round_fill(pixels, stride, x, 66, 24, 24, 6, LOOK.lit);
                label(pixels, stride, BODY, CENTRE, x, 66, 24, 24, one, on ? LOOK.lit_ink : LOOK.ink);
            }
        }
        if (app->draft[0]) {
            snprintf(value, sizeof value, F("%u of %u"), (unsigned)strlen(app->draft) % 1000u, (unsigned)TASK_LENGTH);
            label(pixels, stride, SMALL, RIGHT, 206, 66, 150, 24, app->save_failed ? "Not Saved" : value, LOOK.quiet);
        }
        break;
    }
    case CALCULATOR:
        if (app->op && !app->error)
            label(pixels, stride, BIG, LEFT, 28, 40, 40, 48, calculator_label(app->op), LOOK.quiet);
        label(pixels, stride, BIG, RIGHT, 64, 40, 287, 48, app->number, LOOK.ink);
        break;
    case WORLD_CLOCK:
        first_row = LOOK.bar_h; /* a row that a finger moves goes under the title */
        for (int i = 0; i < layout.count; ++i) {
            if (layout.items[i].code == app->wc_count)
                draw_row(pixels, stride, &layout.items[i], app->focus == app->wc_count, NULL, "", true, ADD);
            else
                draw_world_clock_row(app, pixels, stride, &layout.items[i], utc, today);
        }
        first_row = 0;
        return;
    case WC_MAP:
        draw_world_clock_map(app, pixels, stride, utc);
        return;
    case WC_DETAIL:
        draw_world_clock_detail(app, pixels, stride, utc);
        break;
    case CAL_AGENDA:
        if(!app->calendar_agenda_count) line(pixels,stride,BODY,150,"No Events",LOOK.quiet);
        for(unsigned i=0;i<6 && i+(unsigned)app->calendar_page*6<app->calendar_agenda_count;++i)
{
                verbatim=true;
                label(pixels,stride,BODY,LEFT,14,36+(int)i*37,347,37,app->calendar_agenda[i],LOOK.ink);
                verbatim=false;
            }
        break;
    case CAL_SETTINGS: {
        char working[80];
        snprintf(working,sizeof working,"%s" GLYPH_ELLIPSIS,T("Working"));
        const char *const status[]={"Not Connected",working,"Synced","","Authorize on Your Phone","Connected"};
        int state=app->calendar_status;
        for(int i=0;i<layout.count;i++)
            draw_row(pixels,stride,&layout.items[i],i==app->focus,
                     i==0?state<0?"Unavailable":status[state<6&&status[state][0]?state:0]:
                     /* When these events came is only known until the tool closes. */
                     i==1?app->calendar_last[0]?app->calendar_last:app->calendar_saved?NULL:"Last Synced: Never":NULL,"",false,NO_SIGN);
        int y=layout.items[2].y+layout.items[2].h+10;
        const char *url=app->calendar_url;
        for(int i=0;i<3 && *url;++i) {
            int n=50; /* as many of its letters as a line has room for: it is typed on a phone */
            do snprintf(value,sizeof value,"%.*s",n,url); while(text_width(SMALL,value)>335 && --n);
            line(pixels,stride,SMALL,y+9+i*18,value,LOOK.ink);
            url+=strlen(value);
        }
        break;
    }
    case RINGTONE: case HOME: case COUNTDOWN: case CONVERTER: case CURRENCY: case POMODORO: case RANDOMIZER: case DATE_CALC: case ENGINEERING:
    case EVENT_COUNTER: case BINARY: case METRONOME:
        break;
    }

    for (int i = 0; i < layout.count; ++i) {
        const struct button *item = &layout.items[i];
        bool selected = i == app->focus;
        switch (app->screen) {
        case CALENDAR: case CAL_AGENDA:
            if (item->code <= 100) /* the days are drawn */
                pill(pixels, stride, item, selected);
            break;
        case HOME: case TASK_ACTIONS: case WC_DETAIL:
            draw_row(pixels, stride, item, selected, NULL, "", app->screen == HOME, NO_SIGN);
            break;
        case CAL_SETTINGS:
            break;
        default:
            control(pixels, stride, item->x, item->y, item->w, item->h, 10, item->code, selected, item->label);
        }
    }
    if (app->confirm)
        draw_popup(app, pixels, stride);
}

void app_draw_running(struct app *app, uint32_t *pixels, unsigned stride, int64_t now, time_t utc, const struct tm *today, int *whole)
{
    bool metronome = app->screen == METRONOME && app->extra.metro.running;
    if (!metronome && !(app->screen == STOPWATCH && app->running)) *whole = 2;
    else if (*whole) --*whole;
    else if (metronome) first_row = 26, end_row = 200;                /* the beat and the pendulum */
    else if (app->stopwatch_mode == 1) first_row = 46, end_row = 232; /* the hands */
    else if (app->stopwatch_mode == 2) first_row = 54, end_row = 190; /* the hands and the digits */
    else first_row = app->lap_count ? 54 : 118, end_row = first_row + 50;
    app_draw(app, pixels, stride, now, utc, today);
    first_row = 0;
    end_row = HEIGHT;
}
