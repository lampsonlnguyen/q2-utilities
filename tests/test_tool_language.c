/* SPDX-License-Identifier: GPL-3.0-only
 * The tools in Q2 Pod's language, with the language files that go on the card: no English is left on a page, dates are in
 * the language's own form and order, every text is on the screen whole and apart from its neighbours, and what the owner
 * typed stays as it was typed. The dates expected here are written by hand.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../src/q2_lang.h"

/* Every text drawn in the language, and where its ink is. */
static struct heard { char text[256]; int size, x, end, left, right, top, bottom; } heard[96];
static int heard_count;
static q2l_put real_put;
static void ink_at(void *context, int x, int y, unsigned alpha)
{
    struct heard *h = &heard[heard_count];
    if (x < h->left) h->left = x;
    if (x > h->right) h->right = x;
    if (y < h->top) h->top = y;
    if (y > h->bottom) h->bottom = y;
    real_put(context, x, y, alpha);
}
static void put_ink(void *context, int x, int y, unsigned alpha); /* app.c draws on the screen with it, and else only looks at a letter */
static int hear(const char *text, int size, int slot, int x, int y, int right, q2l_put put, void *context)
{
    struct heard *h = &heard[heard_count];
    if (put != put_ink) return q2l_draw(text, size, slot, x, y, right, put, context);
    assert(heard_count < 95 && strlen(text) < sizeof h->text);
    *h = (struct heard){ .size = size, .x = x, .left = 9999, .right = -1, .top = 9999, .bottom = -1 };
    strcpy(h->text, text);
    real_put = put;
    h->end = q2l_draw(text, size, slot, x, y, right, ink_at, context);
    ++heard_count;
    return h->end;
}
/* And every text got ready, for those that need no letter the app's own face lacks: it draws them itself. */
static char spoken[65536];
static __attribute__((format(printf, 3, 4))) int said(char *out, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(out, size, format, args);
    va_end(args);
    size_t used = strlen(spoken);
    if (used < sizeof spoken - 600) snprintf(spoken + used, sizeof spoken - used, "%s\n", out);
    return n;
}
/* Names, signs of keys and units, and what a currency service asks for are the same in every language. */
static const char *const names[] = {
    "Google Calendar", "Pomodoro", "Rates By exchangerate-api.com", "mAh", "Bin", "Dec", "Hex", "Del", "space",
    "abc", "def", "ghi", "jkl", "mno", "pqrs", "tuv", "wxyz" };
/* The other English words that the language's file was asked for and does not have. */
static char left_over[4096];
static __attribute__((format_arg(1))) const char *asked(const char *english)
{
    const char *text = q2l_text(english);
    int letters = 0, small = 0;
    for (const char *c = english; text == english && q2l_on() && *c; ++c) {
        for (unsigned i = 0; !letters && i < sizeof names / sizeof *names; ++i)
            if (!strncmp(c, names[i], strlen(names[i]))) c += strlen(names[i]);
        if (!*c) break;
        bool lower = *c >= 'a' && *c <= 'z';
        letters = lower || (*c >= 'A' && *c <= 'Z') ? letters + 1 : 0;
        small = letters ? small + lower : 0;
        if (letters < 3 || !small) continue;
        size_t used = strlen(left_over);
        if (!strstr(left_over, english)) snprintf(left_over + used, sizeof left_over - used, "  %s\n", english);
        break;
    }
    return text;
}
#define q2l_draw hear
#define q2l_text asked
#define snprintf(...) said(__VA_ARGS__)
#include "../src/app.c"
#undef snprintf

#define DATA "build/host/tool-language"
static struct app app;
static int64_t now;
static const struct tm today = { .tm_year = 126, .tm_mon = 11, .tm_mday = 21, .tm_hour = 10, .tm_wday = 1 };
static const time_t utc = 1709208000; /* Thursday 2024-02-29 12:00 */
static uint32_t pixels[WIDTH * HEIGHT];

