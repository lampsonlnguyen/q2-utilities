/* SPDX-License-Identifier: GPL-3.0-only */
#include "app.h"
#include "worldclock.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct app app;
static uint32_t pixels[WIDTH * HEIGHT];
static const struct tm today = {.tm_year = 124, .tm_mon = 1, .tm_mday = 29};
/* 2024-02-29 12:00 UTC, the same day as the `today` fixture. */
static const time_t UTC = 1709208000;

static void send(const char *message, int64_t now)
{
    app_input(&app, message, now, &today);
    app_draw(&app, pixels, HEIGHT, now, UTC, &today);
}

static void tap(int x, int y, int64_t now)
{
    char message[40];
    snprintf(message, sizeof message, "t d %d %d", x, y);
    send(message, now);
    snprintf(message, sizeof message, "t u %d %d", x, y);
    send(message, now);
}

/* Row i of a one-line list under Minimal, the default theme: 48 px from its 30 px bar. */
static void tap_row(int i, int64_t now)
{
    tap(50, 30 + 48 * i + 20, now);
}

static uint32_t at(int x, int y)
{
    return pixels[x * HEIGHT + HEIGHT - 1 - y] & 0xffffff;
}

static void theme_is(const char *config, int hour)
{
    app_theme(config, "", NULL, hour * 60);
}

static void back(void)
{
    send("k u 170", 5000);
}

static void stopwatch(void)
{
    send("k u 218", 0);
    assert(app.screen == STOPWATCH);
    /* Buttons: y=254..313. */
    tap(311, 282, 100);
    tap(64, 282, 1600);
    tap(311, 282, 2400);
    assert(!app.running && app.elapsed == 2300 && app.laps[0] == 1500);
    /* The readout's digits, above the laps. */
    uint32_t paper = pixels[2 * HEIGHT + HEIGHT - 1 - 120];
    int ink = 0;
    for (int y = 65; y < 105; ++y)
        for (int x = 0; x < WIDTH; ++x)
            ink += pixels[x * HEIGHT + HEIGHT - 1 - y] != paper;
    assert(ink > 50);
    /* One configured wheel detent changes exactly one display mode. */
    app.wheel=0;
    send("w -28", 2800);
    assert(app.stopwatch_mode==1 && app.elapsed==2300);
    send("w -28", 2810);
    assert(app.stopwatch_mode==2 && app.elapsed==2300);
    tap(311, 282, 3000);
    tap(311, 282, 3200);
    assert(app.elapsed == 2500);
    tap(64, 282, 4000);
    assert(!app.elapsed && !app.lap_count);
    back();
}

/* The times column of the lap list as drawn: x 196..355, y 126..245. */
enum { LAPS_X = 196, LAPS_Y = 126, LAPS_W = 160, LAPS_H = 120 };

static void lap_times(uint32_t *copy)
{
    for (int x = LAPS_X; x < LAPS_X + LAPS_W; ++x)
        for (int y = LAPS_Y; y < LAPS_Y + LAPS_H; ++y)
            *copy++ = at(x, y);
}

/* A fresh run: start at `start`, then press Lap that many seconds later, for each entry. */
static void run_laps(int64_t start, const int *seconds, int count)
{
    tap(311, 282, start);
    for (int i = 0; i < count; ++i)
        tap(64, 282, start + seconds[i] * 1000);
    tap(311, 282, start + seconds[count - 1] * 1000 + 100); /* pause */
}

/* The list shows the last four laps, each as the time since the lap before it. With more than
 * four laps the oldest visible row must still be a split, not the time since the start. */
static void stopwatch_laps(void)
{
    static uint32_t four[LAPS_W * LAPS_H], six[LAPS_W * LAPS_H];
    send("k u 218", 0);
    assert(app.screen == STOPWATCH);
    app.stopwatch_mode = 0;
    /* Four laps of 3, 4, 5 and 6 s ... */
    run_laps(10000, (const int[]){3, 7, 12, 18}, 4);
    lap_times(four);
    tap(64, 282, 40000); /* reset */
    assert(!app.lap_count);
    /* ... and six laps of 1, 2, 3, 4, 5 and 6 s: the last four rows show the same splits. */
    run_laps(50000, (const int[]){1, 3, 6, 10, 15, 21}, 6);
    assert(app.lap_count == 6);
    lap_times(six);
    int ink[LAPS_H / 30] = { 0 };
    uint32_t paper = at(2, 130);
    for (int x = 0; x < LAPS_W; ++x)
        for (int y = 0; y < LAPS_H; ++y)
            if (y % 30 && four[x * LAPS_H + y] != paper) ++ink[y / 30]; /* not the row separators */
    for (int i = 0; i < LAPS_H / 30; ++i) assert(ink[i] > 50);
    assert(!memcmp(four, six, sizeof four));
    tap(64, 282, 90000); /* reset */
    back();
}

static void calendar(void)
{
    tap_row(3, 0); /* Calendar */
    assert(app.screen == CALENDAR && app.year == 2024 && app.month == 1);
    /* Today has the open tab's tone in its grid cell; the wheel's day is lit. */
    assert(at(222, 176) == 0x5d5d5e);
    assert(at(222, 80) == 0xd8d8d8);
    assert(at(222, 152) == 0); /* the 22nd is not today */
    for (int i = 0; i < 10; ++i)
        tap(50, 252, 0);
    assert(app.year == 2023 && app.month == 3);
    assert(at(318, 176) == 0); /* nor is 29 April 2023, a Saturday */
    tap(187, 252, 0);
    assert(app.year == 2024 && app.month == 1);

    /* The wheel stays on the button it just used, whatever the length of the month it lands in:
     * the day cells come first, so the buttons' item numbers change with the month's length. */
    app.year = 2024; app.month = 0; /* January: 31 days, so Next is item 33 */
    app.focus = 31 + 2;
    for (int month = 1; month <= 4; ++month) { /* 29, 31, 30, 31 days */
        send("k u 218", 0);
        assert(app.screen == CALENDAR && app.year == 2024 && app.month == month);
    }
    app.year = 2024; app.month = 4; /* May: 31 days, so Previous is item 31 */
    app.focus = 31;
    for (int month = 3; month >= 0; --month) { /* 30, 31, 29, 31 days */
        send("k u 218", 0);
        assert(app.screen == CALENDAR && app.year == 2024 && app.month == month);
    }
    app.year = 2024; app.month = 3; /* April: 30 days, so Today is item 31 */
    app.focus = 31;
    send("k u 218", 0);
    assert(app.month == 1 && app.focus == 29 + 1); /* February 2024 has 29 days */
    send("k u 218", 0);
    assert(app.screen == CALENDAR && app.month == 1);
    back();
}

