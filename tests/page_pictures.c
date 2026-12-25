/* SPDX-License-Identifier: GPL-3.0-only
 * Draws the tools' pages in every theme, dark and light, with the highlight on each place; in one theme also what a press there
 * shows; and each page once in every language of lang/ in the current folder. For each picture it writes a line,
 * "page<TAB>theme<TAB>place", and then the pixels as they are in memory. tests/page_pictures.py compares two of these programs.
 * All that a page shows is set here, so that two runs draw the same. SCREENS is app.h's list of them: one that is not in tools[]
 * is drawn as it opens. For more of its states, give it a place in tools[] and set_page().
 */
#define _GNU_SOURCE
#include <glob.h>
#include "app.c"

static struct app app;
static const struct tm today = { .tm_year = 124, .tm_mon = 1, .tm_mday = 29, .tm_hour = 12, .tm_wday = 4 };

static const struct { enum screen screen; const char *name; int states; bool more; } tools[] = { /* more: see set_page() */
    { HOME, "Menu", 1 }, { STOPWATCH, "Stopwatch", 3, true }, { CALENDAR, "Calendar", 1 }, { CAL_AGENDA, "Calendar events", 2 },
    { CAL_SETTINGS, "Calendar settings", 7 }, { TODO, "To-Do List", 2, true }, { EDIT_TASK, "Task keyboard", 2 },
    { TASK_ACTIONS, "Task", 2, true }, { CALCULATOR, "Calculator", 1 }, { WORLD_CLOCK, "World Clock", 3 },
    { WC_DETAIL, "World Clock city", 2 }, { WC_MAP, "World Clock map", 2 }, { POMODORO, "Pomodoro", 3, true },
    { METRONOME, "Metronome", 2 }, { COUNTDOWN, "Timer", 4, true }, { RANDOMIZER, "Random Generator", RANDOM_KINDS, true },
    { DATE_CALC, "Date Calculator", 3, true }, { ENGINEERING, "Engineering", 5, true }, { EVENT_COUNTER, "Event Counter", 4, true },
    { BINARY, "Binary Calculator", 4 }, { CURRENCY, "Currency Converter", 6, true }, { RINGTONE, "Ringtone Editor", 6, true },
    { CONVERTER, "Unit Converter", 8, true },
};

static const enum screen screens[] = { SCREENS };
#define TEXT(...) #__VA_ARGS__
#define NAMES(...) TEXT(__VA_ARGS__)

static int city(const char *name)
{
    int i = 0;
    while (i < WC_CITY_COUNT - 1 && strcmp(WC_CITIES[i].name, name)) ++i;
    return i;
}

/* more: a value is being changed, times and texts are long. */
static void set_page(enum screen screen, int state, bool more, int place)
{
    ExtraTools *t = &app.extra;
    app_init(&app, "no-such-folder/tasks.tsv");
    app_open_calendar(&app, &today);
    app.screen = screen;
    app.focus = place;
    app.confirm_act = place;
    app.tool_edit = app.timer_edit = app.clip_edit = more;
    app.stopwatch_mode = state;
    app.running = state == 1;
    app.elapsed = more ? 5025670 : 65000;
    app.lap_count = 2;
    app.laps[0] = 30000;
    app.laps[1] = 35000;
    app.calendar_day = 21;
    app.calendar_status = screen == CAL_SETTINGS ? state - 1 : 0;
    app.calendar_agenda_count = state ? 7 : 0; /* one more than a page has room for */
    for (int i = 0; i < 6; ++i) snprintf(app.calendar_agenda[i], sizeof app.calendar_agenda[i], "%d:30 Event %d", 8 + i, i);
    app.task_count = 1;
    app.tasks[0] = (struct task){ .done = !state, .text = "Buy milk" };
    if (more) snprintf(app.tasks[0].text, sizeof app.tasks[0].text, "%s", "Take the long way home past the river, the old mill and the market, and buy bread");
    app.save_failed = state;
    if (state) strcpy(app.draft, "Buy milk");
    app.wc_count = 2;
    app.wc_saved[0] = city("Los Angeles");
    app.wc_saved[1] = city("Moscow");
    app.wc_selected = city(state ? "Sydney" : "Moscow");
    app.wc_save_failed = state == 1;
    app.wc_load_failed = state == 2;
    app.wc_map = wc_map_position(&WC_CITIES[app.wc_selected]);
    t->pomo.phase = state == 2;
    if (state == 1) t->pomo.remaining_ms = 60000;
    if (more) t->pomo.sessions = 6;
    t->metro.muted = t->metro.running = state;
    app.timer_silent = !state;
    app.timer_started = state;
    app.timer_alarm = state == 3;
    t->countdown = (CountdownState){ .remaining_ms = more ? 5025000 : 60000, .preset_ms = 7200000, .running = state == 1 };
    t->countdown.due_ms = 1000 + t->countdown.remaining_ms;
    t->random = (RandomState){ .seed = 1, .kind = screen == RANDOMIZER ? state : 0, .lo = 1, .hi = 100, .result = 42, .before = { 7, 93 }, .before_count = 2,
                               .dice = 2, .face = { 3, 5 }, .heads = more, .heads_count = 3, .tails_count = 2 };
    t->date.days = state * 10 - 10;
    t->engineering.mode = state < 2 ? state : ENG_BATTERY;
    if (state == 3) t->engineering.at[ENG_BATTERY][1] = 0;
    if (state == 4) t->engineering.at[ENG_BATTERY][0] = 0;
    t->counter.values[0] = more ? 12345 : 7;
    t->counter.save_error = state == 1;
    t->counter.load_failed = state == 2;
    t->binary.base = state == 0 ? 2 : state == 1 ? 10 : 16;
    t->binary.value = 10861;
    t->binary.error = state == 3;
    app.currency.status = state == 1 || state == 5 ? CURRENCY_FETCH_FAILED : state == 2 ? CURRENCY_FETCH_BUSY : CURRENCY_FETCH_IDLE;
    if (state > 1) app.currency.rates.published = app.currency.rates.fetched = 1709164800;
    for (int i = 0; state > 1 && state != 4 && i < currency_count(); ++i) app.currency.rates.rate[i] = i + 1;
    app.clip_duration = state ? 200 : 4;
    app.clip_length = 20;
    app.clip_focus = place % 3;
    app.clip_status = screen == RINGTONE && state < 4 ? state - 1 : 0;
    app.clip_wave_ready = state == 5;
    for (int i = 0; i < (int)sizeof app.clip_wave; ++i) app.clip_wave[i] = (unsigned char)(i * 7);
    if (screen == CONVERTER) t->converter.kind = state;
    if (screen == CAL_SETTINGS && state == 6) app.confirm = CONFIRM_DISCONNECT;
    if (screen == TASK_ACTIONS && state) app.confirm = CONFIRM_DELETE;
    if (screen == EVENT_COUNTER && state == 3) app.confirm = CONFIRM_RESET;
}