static void put_file(const char *name, const char *text)
{
    char path[128];
    snprintf(path, sizeof path, DATA "/%s", name);
    FILE *file = fopen(path, "w");
    assert(file && fputs(text, file) >= 0 && !fclose(file));
}
/* Where this line of text is among those got ready, or NULL. */
static const char *line_said(const char *text)
{
    char line[300];
    snprintf(line, sizeof line, "\n%s\n", text);
    return strstr(spoken, line);
}
/* What the player has when it is set to a language; "" for English. */
static void speak(const char *code)
{
    char text[64];
    snprintf(text, sizeof text, "[Q2POD]\nLANG=%s\n", code);
    put_file("config.ini", text);
    if (*code) {
        snprintf(text, sizeof text, "q2-lang-%s.tsv", code);
        put_file(text, "#\n");
    }
    assert(q2l_init(DATA, "lang") == !!*code);
}
static void draw(void)
{
    heard_count = 0;
    strcpy(spoken, "\n");
    app_draw(&app, pixels, HEIGHT, now, utc, &today);
}
static bool shows(const char *text)
{
    draw();
    for (int i = 0; i < heard_count; ++i)
        if (!strcmp(heard[i].text, text)) return true;
    if (line_said(text)) return true;
    fprintf(stderr, "not shown: %s\nshown:%s", text, spoken);
    return false;
}
static int city(const char *name)
{
    for (int i = 0; i < WC_CITY_COUNT; ++i)
        if (!strcmp(WC_CITIES[i].name, name)) return i;
    assert(!"a city of World Clock");
    return 0;
}