/* Exercise the direct-launch path as well as the Utilities home menu. */
static void calendar_direct_launch(void)
{
    struct app direct;
    app_init(&direct, app.task_path);
    for (int month = 0; month < 12; ++month) {
        struct tm date = { .tm_year = 126, .tm_mon = month, .tm_mday = 1 };
        app_open_calendar(&direct, &date);
        assert(direct.screen == CALENDAR && direct.year == 2026 && direct.month == month);
        app_draw(&direct, pixels, HEIGHT, 0, UTC, &date);
        /* No calendar day may appear between the six-week grid and buttons. */
        uint32_t paper = pixels[2 * HEIGHT + HEIGHT - 1 - 220];
        for (int x = 19; x < 355; ++x)
            for (int y = 213; y < 232; ++y)
                assert(pixels[x * HEIGHT + HEIGHT - 1 - y] == paper);
        /* A number in every cell from the 1st, under its weekday, to the month's last day, and in no other. */
        static const int first[12] = { 4, 0, 0, 3, 5, 1, 3, 6, 2, 4, 0, 2 }, days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        for (int cell = 0; cell < 42; ++cell) {
            int ink = 0;
            for (int x = 19 + cell % 7 * 48; x < 67 + cell % 7 * 48; ++x)
                for (int y = 68 + cell / 7 * 24; y < 92 + cell / 7 * 24; ++y) ink += pixels[x * HEIGHT + HEIGHT - 1 - y] != paper;
            assert(!ink == (cell < first[month] || cell >= first[month] + days[month]));
        }
    }
    /* December -> January -> December, using the actual touch buttons. */
    const struct tm december = { .tm_year = 126, .tm_mon = 11, .tm_mday = 31 };
    app_open_calendar(&direct, &december);
    app_input(&direct, "t d 300 260", 0, &december);
    app_input(&direct, "t u 300 260", 1, &december);
    assert(direct.year == 2027 && direct.month == 0);
    app_input(&direct, "t d 50 260", 2, &december);
    app_input(&direct, "t u 50 260", 3, &december);
    assert(direct.year == 2026 && direct.month == 11);
    /* Corrupt month state must recover before any table lookup. */
    direct.month = 12;
    app_draw(&direct, pixels, HEIGHT, 0, UTC, &december);
    assert(direct.year == 2026 && direct.month == 11);
    direct.month = -1;
    app_draw(&direct, pixels, HEIGHT, 0, UTC, &december);
    assert(direct.month == 11);
}

static void agenda_snapshot(const char *path, int count)
{
    FILE *file = fopen(path, "w");
    assert(file);
    fputs("Q2CAL/1\n"
          "2024-01-31\t2024-02-02\tAll day\tFrom January\n"
          "2024-02-28\t2024-03-02\tAll day\tInto March\n"
          "2024-03-01\t2024-03-01\tAll day\tOther month\n", file);
    for (int i = 1; i <= count; ++i)
        fprintf(file, "2024-02-10\t2024-02-10\tAll day\tEvent %d\n", i);
    assert(fclose(file) == 0);
}

static void agenda_reload(const char *dir)
{
    char path[160];
    snprintf(path, sizeof path, "%s/agenda", dir);
    struct app view = { .screen = CAL_AGENDA, .year = 2024, .month = 1, .calendar_day = 10,
                        .calendar_page = 1, .focus = 1 };
    agenda_snapshot(path, 13);
    calendar_load_view(&view, path);
    assert(view.calendar_page == 1 && view.focus == 1 && view.calendar_agenda_count == 13);
    assert(!strcmp(view.calendar_agenda[0], "All day  Event 7"));
    assert(!strcmp(view.calendar_agenda[5], "All day  Event 12"));
    assert(view.calendar_counts[1] == 1 && view.calendar_counts[2] == 1);
    assert(!view.calendar_counts[3] && view.calendar_counts[10] == 13);
    assert(view.calendar_counts[28] == 1 && view.calendar_counts[29] == 1);

    /* Sync removes Next, then removes the page we were on altogether. */
    agenda_snapshot(path, 12);
    calendar_load_view(&view, path);
    assert(view.calendar_page == 1 && view.focus == 0);
    assert(!strcmp(view.calendar_agenda[0], "All day  Event 7"));
    app_input(&view, "k u 218", 0, &today);
    assert(view.calendar_page == 0); /* Centre still selects Previous. */
    calendar_load_view(&view, path);
    app_input(&view, "k u 218", 0, &today);
    assert(view.calendar_page == 1);
    agenda_snapshot(path, 6);
    calendar_load_view(&view, path);
    assert(!view.calendar_page && view.calendar_agenda_count == 6);
    assert(!strcmp(view.calendar_agenda[5], "All day  Event 6"));

    view.screen = CALENDAR;
    view.focus = 30;
    calendar_load_view(&view, path);
    assert(view.focus == 30);
    assert(unlink(path) == 0);
    view.screen = CAL_AGENDA;
    view.calendar_page = view.focus = 1;
    calendar_load_view(&view, path);
    assert(!view.calendar_page && !view.focus && !view.calendar_agenda_count);
}

/* Titles with letters that the English faces lack are drawn with the nearest ones, and any other letter as one question mark. */
static void agenda_letters(const char *dir)
{
    static const struct { const char *title, *drawn; } titles[] = {
        { "Lunch with Jos\u00e9", "Lunch with Jose" }, { "Mom\u2019s birthday", "Mom's birthday" }, { "Jose\u0301", "Jose" },
        { "9\u201310 \u201cStra\u00dfe\u201d", "9-10 \"Strasse\"" }, { "\u0141\u00f3d\u017a, \u00c6r\u00f8", "Lodz, AEro" },
        { "Họp với Nguyễn ở Đà Nẵng", "Hop voi Nguyen o Da Nang" }, { "Zażółć gęślą jaźń", "Zazolc gesla jazn" },
        { "Příliš žluťoučký kůň", "Prilis zlutoucky kun" }, { "Árvíztűrő tükörfúrógép", "Arvizturo tukorfurogep" },
        { "Þórður æfir ¡Íñigo!", "Thordur aefir !Inigo!" }, { "Iğdır'ın ŞİŞ kebabı", "Igdir'in SIS kebabi" }, { "Ştiinţă, ţară, știință", "Stiinta, tara, stiinta" },
        { "5\u00a0× 3 ÷ 2 − 1 · 4 µm • b…", "5 \035 3 \034 2 \036 1 \037 4 \031m \037 b\033" },
        { "Party \U0001f389!", "Party ?!" }, { "\u2764\ufe0f \U0001f468\u200d\U0001f469", "? ??" }, { "\u6b6f\u533b\u8005", "???" },
        { "Œuf, cœur, þ, Ĳĳ, Mỹ lưu ý", "OEuf, coeur, th, IJij, My luu y" }, { "a\u0300\u036f\u200b\u200f\ufe00\ufe0fb", "ab" }, { "\u0370\u2010\u2015\ufe10\u0e01", "?--??" },
        { "Half \xc3", "Half ?" }, { "\xa1 \xff \xe5\x80!", "? ? ?!" }, { "Plain ~ 'text'", "Plain ~ 'text'" } };
    static uint32_t plain[WIDTH * HEIGHT];
    char path[160];
    snprintf(path, sizeof path, "%s/agenda", dir);
    for (unsigned i = 0; i < sizeof titles / sizeof *titles; ++i)
        for (int k = 0; k < 2; ++k) {
            FILE *file = fopen(path, "w");
            assert(file && fprintf(file, "Q2CAL/1\n2024-02-10\t2024-02-10\tAll day\t%s\n", k ? titles[i].title : titles[i].drawn) > 0 && !fclose(file));
            struct app view = { .screen = CAL_AGENDA, .year = 2024, .month = 1, .calendar_day = 10 };
            calendar_load_view(&view, path);
            app_draw(&view, k ? pixels : plain, HEIGHT, 0, UTC, &today);
            if (k && memcmp(pixels, plain, sizeof plain)) { fprintf(stderr, "%s is not drawn as %s\n", titles[i].title, titles[i].drawn); assert(!"the title"); }
        }
    assert(unlink(path) == 0);
}