static void draw(const char *page, const char *theme, int place)
{
    static uint32_t pixels[WIDTH * HEIGHT];
    app_draw(&app, pixels, HEIGHT, 1000, 1709208000, &today);
    for (int i = 0; i < WIDTH * HEIGHT; ++i) pixels[i] &= 0xffffff; /* the rest is not seen */
    printf("%s\t%s\t%d\n", page, theme, place + 1);
    fwrite(pixels, 1, sizeof pixels, stdout);
}

enum how { EACH_PLACE, PRESSED_TOO, ONCE };

static void draw_page(enum screen screen, const char *name, int state, bool more, const char *theme, enum how how)
{
    char page[100], pressed[120];
    struct layout layout;
    snprintf(page, sizeof page, "%s %d%s", name, state + 1, more ? ", other values" : "");
    snprintf(pressed, sizeof pressed, "%s, pressed", page);
    for (int place = 0, places = 1; place < places; ++place) {
        set_page(screen, state, more, place);
        make_layout(&app, &layout);
        if (how != ONCE) places = app.confirm ? 2 : list_screen(&app) ? list_rows(&app) : layout.count;
        draw(page, theme, place);
        if (how != PRESSED_TOO) continue;
        app_input(&app, "k u 218", 1000, &today);
        draw(pressed, theme, place);
    }
}

static void draw_all(const char *theme, enum how how)
{
    for (unsigned i = 0; i < sizeof tools / sizeof *tools; ++i)
        for (int state = 0; state < tools[i].states; ++state)
            for (int more = 0; more <= tools[i].more; ++more) draw_page(tools[i].screen, tools[i].name, state, more, theme, how);
    char names[] = NAMES(SCREENS), *next = names;
    for (unsigned i = 0; i < sizeof screens / sizeof *screens; ++i) {
        const char *name = strtok(next, ", ");
        bool known = false;
        next = NULL;
        for (unsigned k = 0; k < sizeof tools / sizeof *tools; ++k) known |= tools[k].screen == screens[i];
        if (!known) draw_page(screens[i], name, 0, false, theme, how);
    }
}

static void put(const char *folder, const char *name, const char *text)
{
    char path[200];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    FILE *file = fopen(path, "w");
    if (!file || fputs(text, file) < 0 || fclose(file)) exit(1);
}

int main(void)
{
    static const char *const themes[] = { "Minimal", "Classic", "Modern", "Classic Modern" };
    char config[100], theme[60], folder[] = "/tmp/page-pictures-XXXXXX";
    for (int look = 0; look < 8; ++look) {
        sprintf(config, "[IPOD]\nTHEME=%d\nLIGHT=%d\n[SYSSET]\nTIME24H=%d\n", look / 2, look % 2, look % 3 != 0);
        sprintf(theme, "%s %s", themes[look / 2], look % 2 ? "light" : "dark");
        app_theme(config, "", NULL, 12);
        draw_all(theme, look == 5 ? PRESSED_TOO : EACH_PLACE);
    }
    glob_t found = { 0 };
    if (!mkdtemp(folder) || glob("lang/*.tsv", 0, NULL, &found)) return 1;
    app_theme("[IPOD]\nTHEME=2\nLIGHT=1\n", "", NULL, 12);
    for (size_t i = 0; i < found.gl_pathc; ++i) {
        char file[60];
        int size = (int)strlen(found.gl_pathv[i]) - 9; /* without lang/ and .tsv */
        snprintf(config, sizeof config, "[Q2POD]\nLANG=%.*s\n", size, found.gl_pathv[i] + 5);
        snprintf(file, sizeof file, "q2-lang-%.*s.tsv", size, found.gl_pathv[i] + 5);
        put(folder, "config.ini", config);
        put(folder, file, "#\n"); /* the firmware has it too */
        if (!q2l_init(folder, "lang")) return 1;
        snprintf(theme, sizeof theme, "Modern light in %.*s", size, found.gl_pathv[i] + 5);
        draw_all(theme, ONCE);
    }
    return fflush(stdout) || ferror(stdout);
}