/* Page after page of every tool, in the states that have words of their own; false after the last. */
static bool page(int i)
{
    static const enum screen screens[] = {
        STOPWATCH, STOPWATCH, STOPWATCH, CALENDAR, CAL_AGENDA, CAL_SETTINGS, CAL_SETTINGS, CAL_SETTINGS, CAL_SETTINGS,
        CAL_SETTINGS, CAL_SETTINGS, CAL_SETTINGS, TODO, TODO, TODO, EDIT_TASK, EDIT_TASK, TASK_ACTIONS, TASK_ACTIONS, CALCULATOR,
        WORLD_CLOCK, WORLD_CLOCK, WORLD_CLOCK, WC_DETAIL, WC_DETAIL, WC_MAP, POMODORO, POMODORO, POMODORO, METRONOME, METRONOME,
        COUNTDOWN, COUNTDOWN, COUNTDOWN, COUNTDOWN, RANDOMIZER, RANDOMIZER, RANDOMIZER, DATE_CALC, DATE_CALC, DATE_CALC,
        ENGINEERING, ENGINEERING, ENGINEERING, ENGINEERING, ENGINEERING, EVENT_COUNTER, EVENT_COUNTER, EVENT_COUNTER,
        EVENT_COUNTER, BINARY, BINARY, BINARY, BINARY, CURRENCY, CURRENCY, CURRENCY, CURRENCY, CURRENCY, CURRENCY,
        RINGTONE, RINGTONE, RINGTONE, RINGTONE, RINGTONE, RINGTONE,
        CONVERTER, CONVERTER, CONVERTER, CONVERTER, CONVERTER, CONVERTER, CONVERTER, CONVERTER };
    if (i == (int)(sizeof screens / sizeof *screens)) return false;
    int state = 0; /* the how manieth page of its tool */
    while (i - state > 0 && screens[i - state - 1] == screens[i]) ++state;
    ExtraTools *t = &app.extra;
    app_init(&app, "build/host/no-such-folder/tasks.tsv");
    app_open_calendar(&app, &today);
    app.screen = screens[i];
    now = 1000;
    switch (app.screen) {
    case STOPWATCH:
        app.stopwatch_mode = state;
        app.running = state == 1;
        app.elapsed = 65000;
        app.lap_count = 2;
        app.laps[0] = 30000;
        app.laps[1] = 35000;
        break;
    case CAL_AGENDA: app.calendar_day = 21; break;
    case CAL_SETTINGS:
        app.calendar_status = state - 1;
        app.calendar_connected = state % 2;
        if (state == 6) app.confirm = CONFIRM_DISCONNECT;
        break;
    case TODO: case EDIT_TASK: case TASK_ACTIONS:
        app.task_count = 1;
        app.tasks[0] = (struct task){ .done = true, .text = "7" };
        app.save_failed = app.screen == TODO && state;
        app.load_failed = state == 1;
        app.task_index = state == 2; /* the task, then New Task */
        if (app.screen == EDIT_TASK && state) strcpy(app.draft, "7");
        if (app.screen == TASK_ACTIONS && state) app.confirm = CONFIRM_DELETE;
        break;
    case WORLD_CLOCK: case WC_DETAIL: case WC_MAP:
        app.wc_count = 2;
        app.wc_saved[0] = city("Los Angeles");
        app.wc_saved[1] = city("Moscow");
        app.wc_selected = city(state ? "Sydney" : "Moscow"); /* where it is summer, and where that is never */
        app.wc_save_failed = state == 1;
        app.wc_load_failed = state == 2;
        app.wc_map = wc_map_position(&WC_CITIES[app.wc_selected]);
        break;
    case POMODORO:
        t->pomo.phase = state == 2;
        if (state == 1) t->pomo.remaining_ms = 60000;
        break;
    case METRONOME: t->metro.muted = t->metro.running = state; break;
    case COUNTDOWN:
        app.timer_silent = !state;
        app.timer_started = state;
        app.timer_alarm = state == 3;
        t->countdown = (CountdownState){ .due_ms = 61000, .remaining_ms = 60000, .preset_ms = 120000, .running = state == 1 };
        break;
    case RANDOMIZER:
        t->random.kind = state;
        t->random.before[0] = t->random.before_count = 1;
        t->random.dice = 2;
        t->random.face[0] = t->random.face[1] = 3;
        break;
    case DATE_CALC: t->date.days = state * 10 - 10; break;
    case ENGINEERING:
        t->engineering.mode = state < 2 ? state : ENG_BATTERY;
        if (state == 3) t->engineering.at[ENG_BATTERY][1] = 0;
        if (state == 4) t->engineering.at[ENG_BATTERY][0] = 0;
        break;
    case EVENT_COUNTER:
        t->counter.save_error = state == 1;
        t->counter.load_failed = state == 2;
        if (state == 3) app.confirm = CONFIRM_RESET;
        break;
    case BINARY:
        t->binary.base = state == 0 ? 2 : state == 1 ? 10 : 16;
        t->binary.error = state == 3;
        break;
    case CURRENCY:
        app.currency.status = state == 1 || state == 5 ? CURRENCY_FETCH_FAILED : state == 2 ? CURRENCY_FETCH_BUSY : CURRENCY_FETCH_IDLE;
        if (state < 2) break;
        app.currency.rates.published = app.currency.rates.fetched = 1797897751; /* 22 December 2026 */
        for (int k = 0; state != 4 && k < currency_count(); ++k) app.currency.rates.rate[k] = k + 1;
        break;
    case RINGTONE:
        app.clip_duration = state ? 200 : 4;
        app.clip_length = 20;
        app.clip_status = state < 4 ? state - 1 : 0;
        app.clip_wave_ready = state == 5;
        break;
    case CONVERTER: t->converter.kind = state; break;
    default: break;
    }
    return true;
}

/* Russian has no Latin letters, so an English word on a page is one that the program does not look up, or looks up by
 * another text than the tables have. These are names, signs of keys and units, and what the currency services ask for. */
static void check_no_english(void)
{
    speak("ru");
    for (int i = 0; page(i); ++i) {
        size_t before = strlen(left_over);
        draw();
        if (left_over[before]) fprintf(stderr, "in English on page %d, screen %d:\n%s", i, (int)app.screen, left_over + before);
    }
    assert(!left_over[0]);
}