/* Events over several days, over a month's end and over New Year: the days they mark, and the pages they are on. */
static void agenda_spans(const char *dir)
{
    static const struct { int year, month; const char *days; } marks[] = { /* each day of the month, X for a marked one */
        { 2026, 9, ".............................XX" },
        { 2026, 10, "........................XX...." },
        { 2026, 11, "....................X........XX" },
        { 2027, 0, "XX............................X" },
        { 2027, 1, "XXXXXXXXXXXXXXXXXXXXXXXXXXXX" },
        { 2027, 2, "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXX." },
        { 2027, 3, ".............................." },
    };
    static const struct { int year, month, day; const char *line; } pages[] = {
        { 2026, 9, 31, "All day  Harvest" }, { 2026, 10, 26, "All day  Fair" }, { 2026, 11, 21, "09:00-10:00  Dentist" }, { 2026, 11, 29, NULL }, { 2026, 11, 31, "All day  Skiing" },
        { 2027, 0, 1, "All day  Skiing" }, { 2027, 0, 3, NULL }, { 2027, 1, 14, "All day  Course" }, { 2027, 2, 30, "All day  Course" },
    };
    char path[160];
    snprintf(path, sizeof path, "%s/agenda", dir);
    FILE *file = fopen(path, "w");
    assert(file);
    fputs("Q2CAL/1\n"
          "2026-10-30\t2026-10-31\tAll day\tHarvest\n"
          "2026-11-25\t2026-11-26\tAll day\tFair\n"
          "2026-12-21\t2026-12-21\t09:00-10:00\tDentist\n"
          "2026-12-30\t2027-01-02\tAll day\tSkiing\n"
          "2027-01-31\t2027-03-30\tAll day\tCourse\n", file);
    assert(fclose(file) == 0);

    for (unsigned i = 0; i < sizeof marks / sizeof *marks; ++i) {
        struct app view = { .screen = CALENDAR, .year = marks[i].year, .month = marks[i].month };
        calendar_load_view(&view, path);
        for (int day = 1; marks[i].days[day - 1]; ++day)
            assert(view.calendar_counts[day] == (marks[i].days[day - 1] == 'X' ? 1u : 0u));
        if (view.month == 11) {
            app_draw(&view, pixels, HEIGHT, 0, UTC, &today);
            assert(at(90, 160) == 0xd8d8d8 && at(138, 160) != 0xd8d8d8); /* a dot under the 21st, none under the 22nd */
        }
    }
    for (unsigned i = 0; i < sizeof pages / sizeof *pages; ++i) {
        struct app view = { .screen = CAL_AGENDA, .year = pages[i].year, .month = pages[i].month, .calendar_day = pages[i].day };
        calendar_load_view(&view, path);
        assert(view.calendar_agenda_count == (pages[i].line ? 1u : 0u));
        assert(!pages[i].line || !strcmp(view.calendar_agenda[0], pages[i].line));
    }
    assert(unlink(path) == 0);
}

static void wheel(void)
{
    send("w -27", 0);
    assert(app.focus == 0);
    send("w -1", 10);
    assert(app.focus == 1);
    send("w -27", 20);
    send("w 28", 30);
    assert(app.focus == 0);
    send("w 28", 40);
    assert(app.focus == 0); /* Pins at the first row. */

    app_wheel_config(&app, "[IPOD]\nWHEELSENSITIVITY=10\n[Q2POD]\r\nWHEELSENSITIVITY=160\r\n");
    send("w -8", 50);
    assert(app.focus == 0);
    send("w -1", 60);
    assert(app.focus == 1);
    send("w -26", 70); /* 35 units total, exactly four ticks at 160%. */
    assert(app.focus == 4);
    send("w -200", 80);
    assert(app.focus == 5); /* Pins at the last visible row. */

    app_wheel_config(&app, "[Q2POD]\nWHEELSENSITIVITY=1600\n");
    send("w 27", 90);
    send("w 1", 1090); /* Old residual travel expires. */
    assert(app.focus == 5);
    send("w 27", 1100);
    assert(app.focus == 4);
    send("w 200", 1110);
    assert(app.focus == 0);
}

static void worldclock(void)
{
    tap_row(2, 0);
    assert(app.screen == WORLD_CLOCK && app.focus == 0 && app.list_top == 0);
    assert(app.wc_count == 0); /* Fresh installation has no saved cities. */
    theme_is("[IPOD]\nTHEME=1\nLIGHT=1\n", 12);
    app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
    assert(at(2, 26) == 0x007dde && at(2, 57) == 0x007dde && at(2, 58) == 0xffffff);
    tap(187, 42, 0); /* Add Time Zone */
    assert(app.screen == WC_MAP);
    int city = WC_MAP_ORDER[app.wc_map];
    send("k u 218", 0);
    assert(app.screen == WORLD_CLOCK && app.wc_count == 1);
    assert(app.wc_saved[0] == city && app.focus == 0);
    assert(at(2, 26) == 0x007dde && at(2, 77) == 0x007dde && at(2, 78) == 0xffffff);
    tap(50, 42, 0);
    assert(app.screen == WC_DETAIL && app.wc_selected == city);
    back();
    assert(app.screen == WORLD_CLOCK);
    struct app reloaded;
    app_init(&reloaded, app.task_path);
    assert(reloaded.wc_count == 1 && reloaded.wc_saved[0] == city);

    /* Refuse a second save. The first city stays put and Centre can retry the same pick. */
    app.focus = app.wc_count;
    send("k u 218", 0);
    assert(app.screen == WC_MAP);
    app.wc_map = (app.wc_map + 1) % WC_MAP_COUNT;
    int second = WC_MAP_ORDER[app.wc_map];
    assert(second != city);
    const char *saved_path = app.task_path;
    app.task_path = "/nonexistent/tasks.tsv";
    send("k u 218", 0);
    app.task_path = saved_path;
    assert(app.screen == WORLD_CLOCK && app.wc_save_failed);
    assert(app.wc_count == 1 && app.wc_saved[0] == city && app.focus == 1);
    app_init(&reloaded, saved_path);
    assert(reloaded.wc_count == 1 && reloaded.wc_saved[0] == city);
    send("k u 218", 0);
    assert(app.screen == WC_MAP && WC_MAP_ORDER[app.wc_map] == second);
    send("k u 218", 0);
    assert(app.screen == WORLD_CLOCK && !app.wc_save_failed && app.focus == 1);
    app_init(&reloaded, saved_path);
    assert(reloaded.wc_count == 2 && reloaded.wc_saved[0] == city && reloaded.wc_saved[1] == second);
    char path[512];
    snprintf(path, sizeof path, "%s.clocks", app.task_path);
    assert(unlink(path) == 0);
    back();
    assert(app.screen == HOME);
    theme_is("", 12);
}

