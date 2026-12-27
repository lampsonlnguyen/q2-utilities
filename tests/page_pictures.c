/* SPDX-License-Identifier: GPL-3.0-only
 * Draws the tools' pages in every theme, dark and light, with the highlight on each place, and what a press there shows. A press
 * that brings other words opens a new page, whose places are pressed too, up to three presses in all. Then each page in
 * every language of lang/ in the current folder, in three themes. For each picture it writes a line, "page<TAB>theme<TAB>place<TAB>checksum".
 * With a file as argument, which has a 1 for each picture that is wanted and a 0 for each other, it writes only those, and after
 * each line the pixels as they are in memory. tests/page_pictures.py compares two of these programs.
 * All that a page shows is set here, so that two runs draw the same. SCREENS is app.h's list of them: one that is not in tools[]
 * is drawn as it opens. For more of its states, give it a place in tools[] and set_page().
 */
#define _GNU_SOURCE
#include <glob.h>
#include <stdint.h>
#include "calendar_sync.h"
#include "q2_lang.h"

/* The words of what is drawn: only small letters, as another number, or what the owner typed, makes no other page. */
static uint64_t words;
static const char *heard(const char *text)
{
    for (const char *c = text; *c; ++c)
        if (*c >= 'a' && *c <= 'z') words = (words ^ (unsigned char)*c) * 1099511628211u;
    return q2l_text(text);
}
#define q2l_text heard
#include "app.c"

static struct app app;
static const struct tm today = { .tm_year = 124, .tm_mon = 1, .tm_mday = 29, .tm_hour = 12, .tm_wday = 4 };