/* The button over the currencies has room for all it says, in each of the three faces. */
static void check_rates_button(const char *code)
{
    speak(code);
    for (int look = 0; look < 3; ++look) {
        char theme[32], text[PHRASE_SIZE];
        snprintf(theme, sizeof theme, "[IPOD]\nTHEME=%d\n", look);
        app_theme(theme, "", NULL, 12);
        for (int i = 0; page(i); ++i) {
            if (app.screen != CURRENCY) continue;
            struct layout l;
            make_layout(&app, &l);
            int room = l.items[0].w - 6, width = text_width(BUTTON, l.items[0].label);
            assert(l.items[0].code == REFRESH);
            if (translated(text, sizeof text, l.items[0].label)) width = q2l_width(text, q2l_fit(text, PHRASE[BUTTON].size, room));
            if (width > room) fprintf(stderr, "%s, look %d: %s has %d of %d px\n", code, look, l.items[0].label, room, width);
            assert(width <= room);
        }
    }
    app_theme("", "", NULL, 12);
}

/* In every language: whole, on the screen, and not over another text. */
static void check_places(void)
{
    int languages = 0;
    DIR *folder = opendir("lang");
    assert(folder);
    for (struct dirent *e; (e = readdir(folder));) {
        char *dot = strstr(e->d_name, ".tsv");
        if (!dot) continue;
        *dot = 0;
        speak(e->d_name);
        ++languages;
        for (int i = 0; page(i); ++i) {
            draw();
            for (int k = 0; k < heard_count; ++k) {
                const struct heard *a = &heard[k];
                bool good = a->end == a->x + q2l_width(a->text, a->size) && a->left >= 0 && a->right < WIDTH;
                for (int j = 0; j < k && good && !app.confirm; ++j)
                    good = a->left > heard[j].right || heard[j].left > a->right || a->top > heard[j].bottom || heard[j].top > a->bottom;
                if (good) continue;
                fprintf(stderr, "%s, page %d, screen %d: %s, %d to %d\n", e->d_name, i, (int)app.screen, a->text, a->left, a->right);
                assert(!"the text has its place");
            }
        }
        /* The longest titles are not cut: one text of the language, or put together and then drawn in the app's own face. */
        for (int look = 0; look < 6; ++look) {
            enum screen list = look % 2 ? TODO : WORLD_CLOCK;
            const char *name = q2l_text(titles[list]), *notice = q2l_text("Not Loaded");
            char theme[32], one[128], two[258];
            snprintf(theme, sizeof theme, "[IPOD]\nTHEME=%d\n", look / 2);
            app_theme(theme, "", NULL, 12);
            app = (struct app){ .screen = list, .load_failed = true, .wc_load_failed = true };
            snprintf(one, sizeof one, "%s · %s", name, notice);
            snprintf(two, sizeof two, "%s" DOT "%s\n%s" DOT "%s", name, notice, name, notice);
            draw();
            bool whole = line_said(two);
            for (int k = 0; k < heard_count; ++k) whole |= !strcmp(heard[k].text, one);
            if (!whole) fprintf(stderr, "%s, look %d: %s\n", e->d_name, look / 2, one);
            assert(whole);
        }
        check_rates_button(e->d_name);
    }
    closedir(folder);
    check_rates_button("");
    assert(languages > 1);
}