/* A saved city is its code in tasks.tsv.clocks, so a code is for good: these are version 1.8.0's, and four of tzdata's. */
static void saved_cities(void)
{
    static const struct { const char *code, *name; } known[] = {
        { "LAX", "Los Angeles" }, { "NYC", "New York" }, { "CHI", "Chicago" }, { "DEN", "Denver" }, { "HNL", "Honolulu" },
        { "LON", "London" }, { "PAR", "Paris" }, { "BER", "Berlin" }, { "MOW", "Moscow" }, { "DXB", "Dubai" },
        { "BOM", "Mumbai" }, { "SGN", "Ho Chi Minh City" }, { "SIN", "Singapore" }, { "TYO", "Tokyo" }, { "SYD", "Sydney" },
        { "AKL", "Auckland" }, { "Z00", "Baker Island" }, { "Z01", "Pago Pago" }, { "Z02", "Marquesas" },
        { "Z03", "Gambier Islands" }, { "Z04", "Pitcairn" }, { "Z05", "Phoenix" }, { "Z06", "Guatemala" },
        { "Z07", "Bogota" }, { "Z08", "San Juan" }, { "Z09", "UTC-03:30" }, { "Z10", "Buenos Aires" },
        { "Z11", "South Georgia" }, { "Z12", "Cape Verde" }, { "Z13", "Accra" }, { "Z14", "Lagos" },
        { "Z15", "Johannesburg" }, { "Z16", "Nairobi" }, { "Z17", "Tehran" }, { "Z18", "Muscat" }, { "Z19", "Kabul" },
        { "Z20", "Karachi" }, { "Z21", "Kathmandu" }, { "Z22", "Dhaka" }, { "Z23", "Yangon" }, { "Z24", "Eucla" },
        { "Z25", "Darwin" }, { "Z26", "Brisbane" }, { "Z27", "UTC+10:30" }, { "Z28", "Noumea" }, { "Z29", "Tarawa" },
        { "Z30", "UTC+12:45" }, { "Z31", "Apia" }, { "Z32", "Kiritimati" }, { "America/Argentina/Ushuaia", "Ushuaia" },
        { "America/Port_of_Spain", "Port of Spain" }, { "America/North_Dakota/New_Salem", "New Salem" },
        { "Asia/Ulaanbaatar", "Ulaanbaatar" } };
    enum { KNOWN = sizeof known / sizeof *known };
    char path[512];
    snprintf(path, sizeof path, "%s.clocks", app.task_path);
    FILE *file = fopen(path, "w");
    assert(file);
    for (int i = 0; i < KNOWN; ++i) fprintf(file, "%s\n", known[i].code);
    assert(!fclose(file));
    struct app view;
    app_init(&view, app.task_path);
    assert(view.wc_count == KNOWN && !view.wc_load_failed);
    for (int i = 0; i < KNOWN; ++i) assert(!strcmp(WC_CITIES[view.wc_saved[i]].name, known[i].name));

    /* Every city there is, a full list of 64 at a time: added on the map after 63 others, and all there at the next start. */
    for (int first = 0; first < WC_MAP_COUNT; first += 64) {
        int n = WC_MAP_COUNT - first < 64 ? WC_MAP_COUNT - first : 64;
        assert(!unlink(path));
        app_init(&view, app.task_path);
        for (int i = 0; i < n - 1; ++i) view.wc_saved[view.wc_count++] = WC_MAP_ORDER[first + i];
        view.screen = WC_MAP;
        view.wc_map = first + n - 1;
        app_input(&view, "k u 218", 0, &today);
        assert(view.screen == WORLD_CLOCK && !view.wc_save_failed && view.focus == n - 1);
        struct app next;
        app_init(&next, app.task_path);
        assert(next.wc_count == n && !memcmp(next.wc_saved, view.wc_saved, (size_t)n * sizeof *next.wc_saved));
        assert(next.wc_saved[n - 1] == WC_MAP_ORDER[first + n - 1]);
    }
    assert(!unlink(path));
}

/* T9 keypad key k: 4x4 from (14, 92), 83x46 keys, 5 px apart.
 * 0 ,  1 abc  2 def  3 Del / 4 ghi 5 jkl 6 mno 7 ABC /
 * 8 pqrs 9 tuv 10 wxyz 11 123 / 12 .?! 13 space 14 Done 15 Clear */
static void key(int k, int64_t now)
{
    tap(14 + k % 4 * 88 + 41, 92 + k / 4 * 51 + 23, now);
}

static void t9(void)
{
    tap_row(4, 0); /* To-Do List */
    tap_row(0, 0); /* New Task */
    assert(app.screen == EDIT_TASK && app.focus == 1); /* wheel on abc */
    key(1, 1000);
    key(1, 1500);           /* multi-tap: a -> b */
    assert(!strcmp(app.draft, "b"));
    key(1, 3000);           /* after the 1.2 s pause: a new letter */
    assert(!strcmp(app.draft, "ba"));
    key(2, 3100);           /* another key: a new letter at once */
    key(2, 3200);
    key(2, 3300);
    key(2, 3400);           /* d e f d: wraps round */
    assert(!strcmp(app.draft, "bad"));
    key(3, 3500);           /* Del, and the same key at once: a new letter, not another for the one before */
    key(2, 3600);
    assert(!strcmp(app.draft, "bad"));
    key(7, 5000);           /* ABC */
    key(4, 5100);
    assert(!strcmp(app.draft, "badG"));
    key(11, 6000);          /* 123: each press is a new digit */
    key(4, 6100);
    key(4, 6200);
    assert(!strcmp(app.draft, "badG44"));
    key(13, 7000);          /* space */
    key(3, 7100);           /* Del */
    key(3, 7200);
    assert(!strcmp(app.draft, "badG4"));
    key(15, 8000);          /* Clear */
    assert(!app.draft[0]);
    key(14, 8100);          /* Done on an empty name keeps the editor */
    assert(app.screen == EDIT_TASK);
    back();
    assert(app.screen == TODO);
    back();
}