static const struct { enum screen screen; const char *name; int states; bool more; } tools[] = { /* more: see set_page() */
    { HOME, "Menu", 1 }, { STOPWATCH, "Stopwatch", 3, true }, { CALENDAR, "Calendar", 1 }, { CAL_AGENDA, "Calendar events", 2 },
    { CAL_SETTINGS, "Calendar settings", 7 }, { TODO, "To-Do List", 3, true }, { EDIT_TASK, "Task keyboard", 2 },
    { TASK_ACTIONS, "Task", 2, true }, { CALCULATOR, "Calculator", 2 }, { WORLD_CLOCK, "World Clock", 3 },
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
static void set_page(enum screen screen, int state, bool more)
{
    ExtraTools *t = &app.extra;
    app_init(&app, "no-such-folder/tasks.tsv");
    app_open_calendar(&app, &today);
    app.screen = screen;
    app.tool_edit = app.timer_edit = app.clip_edit = more;
    app.stopwatch_mode = state;
    app.running = state == 1;
    app.elapsed = more ? 5025670 : 65000;
    app.lap_count = 2;
    app.laps[0] = 30000;
    app.laps[1] = 35000;
    app.calendar_day = 21;
    app.calendar_status = screen == CAL_SETTINGS ? state - 1 : 0;
    app.calendar_connected = app.calendar_status == CAL_SYNC_OK || app.calendar_status == CAL_SYNC_CONNECTED;
    app.calendar_agenda_count = state ? 7 : 0; /* one more than a page has room for */
    for (int i = 0; i < 6; ++i) snprintf(app.calendar_agenda[i], sizeof app.calendar_agenda[i], "%d:30 Event %d", 8 + i, i);
    app.task_count = 1;
    app.tasks[0] = (struct task){ .done = !state, .text = "Buy milk" };
    if (more) snprintf(app.tasks[0].text, sizeof app.tasks[0].text, "%s", "Take the long way home past the river, the old mill and the market, and buy bread");
    app.save_failed = state;
    app.load_failed = state == 1;
    app.task_index = state == 2; /* the task, then New Task */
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
    app.clip_status = screen == RINGTONE && state < 4 ? state - 1 : 0;
    app.clip_wave_ready = state == 5;
    for (int i = 0; i < (int)sizeof app.clip_wave; ++i) app.clip_wave[i] = (unsigned char)(i * 7);
    if (screen == CONVERTER) t->converter.kind = state;
    if (screen == CONVERTER && more) strcpy(t->converter.entry, "-300"); /* too cold, where it is a temperature */
    if (screen == CALCULATOR && state) {
        app.error = true;
        strcpy(app.number, "Divide by zero");
    }
    if (screen == CAL_SETTINGS && state == 6) app.confirm = CONFIRM_DISCONNECT;
    if (screen == TASK_ACTIONS && state) app.confirm = CONFIRM_DELETE;
    if (screen == EVENT_COUNTER && state == 3) app.confirm = CONFIRM_RESET;
}

static struct { struct app app; char name[200]; uint64_t words; int presses; } pages[500]; /* first those listed here, then those that presses open */
static int count;
static FILE *wanted;
static uint32_t pixels[WIDTH * HEIGHT];

static void look(void)
{
    words = 0;
    app_draw(&app, pixels, HEIGHT, 1000, 1709208000, &today);
}

static void draw(const char *page, const char *theme, int place)
{
    unsigned long long sum = 1;
    if (wanted && fgetc(wanted) != '1') return;
    look();
    for (int i = 0; i < WIDTH * HEIGHT; ++i) {
        pixels[i] &= 0xffffff; /* the rest is not seen */
        sum = (sum ^ pixels[i]) * 1099511628211u;
    }
    printf("%s\t%s\t%d\t%llx\n", page, theme, place + 1, sum);
    if (wanted) fwrite(pixels, 1, sizeof pixels, stdout);
}

static void add(const char *name, int presses)
{
    if (count == sizeof pages / sizeof *pages) {
        fprintf(stderr, "no room for %s\n", name);
        return;
    }
    pages[count].app = app;
    pages[count].words = words;
    pages[count].presses = presses;
    snprintf(pages[count++].name, sizeof pages->name, "%s", name);
}

static void list_pages(void)
{
    char name[100], names[] = NAMES(SCREENS), *next = names;
    for (unsigned i = 0; i < sizeof tools / sizeof *tools; ++i)
        for (int state = 0; state < tools[i].states; ++state)
            for (int more = 0; more <= tools[i].more; ++more) {
                snprintf(name, sizeof name, "%s %d%s", tools[i].name, state + 1, more ? ", other values" : "");
                set_page(tools[i].screen, state, more);
                look();
                add(name, 0);
            }
    for (unsigned i = 0; i < sizeof screens / sizeof *screens; ++i) {
        const char *screen = strtok(next, ", ");
        bool known = false;
        next = NULL;
        for (unsigned k = 0; k < sizeof tools / sizeof *tools; ++k) known |= tools[k].screen == screens[i];
        if (known) continue;
        set_page(screens[i], 0, false);
        look();
        add(screen, 0);
    }
}

/* The page with the highlight on a place, and how many places it has. */
static int show(int page, int place)
{
    struct layout layout;
    app = pages[page].app;
    app.focus = place;
    app.confirm_act = place;
    app.clip_focus = place;
    make_layout(&app, &layout);
    int places = app.confirm ? 2 : list_screen(&app) ? list_rows(&app) : app.screen == RINGTONE ? 5 : layout.count;
    return places ? places : 1;
}

static void press(void)
{
    app_input(&app, "k u 218", 1000, &today);
}

static void press_on(void)
{
    char name[200], number[12];
    struct layout layout;
    for (int page = 0; page < count; ++page) /* grows */
        for (int place = 0; pages[page].presses < 2 && place < show(page, place); ++place) {
            make_layout(&app, &layout);
            const char *on = app.confirm ? place ? "yes" : "Cancel" : place < layout.count ? layout.items[place].label : "";
            snprintf(number, sizeof number, "%d", place + 1);
            snprintf(name, sizeof name, "%.150s > %s", pages[page].name, *on ? on : number);
            for (int i = 0; i < count; ++i)
                if (!strcmp(pages[i].name, name)) { /* another place with the same label */
                    snprintf(name, sizeof name, "%.150s > %.20s, place %d", pages[page].name, on, place + 1);
                    break;
                }
            press();
            look();
            int same = 0;
            while (same < count && pages[same].words != words) ++same;
            if (same == count) add(name, pages[page].presses + 1);
        }
}

static void draw_all(const char *theme, bool each_place)
{
    char pressed[220];
    for (int page = 0; page < count; ++page)
        for (int place = 0; place < (each_place ? show(page, place) : 1); ++place) {
            show(page, place);
            draw(pages[page].name, theme, place);
            if (!each_place) continue;
            show(page, place);
            press();
            snprintf(pressed, sizeof pressed, "%s, pressed", pages[page].name);
            draw(pressed, theme, place);
        }
}

static void put(const char *folder, const char *name, const char *text)
{
    char path[200];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    FILE *file = fopen(path, "w");
    if (!file || fputs(text, file) < 0 || fclose(file)) exit(1);
}

static void use_theme(int number, char *name) /* 0 to 7 */
{
    static const char *const themes[] = { "Minimal", "Classic", "Modern", "Classic Modern" };
    char config[100];
    sprintf(config, "[IPOD]\nTHEME=%d\nLIGHT=%d\n[SYSSET]\nTIME24H=%d\n", number / 2, number % 2, number % 3 != 0);
    sprintf(name, "%s %s", themes[number / 2], number % 2 ? "light" : "dark");
    app_theme(config, "", NULL, 12);
}

static void use_language(const char *folder, const char *code) /* "": none */
{
    char config[60], file[60];
    snprintf(config, sizeof config, "[Q2POD]\nLANG=%s\n", code);
    snprintf(file, sizeof file, "q2-lang-%s.tsv", code);
    put(folder, "config.ini", config);
    if (*code) put(folder, file, "#\n"); /* the firmware has it too */
    if (q2l_init(folder, "lang") != !!*code) exit(1);
}

int main(int argc, char **argv)
{
    char theme[60], code[20], folder[] = "/tmp/page-pictures-XXXXXX";
    glob_t found = { 0 };
    if (argc > 1 && !(wanted = fopen(argv[1], "r"))) return 1;
    if (!mkdtemp(folder) || glob("lang/*.tsv", 0, NULL, &found)) return 1;
    use_language(folder, "de"); /* any: heard() is asked only when there is one */
    use_theme(5, theme);
    list_pages();
    press_on();
    use_language(folder, "");
    for (int look = 0; look < 8; ++look) {
        use_theme(look, theme);
        draw_all(theme, true);
    }
    for (size_t i = 0; i < found.gl_pathc; ++i) {
        snprintf(code, sizeof code, "%.*s", (int)strlen(found.gl_pathv[i]) - 9, found.gl_pathv[i] + 5); /* without lang/ and .tsv */
        use_language(folder, code);
        for (int look = 1; look < 6; look += 2) { /* light only, and Classic Modern has Classic's letters */
            use_theme(look, theme);
            snprintf(theme + strlen(theme), sizeof theme - strlen(theme), " in %s", code);
            draw_all(theme, false);
        }
    }
    return fflush(stdout) || ferror(stdout);
}