/* Titles, rows and column heads as a calendar in that language has them. */
static void check_dates(void)
{
    static const struct { const char *code, *month, *day, *february, *heads[7], *there, *from, *weekday, *later, *soon, *ago, *rates; } dates[] = {
        { "de", "Dezember 2026", "21. Dezember", "21. Februar", { "So.", "Mo.", "Di.", "Mi.", "Do.", "Fr.", "Sa." }, "Donnerstag, 29. Februar 2024",
          "Ab heute, Montag 21. Dezember", "Donnerstag", "31. Dezember 2026", "In 10 Tagen", "Vor 10 Tagen", "Kurse vom 22. Dez. 2026" },
        { "ru", "Декабрь 2026", "21 декабря", "21 февраля", { "вс", "пн", "вт", "ср", "чт", "пт", "сб" }, "Четверг, 29 февраля 2024",
          "От сегодня, Понедельник 21 декабря", "Четверг", "31 декабря 2026", "Через 10 дн.", "10 дн. назад", "Курсы за 22 дек. 2026" },
        { "ja", "2026年12月", "12月21日", "2月21日", { "日", "月", "火", "水", "木", "金", "土" }, "木曜日, 2024年2月29日",
          "今日から、月曜日 12月21日", "木曜日", "2026年12月31日", "10日後", "10日前", "2026年12月22日のレート" } };
    for (unsigned i = 0; i < sizeof dates / sizeof *dates; ++i) {
        speak(dates[i].code);
        app_init(&app, "build/host/no-such-folder/tasks.tsv");
        app_open_calendar(&app, &today);
        assert(shows(dates[i].month));
        int x = -1;
        for (int day = 0; day < 7; ++day) { /* from left to right */
            int at = -1;
            for (int k = 0; k < heard_count; ++k)
                if (!strcmp(heard[k].text, dates[i].heads[day])) at = heard[k].x;
            if (at < 0 && line_said(dates[i].heads[day])) at = (int)(line_said(dates[i].heads[day]) - spoken);
            assert(at > x);
            x = at;
        }
        app.screen = CAL_AGENDA;
        app.calendar_day = 21;
        assert(shows(dates[i].day));
        app.month = 1;
        assert(shows(dates[i].february));

        app.screen = WC_DETAIL;
        app.wc_selected = city("Moscow");
        assert(shows(dates[i].there));

        app.screen = DATE_CALC;
        app.extra.date = (DateState){ .days = 10 };
        assert(shows(dates[i].from) && shows(dates[i].weekday) && shows(dates[i].later) && shows(dates[i].soon));
        app.extra.date.days = -10;
        assert(shows(dates[i].ago));

        app.screen = CURRENCY;
        app.currency.rates.published = app.currency.rates.fetched = 1797897751;
        assert(shows(dates[i].rates));
    }
}

/* The rows of the screen from top to bottom as they were in English. */
static uint32_t in_english[WIDTH * HEIGHT];
static bool as_in_english(int top, int bottom)
{
    draw();
    for (int x = 0; x < WIDTH; ++x)
        for (int y = top; y < bottom; ++y)
            if (pixels[x * HEIGHT + HEIGHT - 1 - y] != in_english[x * HEIGHT + HEIGHT - 1 - y]) return false;
    return true;
}
/* Tasks and songs with names that are words of the app too: Regen, Fertig, Kalender. */
static void check_own_words(void)
{
    static const char *const own[] = { "Rain", "Done", "Calendar" };
    struct layout rows;
    for (int german = 0; german < 2; ++german) {
        speak(german ? "de" : "");
        app_init(&app, "build/host/no-such-folder/tasks.tsv");
        for (int i = 0; i < 3; ++i) strcpy(app.tasks[app.task_count++].text, own[i]);

        app.screen = TODO;
        make_layout(&app, &rows);
        assert(rows.count == 4);
        if (german) {
            assert(as_in_english(rows.items[0].y, rows.items[3].y));
            assert(shows(q2l_text("To-Do List")) && shows(q2l_text("New Task"))); /* the app's own words are German around them */
        }
        draw();
        memcpy(in_english, pixels, sizeof pixels);

        for (int i = 0; i < 3; ++i) {
            static uint32_t before[3][3][WIDTH * HEIGHT];
            static const struct { enum screen screen; int top, bottom; } places[] = { { TASK_ACTIONS, 34, 56 }, { EDIT_TASK, 34, 64 }, { RINGTONE, 38, 60 } };
            for (int k = 0; k < 3; ++k) {
                app.screen = places[k].screen;
                app.task_index = i;
                strcpy(app.draft, own[i]);
                strcpy(app.clip_title, own[i]);
                app.clip_duration = 100;
                app.clip_length = 10;
                if (german) {
                    memcpy(in_english, before[i][k], sizeof pixels);
                    assert(as_in_english(places[k].top, places[k].bottom) && heard_count);
                } else {
                    draw();
                    memcpy(before[i][k], pixels, sizeof pixels);
                }
            }
        }
    }
    /* Letters that only the language's file has are drawn from it, as they were typed; and a done task is marked. */
    app.screen = TODO;
    strcpy(app.tasks[1].text, "Käse kaufen");
    app.tasks[1].done = true;
    assert(shows("Käse kaufen") && shows(q2l_text("Done")));
    /* A task in the last row does not make the next picture's own words the owner's. */
    for (app.task_count = 3; app.task_count < 12; ++app.task_count) strcpy(app.tasks[app.task_count].text, "Rain");
    draw();
    assert(shows(q2l_text("To-Do List")));
    app.screen = EDIT_TASK;
    app.draft[0] = 0;
    assert(shows(q2l_text("Task name")));
}