static void tasks(const char *path)
{
    tap_row(4, 0); /* To-Do List */
    tap_row(0, 0); /* New Task */
    assert(app.screen == EDIT_TASK);
    key(7, 0);  /* ABC */
    key(1, 0);  /* A */
    app.task_path = "/nonexistent/tasks.tsv"; /* not saved: the editor stays, the text with it */
    key(14, 0);
    assert(app.screen == EDIT_TASK && app.save_failed && app.task_count == 0 && !strcmp(app.draft, "A"));
    app.task_path = path;
    key(14, 0); /* Done */
    assert(app.screen == TODO && app.task_count == 1);
    tap_row(0, 0);
    tap(50, 90, 0); /* Mark Done row: y=70..117 */
    app_init(&app, path);
    assert(app.task_count == 1 && app.tasks[0].done && !strcmp(app.tasks[0].text, "A"));

    /* Delete Task asks, with the wheel on Cancel: Return, Cancel and a tap
     * beside the pop-up leave the task, Delete deletes it. */
    tap_row(4, 0);
    tap_row(0, 0);
    tap(50, 140, 0); /* Delete Task row: y=118..165 */
    assert(app.confirm == CONFIRM_DELETE && !app.confirm_act);
    back();
    assert(!app.confirm && app.screen == TASK_ACTIONS && app.task_count == 1);
    send("k u 218", 0);
    assert(app.confirm == CONFIRM_DELETE);
    tap(20, 190, 0);
    assert(app.confirm == CONFIRM_DELETE);
    send("t d 187 160", 0); /* a finger put down on Cancel and let go on Delete picks neither */
    send("t u 187 190", 0);
    assert(app.confirm == CONFIRM_DELETE && app.task_count == 1);
    send("k u 218", 0);
    assert(!app.confirm && app.task_count == 1);
    send("k u 218", 0);
    send("w -28", 0);
    assert(app.confirm_act);
    send("k u 218", 0);
    assert(app.screen == TODO && app.task_count == 0);
    app_init(&app, path);
    assert(app.task_count == 0);

    /* Names hold TASK_LENGTH (140) characters; the 141st is ignored,
     * and the full name survives a save and reload. */
    tap_row(4, 0);
    tap_row(0, 0);
    key(11, 0); /* 123: one "2" per press */
    for (int i = 0; i <= TASK_LENGTH; ++i)
        key(1, 0);
    assert(strlen(app.draft) == TASK_LENGTH);
    key(14, 0); /* Done */
    app_init(&app, path);
    assert(app.task_count == 1 && strlen(app.tasks[0].text) == TASK_LENGTH);
    /* 140 "2"s (9 px each) wrap onto five 299 px lines, so the rows start
     * at y=38+5*24+8=166: Mark Done 166..213, Delete Task 214..261. */
    tap_row(4, 0);
    tap_row(0, 0);
    assert(app.screen == TASK_ACTIONS);
    tap(50, 170, 0);
    assert(app.tasks[0].done);
    tap_row(0, 0);
    tap(50, 238, 0);
    tap(187, 190, 400); /* the pop-up's Delete: y=175..206, once it can have been read */
    app_init(&app, path);
    assert(app.task_count == 0);
}

static int count(uint32_t colour, int x, int y, int w, int h)
{
    int n = 0;
    for (int i = x; i < x + w; ++i)
        for (int j = y; j < y + h; ++j)
            n += at(i, j) == colour;
    return n;
}

/* Bold is Modern's bar title; the address to type on a phone takes the lines it needs. */
static void text(const char *path)
{
    app_init(&app, path);
    app.screen = CAL_SETTINGS;
    memset(app.calendar_url, 'W', 60);
    theme_is("", 12);
    app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
    int regular = count(0xffffff, 100, 4, 175, 22);
    assert(count(0xffffff, 100, 255, 175, 12) > 20);
    theme_is("[IPOD]\nTHEME=2\n", 12);
    app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
    assert(count(0xffffff, 100, 4, 175, 22) > regular * 3 / 2);
    theme_is("", 12);
    app_init(&app, path);
}

/* The prompt as each theme's pop-up draws it: its frame, its title and the chosen row. */
static void prompt(const char *path)
{
    app_init(&app, path);
    app.task_count = 1;
    strcpy(app.tasks[0].text, "A");
    app.screen = TASK_ACTIONS;
    app.confirm = CONFIRM_DELETE;
    theme_is("[IPOD]\nTHEME=1\nLIGHT=1\n", 12);
    app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
    assert(at(187, 110) == 0x5a595a && at(100, 112) == 0xcecbce); /* the line outside, the bar's colour inside */
    assert(at(50, 143) == 0x5a595a && at(300, 150) == 0x007dde && at(300, 180) == 0xffffff);
    assert(at(20, 280) == 0x7f7f7f); /* the page behind at half */
    assert(count(0xffffff, 60, 144, 40, 30) > 20 && !count(0xffffff, 150, 144, 80, 30)); /* left */
    theme_is("[IPOD]\nTHEME=2\nACCENT=4\n", 12);
    app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
    assert(at(187, 105) == 0x3a3a3a && at(187, 106) == 0x3a3a3a && at(187, 107) == 0x1c1c1c);
    assert(at(58, 160) == 0x2a6ad8 && at(55, 160) == 0x1c1c1c && at(316, 160) == 0x2a6ad8 && at(319, 160) == 0x1c1c1c);
    assert(count(0xffffff, 150, 144, 80, 30) > 20 && !count(0xffffff, 60, 144, 60, 30)); /* centred */
    theme_is("", 12);
    app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
    assert(at(187, 106) == 0x4a4a4a && at(187, 107) == 0 && at(20, 280) == 0); /* black at half is black */
    assert(count(0xffffff, 123, 156, 6, 6) >= 12 && !count(0xffffff, 49, 144, 74, 30)); /* the dot */
    assert(count(0xffffff, 59, 109, 257, 32) > 50 && count(0xffffff, 139, 143, 150, 32) > 20 && count(0x8c8c8c, 139, 175, 150, 32) > 20); /* the question, Cancel lit, Delete */
    app_init(&app, path);
}

/* A list longer than the screen keeps the wheel's row in sight, and a drag scrolls it. */
static void scrolling(const char *path)
{
    static const char *const themes[] = {"", "[IPOD]\nTHEME=1\n"};
    for (int t = 0; t < 2; ++t) {
        theme_is(themes[t], 12);
        app_init(&app, path);
        app.task_count = TASK_LIMIT - 1;
        for (int i = 0; i < app.task_count; ++i)
            snprintf(app.tasks[i].text, sizeof app.tasks[i].text, "Task %d", i);
        app.screen = TODO;
        send("w -2800", 0);
        assert(app.focus == TASK_LIMIT - 1 && app.list_top == TASK_LIMIT - (t ? 8 : 5)); /* New Task */
        send("w 2800", 5000);
        assert(app.focus == 0 && app.list_top == 0);
        send("t d 100 300", 5500); /* a finger takes the list as far as the wheel, and back */
        send("t m 100 -2000", 5500);
        assert(app.list_top == TASK_LIMIT - (t ? 8 : 5));
        send("t m 100 300", 5500);
        send("t u 100 300", 5500);
        assert(app.list_top == 0);
        int row_h = t ? 32 : 48;
        send("t d 100 200", 6000);
        send("t m 100 195", 6000); /* too short to be a drag */
        assert(app.list_top == 0);
        char message[40];
        snprintf(message, sizeof message, "t m 100 %d", 200 - 3 * row_h);
        send(message, 6000);
        assert(app.list_top == 3);
        snprintf(message, sizeof message, "t u 100 %d", 200 - 3 * row_h);
        send(message, 6000);
        assert(app.screen == TODO && app.focus == 0); /* a drag opens nothing */
        tap(50, 100, 6000);
        assert(app.screen == TASK_ACTIONS && app.task_index == (t ? 5 : 4));
        back();
        assert(app.screen == TODO && app.focus == app.task_index);
        send("t d 100 100", 7000); /* a tap that slips a little still opens its row */
        send("t m 100 103", 7000);
        send("t u 100 103", 7000);
        assert(app.screen == TASK_ACTIONS);
        back();
        send("t d 100 100", 7000);
        send("t m 100 319", 7000);
        send("t u 100 319", 7000);
        assert(app.list_top == 0);
        /* The last row a list takes: no New Task once it is full. */
        app.task_count = TASK_LIMIT;
        send("w -2800", 8000);
        assert(app.focus == TASK_LIMIT - 1);
        send("k u 218", 8000);
        assert(app.screen == TASK_ACTIONS);
    }
    theme_is("", 12);
    app_init(&app, path);
}

/* World Clock's rows are tall ones: the list moves with the finger by their height. */
static void clock_drag(const char *path)
{
    app_init(&app, path);
    for (int i = 0; i < 12; ++i)
        app.wc_saved[app.wc_count++] = i;
    app.screen = WORLD_CLOCK;
    /* The chosen row, half below the screen now, is drawn there and not over the title. */
    static uint32_t title[WIDTH][30];
    for (int i = 0; i < 4; ++i)
        send("w -28", 0);
    assert(app.focus == 4 && app.list_top == 1);
    app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
    for (int x = 0; x < WIDTH; ++x)
        for (int y = 0; y < 30; ++y) title[x][y] = at(x, y);
    send("t d 100 100", 0);
    send("t m 100 164", 0);
    assert(app.list_top == 0);
    app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
    for (int x = 0; x < WIDTH; ++x)
        for (int y = 0; y < 30; ++y) assert(title[x][y] == at(x, y));
    assert(at(34, 300) == 0x424242); /* between its sign and its text */
    send("t u 100 164", 0);
    send("w 2800", 0);
    assert(!app.focus && !app.list_top);
    send("t d 100 250", 0);
    send("t m 100 187", 0);
    assert(app.list_top == 0);
    send("t m 100 186", 0);
    assert(app.list_top == 1);
    send("t m 100 58", 0);
    assert(app.list_top == 3);
    send("t u 100 58", 0);
    send("t d 100 100", 0);
    send("t m 100 227", 0); /* two rows down but for a pixel */
    assert(app.list_top == 1 && app.list_shift == 1);
    /* It stands where the finger has it, nothing of it is over the title, and it comes to rest at the nearer row. */
    static const struct { int y, top, shift, rest; } moves[] = { { 100, 3, 0, 3 }, { 99, 3, 1, 3 }, { 113, 2, 51, 3 }, { 68, 3, 32, 3 }, { 67, 3, 33, 4 }, { 319, 0, 0, 0 }, { -2000, 9, 0, 9 } };
    for (int t = 0; t < 2; ++t)
        for (unsigned i = 0; i < sizeof moves / sizeof *moves; ++i) {
            theme_is(t ? "[IPOD]\nTHEME=1\n" : "", 12);
            const int bar = t ? 26 : 30; /* the title's */
            app.list_top = 3;
            app.list_shift = 0;
            app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
            for (int x = 0; x < WIDTH; ++x)
                for (int y = 0; y < bar; ++y) title[x][y] = at(x, y);
            char message[40];
            send("t d 100 100", 0);
            send("t m 100 160", 0); /* past the slop, whatever comes next */
            snprintf(message, sizeof message, "t m 100 %d", moves[i].y);
            send(message, 0);
            if (!t) assert(app.list_top == moves[i].top && app.list_shift == moves[i].shift);
            app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
            for (int x = 0; x < WIDTH; ++x)
                for (int y = 0; y < bar; ++y) assert(title[x][y] == at(x, y));
            message[2] = 'u';
            send(message, 0);
            assert(app.screen == WORLD_CLOCK && !app.list_shift && (t || app.list_top == moves[i].rest));
        }
    theme_is("", 12);
    send("t d 100 100", 0);
    send("t m 100 85", 0);
    assert(app.list_shift);
    send("w -28", 0); /* the wheel in the middle of it: whole rows again */
    assert(!app.list_shift);
    /* The tasks' rows are under their title as well. */
    app_init(&app, path);
    app.screen = TODO;
    for (; app.task_count < 12; ++app.task_count) strcpy(app.tasks[app.task_count].text, "Task");
    app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
    for (int x = 0; x < WIDTH; ++x)
        for (int y = 0; y < 30; ++y) title[x][y] = at(x, y);
    app.focus = 2;
    app.list_top = 2;
    app.list_shift = 20;
    app_draw(&app, pixels, HEIGHT, 0, UTC, &today);
    for (int x = 0; x < WIDTH; ++x)
        for (int y = 0; y < 30; ++y) assert(title[x][y] == at(x, y));
    assert(at(100, 32) == 0x424242); /* the rest of the wheel's row begins right there */
    app_init(&app, path);
}

/* The timer's cards: the wheel of numbers above them counts down, the one below up, the card itself
 * takes the wheel. */
static void timer_cards(const char *path)
{
    app_init(&app, path);
    app.screen = COUNTDOWN;
    int64_t set = app.extra.countdown.remaining_ms = 600000;
    tap(187, 158, 0);
    assert(app.timer_edit && app.focus == 1 && app.extra.countdown.remaining_ms == set);
    back();
    assert(app.screen == COUNTDOWN && !app.timer_edit);
    tap(187, 160, 0);
    assert(app.extra.countdown.remaining_ms == set + 60000);
    tap(187, 70, 0);
    assert(app.extra.countdown.remaining_ms == set);
    app_init(&app, path);
}