/* An event's title that is too long ends after a whole letter, and as late as there is room. */
static void check_long_title(void)
{
    static const char title[] = "10:00  Встреча с родителями учеников третьего класса в большом зале старшеклассников";
    speak("ru");
    app_init(&app, "build/host/no-such-folder/tasks.tsv");
    app_open_calendar(&app, &today);
    app.screen = CAL_AGENDA;
    app.calendar_day = 21;
    app.calendar_agenda_count = 1;
    strcpy(app.calendar_agenda[0], title);
    draw();
    const struct heard *line = NULL;
    for (int i = 0; i < heard_count; ++i)
        if (!strncmp(heard[i].text, "10:00", 5)) line = &heard[i];
    assert(line && q2l_width(title, line->size) > 347);
    char longest[256] = "";
    size_t n = 0;
    for (size_t next = 0; title[next];) { /* one whole letter more, while it fits */
        do ++next; while (((unsigned char)title[next] & 0xc0) == 0x80);
        char text[256];
        snprintf(text, sizeof text, "%.*s…", (int)next, title);
        if (q2l_width(text, line->size) > 347) break;
        strcpy(longest, text);
        n = next;
    }
    assert(n > 40 && !strcmp(line->text, longest));
}

/* The owner's words with a letter that is not in the language's file, nor in the app's own face, are drawn with the nearest one. */
static void check_letters(void)
{
    static const struct { const char *code, *own, *drawn; } words[] = {
        { "de", "Käse für Österreich’s Straße 🎉", "Käse für Osterreich's Straße ?" }, { "ja", "歯医者 カレンダー", "??? カレンダー" },
        { "vi", "Họp với Nguyễn – José", "Họp với Nguyen - José" }, { "pl", "Łódź i ŻÓŁĆ", "Łódź i ZOŁĆ" } };
    app_init(&app, "build/host/no-such-folder/tasks.tsv");
    app.task_count = 1;
    for (unsigned i = 0; i < sizeof words / sizeof *words; ++i) {
        speak(words[i].code);
        strcpy(app.tasks[0].text, words[i].own);
        strcpy(app.clip_title, words[i].own);
        strcpy(app.calendar_agenda[0], words[i].own);
        app.calendar_agenda_count = 1;
        static const enum screen screens[] = { TODO, TASK_ACTIONS, RINGTONE, CAL_AGENDA };
        for (int k = 0; k < 4; ++k) {
            app.screen = screens[k];
            assert(shows(words[i].drawn));
        }
        assert(!strcmp(app.tasks[0].text, words[i].own)); /* it is only drawn like that */
    }

    /* Without the language they are the same picture as in plain letters, also where only one of them is left that was not. */
    static const struct { const char *own, *plain; } titles[] = { { "Beyoncé – Déjà Vu", "Beyonce - Deja Vu" }, { "Ölwechsel", "Olwechsel" } };
    for (int k = 0; k < 2; ++k) {
        static const enum screen screens[] = { TODO, TASK_ACTIONS, RINGTONE };
        speak(k ? "de" : "");
        for (int i = 0; i < 3; ++i) {
            app.screen = screens[i];
            strcpy(app.tasks[0].text, titles[k].plain);
            strcpy(app.clip_title, titles[k].plain);
            draw();
            memcpy(in_english, pixels, sizeof pixels);
            strcpy(app.tasks[0].text, titles[k].own);
            strcpy(app.clip_title, titles[k].own);
            assert(as_in_english(0, HEIGHT));
        }
    }
}