/* The tools built of cards, opened as from the menu and used by touch. */
static void expanded_utilities(void)
{
    theme_is("",12);
    app_open_tool(&app,POMODORO);
    tap(187,265,1000); /* Start */
    assert(app.extra.pomo.running);
    back();assert(app.screen==HOME);
    app_open_tool(&app,COUNTDOWN);
    tap(280,240,7000);
    assert(app.extra.countdown.running);
    back();assert(app.screen==HOME);

    static const enum screen types[]={CONVERTER,RANDOMIZER,DATE_CALC,ENGINEERING,EVENT_COUNTER,BINARY,CURRENCY,POMODORO,METRONOME};
    for(int i=0;i<9;i++) {
        app_open_tool(&app,types[i]);
        app_draw(&app,pixels,HEIGHT,9000,UTC,&today);
        if(app.screen==CONVERTER) {
            tap(318,193,10000); /* AC */
            tap(57,230,10001); /* 1 */
            tap(231,267,10002); /* decimal */
            tap(144,193,10003); /* 5 */
            assert(!strcmp(app.extra.converter.entry,"1.5"));
        }
        if(app.screen==EVENT_COUNTER) {
            tap(187,265,10000); /* +1 */
            assert(app.extra.counter.values[0]==1 && !extra_save(&app.extra)); /* no word of a failure */
        }
        back();
        assert(app.screen==HOME);
    }
}

static bool gold_near(int cx, int cy, int r)
{
    for (int y = cy - r; y <= cy + r; ++y)
        for (int x = cx - r; x <= cx + r; ++x) {
            uint32_t p = pixels[x * HEIGHT + HEIGHT - 1 - y];
            if ((p >> 16 & 255) > 180 && (p >> 8 & 255) > 120 && (p & 255) < 110)
                return true;
        }
    return false;
}

static void metronome_classic(void)
{
    /* Classic pyramid in classic-light: at rest the rod hangs
     * vertical on the centre line, the face is ivory, the base
     * is dark, and the weight sits on the 120 BPM mark (y=127). */
    theme_is("[IPOD]\nTHEME=1\nLIGHT=1\n", 12);
    app_open_tool(&app, METRONOME);
    assert(app.screen == METRONOME);
    assert(!app.extra.metro.running);
    app_draw(&app, pixels, HEIGHT, 5000, UTC, &today);
    /* The body's sides slant from 31 px beside the middle at y=54 to 56 px at y=180: wood just inside, page just outside. */
    assert(at(146, 120) == 0x87452d && at(228, 120) == 0x87452d && at(138, 120) == 0xffffff && at(236, 120) == 0xffffff);
    assert(!(at(143, 120) & 0xe0e0e0) && !(at(231, 120) & 0xe0e0e0)); /* and a line along each, nearly black: it is smooth */
    /* The page is bare beside the pyramid, which is 124 px wide at its base, and under the two rows of keys. */
    assert(count(0xffffff, 260, 60, 110, 138) == 110 * 138 && count(0xffffff, 0, 292, 375, 28) == 375 * 28);
    /* On its left is the tempo's card, from 14 to 80 and from 100 to 168, and nothing else. */
    assert(count(0xffffff, 5, 60, 110, 40) == 110 * 40 && count(0xffffff, 5, 168, 110, 30) == 110 * 30);
    assert(count(0xffffff, 5, 100, 9, 68) == 9 * 68 && count(0xffffff, 80, 100, 35, 68) == 35 * 68 && count(0xffffff, 14, 100, 66, 68) < 200);
    assert((pixels[187 * HEIGHT + HEIGHT - 1 - 100] & 0xffffff) == 0xb9bec4);
    assert(gold_near(187, 127, 10)); /* weight on the 120 BPM mark */
    uint32_t face = pixels[160 * HEIGHT + HEIGHT - 1 - 100];
    assert((face & 0xffffff) == 0xf4e5c5); /* ivory */
    uint32_t base = pixels[140 * HEIGHT + HEIGHT - 1 - 190];
    assert((base >> 16 & 255) < 80 && (base >> 8 & 255) < 80 && (base & 255) < 80);
    tap(70, 240, 6000); /* Start */
    assert(app.extra.metro.running);
    /* 125 ms into the 500 ms beat: pendulum at the right extreme.
     * Sample the silver shaft below the gold tip, not the tip itself. */
    app_draw(&app, pixels, HEIGHT, 6125, UTC, &today);
    assert((pixels[230 * HEIGHT + HEIGHT - 1 - 95] & 0xffffff) == 0xb9bec4);
    assert(at(220, 132) == 0xe8b93a); /* the weight, 18 by 16 px, leans with the rod: its middle is 65 px up, 24 degrees over */
    assert(!gold_near(137, 80, 5));
    /* 375 ms in: left extreme. */
    app_draw(&app, pixels, HEIGHT, 6375, UTC, &today);
    assert((pixels[144 * HEIGHT + HEIGHT - 1 - 95] & 0xffffff) == 0xb9bec4);
    assert(!gold_near(237, 80, 5));
    tap(70, 240, 7000); /* Stop */
    assert(!app.extra.metro.running);
    back(); /* -> HOME */
    assert(app.screen == HOME);
    theme_is("", 12);
}

static void calculator(void)
{
    tap_row(5, 0); /* Calculator */
    tap(50, 105, 0);  /* 7 */
    tap(300, 105, 0); /* / */
    tap(50, 180, 0);  /* 1 */
    tap(210, 225, 0); /* = */
    assert(!strcmp(app.number, "7"));
    tap(300, 105, 0); /* / */
    tap(50, 225, 0);  /* 0 */
    tap(210, 225, 0); /* = */
    assert(app.error && !strcmp(app.number, "Divide by zero"));
    tap(50, 265, 0);  /* C */
    assert(!app.error && !strcmp(app.number, "0"));
    /* 3 - 5 = -2, and -2 * 0 is zero: it must not be shown as "-0". */
    tap(230, 180, 0); /* 3 */
    tap(300, 180, 0); /* - */
    tap(135, 144, 0); /* 5 */
    tap(230, 225, 0); /* = */
    assert(!strcmp(app.number, "-2"));
    tap(300, 144, 0); /* * */
    tap(50, 225, 0);  /* 0 */
    tap(230, 225, 0); /* = */
    assert(!strcmp(app.number, "0"));
    tap(50, 265, 0);  /* C */
    back();
    back();
    assert(app.quit);
}