/* A task's lines end after whole letters and fit, in the language's letters and in the app's own. */
static void check_task_lines(void)
{
    static const char *const tasks[] = {
        "Zadzwonić do dentysty w sprawie wizyty, kupić ser i chleb, a potem Mama Marek Maja Tomek Magda Wanda",
        "ażółćżółćżółćżółćżółćżółćżółćżółćżółćżółćżółćżółćżółćżółćżółć", "żmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmm" };
    char lines[TASK_LINES][TASK_LENGTH + 4], joined[TASK_LENGTH * 2], wide[TASK_LENGTH + 1];
    speak("pl");
    app_init(&app, "build/host/no-such-folder/tasks.tsv");
    app.task_count = 1;
    app.screen = TASK_ACTIONS;
    for (unsigned at = 0; at < 3 * sizeof tasks / sizeof *tasks; ++at) {
        unsigned i = at % 3;
        app_theme(at < 3 ? "[IPOD]\nTHEME=0\n" : at < 6 ? "[IPOD]\nTHEME=1\n" : "[IPOD]\nTHEME=2\n", "", NULL, 12);
        int width = WIDTH - 2 * LOOK.text_x, count = wrap_lines(tasks[i], width, lines, TASK_LINES);
        joined[0] = 0;
        for (int k = 0; k < count; ++k) {
            assert(q2l_width(lines[k], 17) <= width);
            strcat(strcat(joined, k && !i ? " " : ""), lines[k]);
        }
        assert(count > 1 && count < TASK_LINES && !strcmp(joined, tasks[i]));
        strcpy(app.tasks[0].text, tasks[i]);
        struct layout rows;
        make_layout(&app, &rows);
        assert(rows.items[0].y == LOOK.bar_h + 8 + TASK_LINE_H * count + 8); /* right below them */
        for (int k = 0; k < count; ++k) assert(shows(lines[k]));
        for (int k = 0; k < heard_count; ++k) assert(heard[k].size == 17 || !strstr(tasks[i], heard[k].text)); /* not smaller to make room */
    }
    app_theme("", "", NULL, 12);
    int width = WIDTH - 2 * LOOK.text_x;
    memset(wide, 'W', TASK_LENGTH);
    wide[TASK_LENGTH] = 0;
    memcpy(wide, "ż", 2);
    for (int i = 1; i < 6; ++i) memcpy(wide + 20 * i + 21, "ż", 2);
    int count = wrap_lines(wide, width, lines, TASK_LINES);
    assert(count == TASK_LINES && strstr(lines[count - 1], "…") && q2l_width(lines[count - 1], q2l_fit(lines[count - 1], 17, width)) <= width);
    assert(wrap_lines("żż", 1, lines, TASK_LINES) == 2 && !strcmp(lines[0], "ż")); /* narrower than a letter: still ends */
}

int main(void)
{
    mkdir("build/host", 0755);
    mkdir(DATA, 0755);
    app_theme("", "", NULL, 12);
    check_no_english();
    check_dates();
    check_own_words();
    check_long_title();
    check_letters();
    check_task_lines();
    check_places();
    puts("The tools in Q2 Pod's languages: words, dates, places and the owner's own text passed");
}