static void theme(void)
{
    app.screen=HOME;
    app.focus=0;
    theme_is("[OTHER]\nLIGHT=0\n[IPOD]\r\nTHEME=2\r\nACCENT=4\r\nLIGHT=1\r\n", 12);
    app_draw(&app,pixels,HEIGHT,0,UTC,&today);
    assert(pixels[0]==0xfff4f4f4);
    /* Modern light: the chosen row is the Cobalt bar under its lighter line, the title bar dedede. */
    assert(at(20,42)==0x2a6ad8 && at(20,30)==0x447cdd && at(20,77)==0x2a6ad8 && at(20,78)==0xf4f4f4);
    assert(at(187,0)==0xdedede);
    int edges=0;
    for(int x=0;x<WIDTH;x++) for(int y=0;y<29;y++) { /* 161616 letters on a dedede bar: every mixture of two greys is a grey between them */
        uint32_t p=at(x,y);
        assert(p==(p&255)*0x010101u && (p&255)>=0x16 && (p&255)<=0xde);
        edges+=p!=0xdedede && p!=0x161616;
    }
    assert(edges>20);
    theme_is("[IPOD]\nTHEME=1\nLIGHT=2\n",7);
    app_draw(&app,pixels,HEIGHT,0,UTC,&today);
    assert(pixels[0]==0xffffffff);
    /* Classic Blue: a flat bar and band. */
    assert(at(187,0)==0xcecbce && at(187,25)==0x5a595a);
    assert(at(20,26)==0x007dde && at(20,57)==0x007dde && at(20,58)==0xffffff);
    theme_is("[IPOD]\nLIGHT=2\n",19);
    app_draw(&app,pixels,HEIGHT,0,UTC,&today);
    assert(pixels[0]==0xff000000);
    /* Minimal: a pill 6 px in from each side. */
    assert(at(2,54)==0 && at(20,54)==0x424242 && at(8,32)==0);
    assert(at(372,54)==0 && at(354,54)==0x424242 && at(366,32)==0);
    assert(at(327,98)==0xffffff && at(327,106)==0xffffff && at(319,98)==0 && at(319,106)==0); /* the next row's '>' */
    int left=0, right=0; /* the title's letters stand in the middle of the bar, none too far apart */
    for(int x=0;x<WIDTH;x++) if(count(0,x,0,1,29)<29) { left=left?left:x; right=x; }
    assert(left && abs(left+right-(WIDTH-1))<=3);
    /* The next row's word is in the middle third of it. */
    assert(count(0,38,78,60,16)==60*16 && count(0,38,94,60,16)<60*16 && count(0,38,110,60,16)==60*16);
    /* The card theme reaches the screens. */
    app_theme("", "q2theme 1\naccent #c04a8a\ncolor bg #1e1226\nend\n", NULL, 12);
    app_draw(&app,pixels,HEIGHT,0,UTC,&today);
    assert(pixels[0]==0xff1e1226 && at(20,54)==0xc04a8a);
    theme_is("",12);
}

static void times(void)
{
    static const struct { int hour, min; const char *h12, *h24; } at[] = {
        {0, 5, "12:05 AM", "00:05"}, {9, 30, "9:30 AM", "09:30"}, {12, 0, "12:00 PM", "12:00"}, {23, 59, "11:59 PM", "23:59"},
    };
    char text[16];
    for (int i = 0; i < 4; ++i) {
        theme_is("[SYSSET]\nTIME24H=0\n", 12);
        app_time(text, sizeof text, at[i].hour, at[i].min);
        assert(!strcmp(text, at[i].h12));
        theme_is("", 12);
        app_time(text, sizeof text, at[i].hour, at[i].min);
        assert(!strcmp(text, at[i].h24));
    }
}

static void ringtone_controls(void)
{
    struct app editor;
    app_init(&editor,app.task_path);
    editor.screen=RINGTONE;
    editor.clip_duration=120;
    editor.clip_length=10;
    editor.clip_start=20;
    app_input(&editor,"t d 300 140",100,&today);
    app_input(&editor,"t u 300 140",101,&today);
    assert(editor.clip_length==10 && editor.clip_start>80);
    app_input(&editor,"t d 359 140",102,&today);
    app_input(&editor,"t u 359 140",103,&today);
    assert(editor.clip_start>=0 && editor.clip_start+editor.clip_length<=120);
    assert(editor.clip_length>=5 && editor.clip_length<=30);
    app_input(&editor,"t d 128 220",104,&today);
    app_input(&editor,"t u 128 220",104,&today); /* Start to its last pixel, the length, End */
    assert(editor.clip_focus==1 && editor.clip_edit);
    app_input(&editor,"t d 180 220",104,&today);
    app_input(&editor,"t u 180 220",104,&today);
    assert(editor.clip_focus==0 && editor.clip_edit);
    app_input(&editor,"t d 300 220",104,&today);
    app_input(&editor,"t u 300 220",104,&today);
    assert(editor.clip_focus==2 && editor.clip_edit);
    app_input(&editor,"k u 170",104,&today); /* Return ends the edit, then leaves */
    assert(!editor.clip_edit && !editor.quit);
    app_input(&editor,"t d 70 270",104,&today);
    app_input(&editor,"t u 70 270",104,&today);
    assert(editor.clip_request==1);
    app_input(&editor,"t d 270 270",105,&today);
    app_input(&editor,"t u 270 270",105,&today);
    assert(editor.clip_request==2);
    app_draw(&editor,pixels,HEIGHT,105,UTC,&today);
}

/* Saved events came with a sync. A tool that was opened again does not know when, and must not say that there was none. */
static void agenda_without_a_time(const char *dir)
{
    static uint32_t never[WIDTH * HEIGHT];
    static const char *const saved[] = { NULL, "Q2CAL/1\n2024-02-10\t2024-02-10\tAll day\tDentist\n", "Q2CAL/1\n", "damaged\n", "" };
    char path[160];
    snprintf(path, sizeof path, "%s/agenda", dir);
    struct app view = { .screen = CAL_SETTINGS, .year = 2024, .month = 1 };
    for (int i = 0; i < 5; ++i) {
        if (saved[i]) {
            FILE *file = fopen(path, "w");
            assert(file && fputs(saved[i], file) >= 0 && !fclose(file));
        }
        calendar_load_view(&view, path);
        app_draw(&view, pixels, HEIGHT, 0, UTC, &today);
        strcpy(view.calendar_last, "Last Synced: Never");
        app_draw(&view, never, HEIGHT, 0, UTC, &today);
        view.calendar_last[0] = 0;
        assert(!memcmp(pixels, never, sizeof never) == (i == 0 || i >= 3));
    }
    assert(unlink(path) == 0);
}

int main(void)
{
    char dir[] = "/tmp/q2-utilities-test.XXXXXX";
    assert(mkdtemp(dir));
    char path[128];
    snprintf(path, sizeof path, "%s/tasks.tsv", dir);
    app_init(&app, path);
    theme();
    times();
    wheel();
    stopwatch();
    stopwatch_laps();
    t9();
    calendar();
    calendar_direct_launch();
    agenda_reload(dir);
    agenda_letters(dir);
    agenda_spans(dir);
    worldclock();
    saved_cities();
    tasks(path);
    text(path);
    prompt(path);
    scrolling(path);
    clock_drag(path);
    timer_cards(path);
    expanded_utilities();
    metronome_classic();
    calculator();
    ringtone_controls();
    agenda_without_a_time(dir);
    assert(unlink(path) == 0);
    char counter_path[160];
    snprintf(counter_path,sizeof counter_path,"%s/counters.tsv",dir);
    assert(unlink(counter_path) == 0);
    assert(rmdir(dir) == 0);
    puts("Utilities checks passed");
    return 0;
}
