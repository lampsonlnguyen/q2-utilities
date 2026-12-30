/* SPDX-License-Identifier: GPL-3.0-only
 * The Timer, the Ringtone Editor, World Clock's map and Calendar's settings: what a tap, a key and the wheel do, and
 * the words on the screen. app.c is included, so that everything it draws as text passes through said().
 */
#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char spoken[65536];
static __attribute__((format(printf, 3, 4))) int said(char *out, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(out, size, format, args);
    va_end(args);
    size_t used = strlen(spoken);
    if (used < sizeof spoken - 600) (snprintf)(spoken + used, sizeof spoken - used, "%s\n", out);
    return n;
}
#define snprintf(...) said(__VA_ARGS__)
#include "../src/app.c"
#undef snprintf
#include "../src/calendar_sync.h"

#define DOWN "w -28" /* one row, or one more */
#define UP "w 28"
#define CENTRE_PRESS "k u 218"
#define RETURN_PRESS "k u 170"

static struct app app;
static int64_t now;
static const struct tm today = { .tm_year = 126, .tm_mon = 11, .tm_mday = 21, .tm_hour = 10 };
static time_t utc = 1709208000; /* Thursday 2024-02-29 12:00 */
static uint32_t pixels[WIDTH * HEIGHT + 64];

static void does(const char *message) { app_input(&app, message, now, &today); }
static void touch(char phase, int x, int y)
{
    char message[32];
    sprintf(message, "t %c %d %d", phase, x, y);
    does(message);
}
static void tap(int x, int y) { touch('d', x, y); touch('u', x, y); }
static void draw(void)
{
    spoken[0] = '\n';
    spoken[1] = 0;
    for (int i = 0; i < 64; ++i) pixels[WIDTH * HEIGHT + i] = 0x5a5a5a5a;
    app_draw(&app, pixels, HEIGHT, now, utc, &today);
    for (int i = 0; i < 64; ++i) assert(pixels[WIDTH * HEIGHT + i] == 0x5a5a5a5a);
}
/* This line of text is on the screen, whole. */
static bool shows(const char *text)
{
    char line[256];
    draw();
    sprintf(line, "\n%s\n", text);
    if (strstr(spoken, line)) return true;
    fprintf(stderr, "not shown: %s\nshown:%s", text, spoken);
    return false;
}
static bool hides(const char *text)
{
    char line[256];
    draw();
    sprintf(line, "\n%s\n", text);
    return !strstr(spoken, line);
}
static void open_tool(enum screen screen)
{
    app_init(&app, "build/host/no-such-folder/tasks.tsv");
    app.screen = screen;
    now = 1000;
}

static bool set_to(int hours, int minutes, int seconds)
{
    const CountdownState *t = &app.extra.countdown;
    return t->remaining_ms == t->preset_ms && t->remaining_ms == (hours * 3600 + minutes * 60 + seconds) * 1000;
}
static void check_timer(void)
{
    CountdownState *t = &app.extra.countdown;
    open_tool(COUNTDOWN);
    t->remaining_ms = t->preset_ms = 0;
    for (int i = 0; i < 4; ++i) does(DOWN);
    assert(app.focus == 4);
    does(DOWN);
    does(CENTRE_PRESS);
    assert(app.focus == 4 && !t->running && !app.timer_started); /* 00:00:00 does not start */

    /* The wheel picks hours, minutes or seconds; Centre lets it turn them, each on its own. */
    for (int i = 0; i < 6; ++i) does(UP);
    assert(app.focus == 0);
    does(CENTRE_PRESS);
    does(UP);
    assert(app.timer_edit && set_to(23, 0, 0));
    does(DOWN);
    does(DOWN);
    assert(set_to(1, 0, 0) && app.focus == 0);
    does(CENTRE_PRESS);
    does(DOWN);
    does(CENTRE_PRESS);
    does(UP);
    assert(app.focus == 1 && set_to(1, 59, 0));
    does(DOWN);
    assert(set_to(1, 0, 0)); /* no hour more */
    does(RETURN_PRESS);
    assert(!app.timer_edit && app.screen == COUNTDOWN);

    /* The same with a finger: above, below, a swipe, and a tap on the number itself. */
    tap(300, 60);
    assert(app.focus == 2 && set_to(1, 0, 59));
    tap(300, 170);
    tap(300, 170);
    assert(set_to(1, 0, 1));
    touch('d', 187, 150);
    touch('u', 187, 90);
    assert(app.focus == 1 && set_to(1, 5, 1));
    touch('d', 187, 90);
    touch('u', 187, 126);
    assert(set_to(1, 2, 1));
    touch('d', 187, 90);
    touch('u', 300, 90); /* let go elsewhere */
    assert(set_to(1, 2, 1) && !app.timer_edit);
    tap(70, 110);
    assert(app.focus == 0 && app.timer_edit);
    tap(70, 110);
    assert(!app.timer_edit);
    touch('u', 280, 240); /* a finger that was put down on another screen */
    assert(!t->running);
    assert(shows("Hours") && shows("02") && shows("Seconds") && hides("Paused"));

    /* Ten minutes: five run, a pause of any length, and the rest. */
    t->remaining_ms = t->preset_ms = 600000;
    tap(280, 240);
    assert(t->running && t->due_ms == 601000 && app.focus == 4);
    now = 1999;
    assert(shows("10:00") && shows("Running") && hides("Hours"));
    for (int i = 0; i < 6; ++i) does(UP);
    assert(app.focus == 3); /* the numbers are not to be turned now */
    tap(187, 60);
    assert(t->remaining_ms == 600000 && t->due_ms == 601000);
    touch('d', 95, 240);
    touch('u', 280, 240); /* from Cancel to Pause: neither */
    assert(t->running);
    now = 301000;
    tap(280, 240);
    assert(!t->running && t->remaining_ms == 300000 && shows("05:00") && shows("Paused"));
    now = 900000;
    assert(shows("05:00"));
    does(DOWN);
    does(CENTRE_PRESS);
    assert(t->running && t->due_ms == 1200000);
    now = 1199001;
    assert(shows("00:01") && !app.timer_alarm);
    now = 1200000;
    assert(shows("Time's Up") && shows("00:00") && app.timer_alarm && app.focus == 4);
    now = 1300000;
    does(CENTRE_PRESS);
    assert(!app.timer_alarm && !app.timer_started && !app.focus && set_to(0, 10, 0) && shows("Hours"));

    /* Cancelled while it runs, paused, and after the alarm. */
    for (int when = 0; when < 3; ++when) {
        tap(280, 240);
        now += when == 2 ? 600000 : 1000;
        if (when == 1) tap(280, 240);
        draw();
        assert(app.timer_alarm == (when == 2) && app.timer_started);
        tap(95, 240);
        assert(!t->running && !app.timer_alarm && !app.timer_started && !app.focus && set_to(0, 10, 0));
    }
    /* A second late, it is still over. */
    tap(280, 240);
    now += 700000;
    app.focus = 0;
    assert(shows("Time's Up") && app.focus == 4);
    does(RETURN_PRESS);
    assert(app.screen == HOME);
}
/* Without a saved ringtone it says so, whatever the timer does, in every theme and over nothing else. */
static void check_silent_timer(void)
{
#define SILENT "Silent: No Ringtone Saved"
    static const char *const themes[] = { "[IPOD]\nTHEME=1\n", "[IPOD]\nTHEME=2\n", "[IPOD]\nTHEME=3\n", "" }; /* the usual one last, for the checks after this */
    static const char *const states[] = { "Hours", "Running", "Paused", "Time's Up" };
    static uint32_t before[WIDTH * HEIGHT];
    for (int i = 0; i < 16; ++i) {
        app_theme(themes[i / 4], "", NULL, 12);
        open_tool(COUNTDOWN);
        if (i % 4) tap(280, 240);
        if (i % 4 == 2) tap(280, 240);
        if (i % 4 == 3) now += 300000;
        assert(shows(states[i % 4]) && hides(SILENT));
        memcpy(before, pixels, sizeof before);
        app.timer_silent = true;
        assert(shows(SILENT));
        for (int p = 0; p < WIDTH * HEIGHT; ++p)
            assert(pixels[p] == before[p] || before[p] == (0xff000000u | LOOK.page));
    }
}

static bool clip(int start, int length) { return app.clip_start == start && app.clip_length == length; }
static void clip_at(int start, int length, int duration)
{
    app.clip_start = start;
    app.clip_length = length;
    app.clip_duration = duration;
    app.clip_status = 1;
    app.clip_drag = 0;
    app.clip_edit = false;
}
static void check_clip(void)
{
    open_tool(RINGTONE);
    clip_at(0, 0, 4); /* nothing to edit: only Return works */
    does(DOWN); does(CENTRE_PRESS); tap(280, 270);
    assert(!app.clip_focus && !app.clip_edit && !app.clip_request && !app.quit);
    assert(shows("This song can't be read or is under 5 seconds"));
    clip_at(0, 0, 0);
    app.clip_status = 2; /* until the song is open */
    assert(shows("Preparing audio" GLYPH_ELLIPSIS) && hides("This song can't be read or is under 5 seconds"));
    does(RETURN_PRESS);
    assert(app.quit);
    app.quit = false;

    /* The wheel: from the length over start and end to the two buttons. */
    clip_at(20, 10, 120);
    strcpy(app.clip_title, "one.mp3");
    assert(shows("one.mp3") && shows("2:00") && shows("10 sec") && shows("Start 0:20") && shows("End 0:30") && shows("Playing the preview") && shows("Preview") && shows("Save"));
    does(UP);
    assert(app.clip_focus == 0);
    does(CENTRE_PRESS);
    assert(app.clip_edit);
    does(DOWN);
    assert(clip(21, 10) && !app.clip_status); /* moves it, and what was said no longer holds */
    does(RETURN_PRESS);
    assert(!app.clip_edit && !app.quit);
    does(DOWN);
    does(CENTRE_PRESS);
    does(DOWN);
    assert(app.clip_focus == 1 && clip(22, 9));
    for (int i = 0; i < 9; ++i) does(DOWN);
    assert(clip(26, 5)); /* never under 5 seconds */
    for (int i = 0; i < 40; ++i) does(UP);
    assert(clip(1, 30)); /* never over 30 */
    does(CENTRE_PRESS);
    does(DOWN);
    does(CENTRE_PRESS);
    does(DOWN);
    assert(app.clip_focus == 2 && clip(1, 30));
    for (int i = 0; i < 40; ++i) does(UP);
    assert(clip(1, 5));
    clip_at(100, 10, 120);
    app.clip_edit = true;
    for (int i = 0; i < 40; ++i) does(DOWN);
    assert(clip(100, 20)); /* never past the song */
    does(CENTRE_PRESS);
    does(DOWN);
    does(CENTRE_PRESS);
    assert(app.clip_focus == 3 && app.clip_request == 1);
    for (int i = 0; i < 3; ++i) does(DOWN);
    does(CENTRE_PRESS);
    assert(app.clip_focus == 4 && app.clip_request == 2);
    app.clip_focus = 0;
    app.clip_edit = true;
    for (int i = 0; i < 10; ++i) does(DOWN);
    assert(clip(100, 20));
    for (int i = 0; i < 150; ++i) does(UP);
    assert(clip(0, 20));

    /* A finger on the start, the end, between them, and outside. 335 dots are the 120 seconds, from 20 on. */
    clip_at(20, 10, 120);
    touch('d', 72, 140); touch('m', 50, 140); touch('u', 50, 140);
    assert(clip(10, 20) && app.clip_focus == 1);
    touch('m', 200, 140);
    assert(clip(10, 20));
    clip_at(20, 10, 120);
    touch('d', 101, 140); touch('m', 200, 140);
    assert(clip(20, 30) && app.clip_focus == 2);
    touch('u', 80, 140);
    assert(clip(20, 5));
    clip_at(20, 10, 120);
    touch('d', 86, 140);
    assert(clip(20, 10)); /* does not jump under the finger */
    touch('m', 186, 140); touch('u', 186, 140);
    assert(clip(56, 10));
    touch('d', 300, 140);
    assert(clip(95, 10)); /* its middle there */
    touch('m', 374, 0); touch('u', 374, 0);
    assert(clip(110, 10));
    touch('d', 16, 140); touch('u', 0, 319);
    assert(clip(0, 10));
    touch('d', 300, 84); touch('u', 300, 84); /* above the song's bar */
    assert(clip(0, 10));

    /* A rounded pixel cannot be converted back into an exact second. */
    clip_at(8, 10, 120);
    tap(42, 140);
    assert(clip(8, 10) && app.clip_focus == 1);
    touch('d', 70, 140); touch('m', 70, 145); touch('u', 70, 145);
    assert(clip(8, 10) && app.clip_focus == 2);
    /* Both seconds map to x=30. Hit the upper and lower grips at the same x. */
    clip_at(108, 10, 3600);
    tap(31, 125);
    assert(clip(108, 10) && app.clip_focus == 1);
    tap(31, 165);
    assert(clip(108, 10) && app.clip_focus == 2);
    touch('d', 31, 165); touch('m', 32, 125); touch('u', 32, 125);
    assert(clip(108, 20) && app.clip_focus == 2 && !app.clip_drag);
    clip_at(3590, 10, 3600);
    tap(353, 165);
    assert(clip(3590, 10) && app.clip_focus == 2);

    /* Every message, the waveform, a day-long song and one as short as the clip. */
    app.clip_wave_ready = true;
    for (int i = 0; i < 320; ++i) app.clip_wave[i] = (unsigned char)(i * 7);
    assert(hides("No waveform"));
    /* A loud moment is drawn where a finger chooses it: the 320 values and the part have one scale. */
    for (int loud = 12; loud < 320; ++loud) {
        clip_at(0, 5, 3200);
        memset(app.clip_wave, 0, sizeof app.clip_wave);
        app.clip_wave[loud] = 255;
        draw();
        int x = 30;
        while (x < WIDTH && (pixels[x * HEIGHT + HEIGHT - 1 - 102] & 0xffffff) != LOOK.quiet) ++x; /* only the tall bar is that high */
        assert(fabs(x + 1 - (20 + 335 * (loud + .5) / 320)) <= 4);
    }
    app.clip_wave_ready = false;
    app.clip_status = 0;
    assert(shows("No waveform"));
    app.clip_status = 2;
    assert(shows("Preparing audio" GLYPH_ELLIPSIS));
    app.clip_status = -1; /* the song opened, but not its picture */
    assert(shows("No waveform"));
    strcpy(app.clip_error, "SD card full");
    assert(shows("SD card full"));
    clip_at(86395, 5, 86400);
    assert(shows("1440:00") && shows("End 1440:00"));
    clip_at(0, 5, 5);
    touch('d', 200, 140); touch('m', 374, 140); touch('u', 374, 140);
    assert(clip(0, 5) && shows("0:05"));
}

static const struct wc_city *pinned(void) { return &WC_CITIES[WC_MAP_ORDER[app.wc_map]]; }
static double apart(double a, double b) { double d = fabs(a - b); return d > 180 ? 360 - d : d; }
static void check_map(void)
{
    open_tool(WC_MAP);
    /* A tap on the map pins the nearest city, one on the scale under it the nearest by longitude. */
    tap(28, 105);
    assert(!strcmp(pinned()->name, "Honolulu"));
    for (int x = WC_MAP_X; x < WC_MAP_X + WC_MAP_W; x += 7)
        for (int y = WC_MAP_Y; y < WC_MAP_INFO_Y; y += 11) {
            if (y >= WC_MAP_Y + WC_MAP_H && y < WC_MAP_STRIP_Y) continue;
            bool scale = y >= WC_MAP_STRIP_Y;
            double lon = (x - WC_MAP_X + .5) * 360 / WC_MAP_W - 180, lat = 84 - (y - WC_MAP_Y + .5) * 142.0 / 170, best = 1e9;
            tap(x, y);
            for (int i = 0; i < WC_CITY_COUNT; ++i) {
                double dx = apart(WC_CITIES[i].lon, lon), dy = scale ? 0 : WC_CITIES[i].lat - lat;
                best = fmin(best, dx * dx + dy * dy);
            }
            double dx = apart(pinned()->lon, lon), dy = scale ? 0 : pinned()->lat - lat;
            assert(app.screen == WC_MAP && fabs(dx * dx + dy * dy - best) < 1e-6);
        }
    /* A finger on a city's pin picks that city, or one whose pin is on the same place or the pixel beside it. */
    for (int i = 0; i < WC_CITY_COUNT; ++i) {
        int x = map_px(WC_CITIES[i].lon), y = map_py(WC_CITIES[i].lat);
        if (y >= WC_MAP_Y + WC_MAP_H) continue; /* in Antarctica, south of the map */
        tap(x, y);
        if (abs(map_px(pinned()->lon) - x) > 1 || abs(map_py(pinned()->lat) - y) > 1) {
            fprintf(stderr, "%s's pin picks %s\n", WC_CITIES[i].name, pinned()->name);
            assert(!"another city");
        }
    }
    tap(28, 105);
    int pin = app.wc_map;
    touch('d', 188, 110); touch('u', 188, 210); /* let go in another part */
    touch('d', 188, 210); touch('u', 188, 250);
    touch('d', 188, 250); touch('u', 188, 110);
    touch('u', 188, 110);
    touch('m', 188, 110);
    tap(188, 10);
    tap(2, 110);
    assert(app.wc_map == pin && !app.wc_count && app.screen == WC_MAP);

    /* The wheel goes from west to east, to both ends and no further. */
    for (int i = 0; i < WC_MAP_COUNT + 3; ++i) does(UP);
    assert(app.wc_map == 0);
    for (int i = 1; i < WC_MAP_COUNT; ++i) {
        double before = pinned()->lon;
        does(DOWN);
        assert(app.wc_map == i && pinned()->lon >= before);
    }
    does(DOWN);
    assert(app.wc_map == WC_MAP_COUNT - 1);
    draw();
    does(RETURN_PRESS);
    assert(app.screen == WORLD_CLOCK && !app.wc_count);
}

/* The pin is drawn where a tap picks its city, and the lit hour of the scale is the pin's. */
static uint32_t seen(int x, int y) { return pixels[x * HEIGHT + HEIGHT - 1 - y] & 0xffffff; } /* the screen is mounted on its side */
static void check_map_picture(void)
{
    open_tool(WC_MAP);
    for (int i = 0; i < WC_MAP_COUNT; i += 9) {
        int left = WIDTH, right = 0, top = HEIGHT, bottom = 0, from = WIDTH, to = 0;
        app.wc_map = i;
        const struct wc_city *city = pinned();
        if (city->lat < -52 || city->lat > 78 || fabs(city->lon) > 172) continue; /* a pin at the edge is cut */
        draw();
        for (int y = WC_MAP_Y; y < WC_MAP_Y + WC_MAP_H; ++y)
            for (int x = WC_MAP_X; x < WC_MAP_X + WC_MAP_W; ++x)
                if (seen(x, y) == LOOK.lit) {
                    left = x < left ? x : left; right = x > right ? x : right;
                    top = y < top ? y : top; bottom = y > bottom ? y : bottom;
                }
        for (int x = 0; x < WIDTH; ++x) /* between the map and the scale there is only the lit hour */
            if (seen(x, WC_MAP_Y + WC_MAP_H) != LOOK.page) { from = x < from ? x : from; to = x; }
        int x = (left + right) / 2, y = (top + bottom) / 2;
        assert(right - left == 10 && bottom - top == 10);
        tap(x, y);
        if (apart(pinned()->lon, city->lon) > 2 || fabs(pinned()->lat - city->lat) > 2)
            fprintf(stderr, "%s is drawn at %d, %d, where a tap picks %s\n", city->name, x, y, pinned()->name);
        assert(apart(pinned()->lon, city->lon) <= 2 && fabs(pinned()->lat - city->lat) <= 2);
        assert(x >= from - 1 && x <= to + 1 && to - from <= WC_MAP_W / 24 + 1);
    }
}

static void pin(const char *name)
{
    for (app.wc_map = 0; strcmp(pinned()->name, name); ++app.wc_map) assert(app.wc_map < WC_MAP_COUNT - 1);
    app.wc_selected = WC_MAP_ORDER[app.wc_map];
}
static uint32_t colour_at(int x, int y) { return pixels[x * HEIGHT + HEIGHT - 1 - y] & 0xffffff; }

/* Compare with the same fitted text alone. No part of a translation or warning has to move. */
static void check_headings(void)
{
    static uint32_t plain[WIDTH][30];
    const char *themes[] = { "[IPOD]\nTHEME=1\nLIGHT=1\n", "[IPOD]\nTHEME=2\n", "" };
    for (int t = 0; t < 3; ++t) {
        app_theme(themes[t], "", NULL, 12);
        for (unsigned s = 0; s < sizeof titles / sizeof *titles; ++s) {
            for (int wide = 0; wide < 2; ++wide) {
                const char *title = wide ? "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW" : titles[s];
                fill(pixels, HEIGHT, 0, 0, WIDTH, LOOK.bar_h, LOOK.bar);
                label(pixels, HEIGHT, TITLE, CENTRE, 18, 0, WIDTH - 36, LOOK.bar_h, title, LOOK.ink);
                for (int x = 0; x < WIDTH; ++x)
                    for (int y = 0; y < LOOK.bar_h; ++y) plain[x][y] = colour_at(x, y);
                fill(pixels, HEIGHT, 0, 0, WIDTH, LOOK.bar_h, LOOK.bar);
                heading(pixels, HEIGHT, s, title);
                int changed = 0;
                for (int x = 0; x < WIDTH; ++x)
                    for (int y = 0; y < LOOK.bar_h; ++y) {
                        if (colour_at(x, y) == plain[x][y]) continue;
                        assert(x >= 14 && x < 30 && plain[x][y] == LOOK.bar);
                        ++changed;
                    }
                assert(!!changed == (!wide && s != HOME));
            }
        }
    }
}
/* The land on the map is where it is on Earth: the bays are sea, and what is between them is not. */
static void check_land(void)
{
    static const struct { int lon, lat; bool land; } places[] = {
        {-100, 45, true}, {-93, 25, false}, {-60, -10, true}, {-35, 10, false}, {20, 10, true}, {2, -2, false}, {47, 24, true},
        {65, 14, false}, {78, 20, true}, {88, 14, false}, {101, 25, true}, {100, 63, true}, {134, -25, true}, {130, -38, false}, {-40, 72, true}, {80, -25, false},
    };
    open_tool(WC_MAP);
    draw();
    for (unsigned i = 0; i < sizeof places / sizeof *places; ++i)
        if ((colour_at(map_px(places[i].lon), map_py(places[i].lat)) != LOOK.page) != places[i].land) {
            fprintf(stderr, "%d, %d: %06x\n", places[i].lon, places[i].lat, colour_at(map_px(places[i].lon), map_py(places[i].lat)));
            assert(!"land or sea");
        }
}
/* While a key's letters can still be changed they stand above the keyboard, the one in the text lit. */
static void check_letters(void)
{
    static const int keys[] = { T9_COMMA, T9_ABC, T9_DEF, T9_GHI, T9_JKL, T9_MNO, T9_PQRS, T9_TUV, T9_WXYZ, T9_STOPS };
    open_tool(EDIT_TASK);
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; ++i) {
        int x = KB_X + keys[i] % 4 * (KB_W + KB_GAP_X) + KB_W / 2, y = KB_Y + keys[i] / 4 * (KB_H + KB_GAP_Y) + KB_H / 2;
        tap(x, y);
        draw();
        assert(colour_at(36, 68) == LOOK.lit && colour_at(62, 68) != LOOK.lit);
        tap(x, y);
        draw();
        assert(colour_at(36, 68) != LOOK.lit && colour_at(62, 68) == LOOK.lit);
        now += T9_REPEAT_MS + 1;
        draw();
        assert(colour_at(36, 68) == LOOK.page && colour_at(62, 68) == LOOK.page);
    }
}
/* The same moment around the world, worked out by hand; it is Los Angeles' winter, then its summer. */
static void check_times(void)
{
    static const struct { const char *city; time_t at; const char *time, *half_day, *date, *zone, *apart; } known[] = {
        { "Los Angeles", 1709208000, "4:00:00", "AM", "Thursday, 29 February 2024", "UTC-8" DOT "Standard Time" DOT "Night", "Same time as Los Angeles" },
        { "Mumbai", 1709208000, "5:30:00", "PM", "Thursday, 29 February 2024", "UTC+5:30" DOT "Standard Time" DOT "Day", "13h 30m ahead of Los Angeles" },
        { "Honolulu", 1709208000, "2:00:00", "AM", "Thursday, 29 February 2024", "UTC-10" DOT "Standard Time" DOT "Night", "2h behind Los Angeles" },
        { "Honolulu", 1721044800, "2:00:00", "AM", "Monday, 15 July 2024", "UTC-10" DOT "Standard Time" DOT "Night", "3h behind Los Angeles" },
        { "Los Angeles", 1721044800, "5:00:00", "AM", "Monday, 15 July 2024", "UTC-7" DOT "Daylight Saving" DOT "Night", "Same time as Los Angeles" },
        { "Mumbai", 1709231400, "12:00:00", "AM", "Friday, 1 March 2024", "UTC+5:30" DOT "Standard Time" DOT "Night", "13h 30m ahead of Los Angeles" },
        { "Mumbai", 1709188200, "12:00:00", "PM", "Thursday, 29 February 2024", "UTC+5:30" DOT "Standard Time" DOT "Day", "13h 30m ahead of Los Angeles" },
    };
    for (unsigned i = 0; i < sizeof known / sizeof *known; ++i) {
        open_tool(WC_DETAIL);
        utc = known[i].at;
        pin(known[i].city);
        app_theme("[SYSSET]\nTIME24H=0\n", "", NULL, 12);
        assert(shows(known[i].city) && shows(known[i].time) && shows(known[i].half_day) && shows(known[i].date));
        assert(shows(known[i].zone) && shows(known[i].apart));
        app.screen = WC_MAP;
        draw();
        assert(strstr(spoken, known[i].apart)); /* after the date, on one line */
        app_theme("[SYSSET]\nTIME24H=1\n", "", NULL, 12);
        app.screen = WC_DETAIL;
        char clock[16];
        int hour = atoi(known[i].time) % 12 + (*known[i].half_day == 'P' ? 12 : 0);
        sprintf(clock, "%02d%s", hour, strchr(known[i].time, ':'));
        assert(shows(clock) && hides("AM") && hides("PM"));
    }
    does(DOWN); /* one row, and it is chosen */
    tap(180, 200);
    assert(app.screen == WC_DETAIL && !app.focus);
    app.wc_count = 2;
    app.wc_saved[0] = app.wc_selected == 0;
    app.wc_saved[1] = app.wc_selected;
    does(RETURN_PRESS);
    assert(app.screen == WORLD_CLOCK && app.focus == 1); /* on the city just seen */
    utc = 1709208000;
}

/* The list's rows on New Year's Eve, at a month's end and on a leap day, worked out by hand. Beside a mark the weekday
 * is shown only where there is room for it. */
/* A pixel of the sign before a row's text, from the sign's middle. */
static uint32_t sign(int code, int right, int down)
{
    struct layout layout;
    make_layout(&app, &layout);
    for (int i = 0; i < layout.count; ++i)
        if (layout.items[i].code == code)
            return colour_at(23 + right, layout.items[i].y + (app.screen == TODO ? layout.items[i].h / 2 : 4 + 16) + down);
    assert(!"on the page");
    return 0;
}
/* Whether a task has the tick; the others have an open circle. */
static bool ticked(int code)
{
    draw();
    const uint32_t inside = sign(code, -2, -3), back = app.focus == code ? LOOK.row : LOOK.page;
    assert(inside == back || inside == (app.focus == code ? LOOK.row_ink : LOOK.lit));
    assert(sign(code, -7, 0) != back);
    return inside != back;
}
static void check_rows(void)
{
    static const struct { const char *city; time_t at; int year, month, day; const char *time, *date, *zone, *mark; } known[] = {
        { "Mumbai", 1798763400, 2026, 12, 31, "06:00", "1 Jan", "UTC+5:30", "+1 Day" }, /* New Year's Eve in New York, 19:30 */
        { "Karachi", 1798763400, 2026, 12, 31, "05:30", "1 Jan", "UTC+5", "+1 Day" },
        { "Denver", 1798763400, 2026, 12, 31, "17:30", "Thu 31 Dec", "UTC-7", NULL },
        { "Chicago", 1798763400, 2027, 1, 1, "18:30", "31 Dec", "UTC-6", "-1 Day" }, /* the same moment, seen from Tokyo */
        { "Tokyo", 1798763400, 2027, 1, 1, "09:30", "Fri 1 Jan", "UTC+9", NULL },
        { "Tokyo", 1801450800, 2027, 1, 31, "12:00", "Mon 1 Feb", "UTC+9", "+1 Day" },
        { "Tokyo", 1835483400, 2028, 2, 29, "09:30", "1 Mar", "UTC+9", "+1 Day" },
        { "Sydney", 1797946200, 2026, 12, 22, "00:30", "23 Dec", "UTC+11 DST", "+1 Day" }, /* the longest kind of row */
        { "Los Angeles", 1779859800, 2026, 5, 27, "22:30", "26 May", "UTC-7 DST", "-1 Day" },
        { "Los Angeles", 1835483400, 2028, 2, 29, "16:30", "Tue 29 Feb", "UTC-8", NULL },
    };
    for (unsigned i = 0; i < sizeof known / sizeof *known; ++i) {
        const struct tm home = { .tm_year = known[i].year - 1900, .tm_mon = known[i].month - 1, .tm_mday = known[i].day };
        open_tool(WORLD_CLOCK);
        pin(known[i].city);
        app.wc_saved[app.wc_count++] = app.wc_selected;
        spoken[0] = 0;
        app_draw(&app, pixels, HEIGHT, now, known[i].at, &home);
        assert(strstr(spoken, known[i].time));
        const char *row = NULL;
        for (char *text = strtok(spoken, "\n"); text; text = strtok(NULL, "\n"))
            if (strstr(text, "UTC")) row = text; /* the last one is cut to the room there is, as on the screen */
        assert(row && strstr(row, known[i].date) && strstr(row, known[i].zone));
        assert(known[i].mark ? strstr(row, known[i].mark) != NULL : !strstr(row, "1 Day"));
        /* The sun from six to six, else the moon, which is open to the upper right. */
        const int hour = atoi(known[i].time);
        assert(sign(0, 0, 0) == (hour >= 6 && hour < 18 ? LOOK.row_ink : LOOK.row));
        assert(sign(0, -5, 2) == (hour >= 6 && hour < 18 ? LOOK.row : LOOK.row_quiet));
    }
}

/* The title says this too, wherever the list is and whatever its rows say. */
static bool titled(const char *title, const char *state)
{
    char both[128];
    sprintf(both, "%s" DOT "%s\n%s" DOT "%s", title, state, title, state); /* put together, then drawn */
    return shows(both) && hides(state);
}
/* A city can be taken off the list, after a question, and one that cannot be taken off the card stays. */
static void check_remove(void)
{
    assert(!system("rm -rf build/host/remove && mkdir -p build/host/remove"));
    app_theme("[IPOD]\nTHEME=2\n", "", NULL, 12); /* its pop-up's words are drawn whole */
    app_init(&app, "build/host/remove/tasks.tsv");
    for (; app.wc_count < 64; ++app.wc_count) app.wc_saved[app.wc_count] = WC_MAP_ORDER[app.wc_count];
    static const int rows[] = { 1, 0, 61 };
    for (int i = 0; i < 3; ++i) {
        int city = app.wc_saved[rows[i]], after = rows[i] + 1 < app.wc_count ? app.wc_saved[rows[i] + 1] : -1;
        list_open(&app, WORLD_CLOCK, rows[i]);
        does(CENTRE_PRESS);
        assert(app.screen == WC_DETAIL && app.wc_selected == city && shows("Remove Saved City"));
        tap(180, LOOK.list_end - 10);
        assert(app.confirm == CONFIRM_CITY && !app.confirm_act && shows("Remove Saved City?") && shows("Cancel") && shows("Delete"));
        does(CENTRE_PRESS); /* Cancel */
        assert(app.screen == WC_DETAIL && !app.confirm && app.wc_count == 64 - i);
        does(CENTRE_PRESS); does(DOWN); does(CENTRE_PRESS);
        assert(app.screen == WORLD_CLOCK && app.wc_count == 63 - i && app.focus == rows[i] && !app.wc_save_failed);
        assert(after < 0 || app.wc_saved[rows[i]] == after);
        for (int k = 0; k < app.wc_count; ++k) assert(app.wc_saved[k] != city);
        int left[64];
        memcpy(left, app.wc_saved, sizeof left);
        app_init(&app, "build/host/remove/tasks.tsv");
        assert(app.wc_count == 63 - i && !memcmp(left, app.wc_saved, (size_t)app.wc_count * sizeof *left));
    }
    int left[64];
    memcpy(left, app.wc_saved, sizeof left);
    app.task_path = "build/host/no-such-folder/tasks.tsv";
    list_open(&app, WORLD_CLOCK, 5);
    does(CENTRE_PRESS); does(CENTRE_PRESS); does(DOWN); does(CENTRE_PRESS);
    assert(app.screen == WORLD_CLOCK && app.wc_count == 61 && app.focus == 5 && app.wc_save_failed && !memcmp(left, app.wc_saved, 61 * sizeof *left));
    assert(titled("World Clock", "Not Saved"));
    does(DOWN); does(CENTRE_PRESS); does(RETURN_PRESS); /* only another city looked at */
    assert(app.screen == WORLD_CLOCK && app.focus == 6 && shows("World Clock"));
    app_theme("", "", NULL, 12);
}

/* This row says this, and no other does. */
static bool only(const char *state, const char *row)
{
    char both[64];
    sprintf(both, "%s\n%s", state, row);
    return shows(both) && !strstr(strstr(spoken, state) + 1, state);
}
/* Cities, counters and tasks that could not be read, here links to themselves, are not shown as if there were none. */
static void check_unread(void)
{
    open_tool(WORLD_CLOCK);
    assert(hides("Not Loaded"));
    open_tool(EVENT_COUNTER);
    assert(shows("Counter A\nCounter A") && hides("Not Loaded")); /* put together, then drawn */
    assert(!system("mkdir -p build/host/unread && cd build/host/unread && ln -sfn tasks.tsv.clocks tasks.tsv.clocks && ln -sfn counters.tsv counters.tsv"));
    app_init(&app, "build/host/unread/tasks.tsv");
    app.screen = WORLD_CLOCK;
    assert(titled("World Clock", "Not Loaded"));
    typed_read(&app, (char[]){ "TYO\n" });
    assert(app.screen == WORLD_CLOCK); /* where it says so, not on the map that was left */
    does(CENTRE_PRESS); does(CENTRE_PRESS); /* the map, and its city */
    assert(titled("World Clock", "Not Saved"));
    app_open_tool(&app, EVENT_COUNTER);
    assert(shows("Not Loaded"));
    does(CENTRE_PRESS);
    assert(app.extra.counter.values[0] == 1 && extra_save(&app.extra)); /* and then the page is drawn again */
    does("w 0");
    assert(shows("Not Saved") && hides("Not Loaded"));

    open_tool(TODO);
    assert(shows("New Task") && shows("To-Do List"));
    assert(!system("ln -sfn tasks.tsv build/host/unread/tasks.tsv"));
    app_init(&app, "build/host/unread/tasks.tsv");
    app.screen = TODO;
    for (int i = 0; i < TASK_LIMIT; ++i) sprintf(app.tasks[i].text, "Task %d", i);
    for (int count = 0; count <= TASK_LIMIT; count += TASK_LIMIT / 2) /* none could be read, or a part */
        for (int row = 0; row <= count; row += TASK_LIMIT / 2) {
            app.task_count = count;
            list_open(&app, TODO, row);
            assert(titled("To-Do List", "Not Loaded"));
        }
    does(CENTRE_PRESS);
    assert(app.screen == TASK_ACTIONS && shows("Task")); /* a title of its own */
    does(CENTRE_PRESS); /* Mark Complete */
    assert(app.screen == TODO && only("Not Saved", "Task 31") && titled("To-Do List", "Not Loaded"));
}

/* A change to a task that the card refuses: its own row says so, as New Task can be far below or, with 32 tasks, not there. */
static void check_refused(void)
{
    static const int counts[] = { 3, 10, TASK_LIMIT };
    for (int k = 0; k < 3; ++k)
        for (int act = 0; act < 2; ++act) { /* Mark Open, Delete */
            int count = counts[k];
            open_tool(TODO);
            for (int i = 0; i < count; ++i) sprintf(app.tasks[i].text, "Task %d", i);
            app.task_count = count;
            app.tasks[1].done = true;
            list_open(&app, TODO, 1);
            assert(ticked(1) && !ticked(2) && hides("Not Saved") && hides("New Task") == !!k);
            if (!k) assert(sign(count, 0, 0) == LOOK.ink && sign(count, -4, 0) == LOOK.ink && sign(count, 0, 4) == LOOK.ink && sign(count, -4, 4) == LOOK.page); /* a plus */
            does(CENTRE_PRESS);
            if (act) { does(DOWN); does(CENTRE_PRESS); does(DOWN); }
            does(CENTRE_PRESS);
            assert(app.screen == TODO && app.task_count == count && app.tasks[1].done && ticked(1) && only("Not Saved", "Task 1"));
            int plain = 0; /* it is no part of what is done: in full ink */
            for (int x = 230; x < 312; ++x)
                for (int y = LOOK.bar_h; y < HEIGHT; ++y) plain += colour_at(x, y) == LOOK.row_ink;
            assert(plain > 20);
            /* It is about the last change: not about a task that is only looked at. */
            does(DOWN); does(CENTRE_PRESS);
            assert(app.screen == TASK_ACTIONS && app.task_index == 2);
            does(RETURN_PRESS);
            assert(app.screen == TODO && app.focus == 2 && hides("Not Saved") && ticked(1));
            const int row = LOOK.bar_h + (1 - app.list_top) * LOOK.row_h;
            int full = 0, soft = 0; /* what is done steps back */
            for (int x = LOOK.text_x; x < 200; ++x)
                for (int y = row; y < row + LOOK.row_h; ++y) { full += colour_at(x, y) == LOOK.ink; soft += colour_at(x, y) == LOOK.second; }
            assert(!full && soft > 20);
        }
    /* A new one: on the keypad and, when that is left, beside New Task. */
    open_tool(TODO);
    strcpy(app.tasks[app.task_count++].text, "Task 0");
    list_open(&app, TODO, 1);
    does(CENTRE_PRESS);
    strcpy(app.draft, "Milk");
    app.focus = T9_DONE;
    does(CENTRE_PRESS);
    assert(app.screen == EDIT_TASK && shows("Not Saved"));
    does(RETURN_PRESS);
    assert(app.screen == TODO && app.focus == 1 && only("Not Saved", "New Task"));
}

/* With 64 cities the list is full. It says that the next one is not kept, and Add Time Zone finds it again on the map. */
static void check_full(void)
{
    assert(!system("rm -rf build/host/full && mkdir -p build/host/full"));
    app_init(&app, "build/host/full/tasks.tsv");
    for (; app.wc_count < 63; ++app.wc_count) app.wc_saved[app.wc_count] = WC_MAP_ORDER[app.wc_count];
    static const int picks[] = { 63, 5, 64 }; /* the last there is room for, one that is there, one too many */
    for (int i = 0; i < 3; ++i) {
        app.screen = WC_MAP;
        app.wc_map = picks[i];
        does(CENTRE_PRESS);
        assert(app.screen == WORLD_CLOCK && app.wc_count == 64 && app.focus == picks[i]);
        assert(app.wc_save_failed == (i == 2) && (i < 2 || titled("World Clock", "Not Saved")));
    }
    does(CENTRE_PRESS);
    assert(app.screen == WC_MAP && app.wc_map == 64);
    app.wc_map = 5;
    does(CENTRE_PRESS);
    assert(app.screen == WORLD_CLOCK && app.focus == 5 && shows("World Clock")); /* that one is on the list */
    app_init(&app, "build/host/full/tasks.tsv");
    assert(app.wc_count == 64 && app.wc_saved[63] == WC_MAP_ORDER[63]);
}

static void press(int code)
{
    struct layout layout;
    make_layout(&app, &layout);
    for (int i = 0; i < layout.count; ++i)
        if (layout.items[i].code == code) {
            tap(layout.items[i].x + layout.items[i].w / 2, layout.items[i].y + layout.items[i].h / 2);
            return;
        }
    assert(!"no such button");
}

/* Add Time Zone opens the map on the city the list was on: the only one of a list just opened, then one just added. */
static void check_add_zone(void)
{
    for (int tapped = 0; tapped < 2; ++tapped) {
        assert(!system("rm -rf build/host/zones && mkdir -p build/host/zones"));
        app_init(&app, "build/host/zones/tasks.tsv");
        app_open_tool(&app, WORLD_CLOCK);
        does(CENTRE_PRESS);
        while (strcmp(pinned()->name, "Tokyo")) does(DOWN);
        does(CENTRE_PRESS);
        app_init(&app, "build/host/zones/tasks.tsv"); /* closed, and opened again */
        app_open_tool(&app, WORLD_CLOCK);
        assert(app.wc_count == 1 && !app.focus);
        if (tapped) press(1);
        else { does(DOWN); does(CENTRE_PRESS); }
        assert(app.screen == WC_MAP && !strcmp(pinned()->name, "Tokyo"));
        while (strcmp(pinned()->name, "Auckland")) does(DOWN);
        does(CENTRE_PRESS);
        assert(app.wc_count == 2 && app.focus == 1);
        if (tapped) press(2);
        else { does(DOWN); does(CENTRE_PRESS); }
        assert(app.screen == WC_MAP && !strcmp(pinned()->name, "Auckland"));
    }
}
static void check_calendar(void)
{
    open_tool(CAL_SETTINGS);
    press(1);
    assert(app.calendar_request == 1);
    press(3);
    assert(app.calendar_request == 3);
    app.calendar_request = 0;
    /* Disconnecting asks first, with Cancel chosen. */
    press(5);
    assert(app.confirm == CONFIRM_DISCONNECT && !app.confirm_act && !app.calendar_request);
    does(CENTRE_PRESS);
    assert(!app.confirm && !app.calendar_request);
    press(5);
    does(DOWN);
    draw();
    does(RETURN_PRESS);
    assert(!app.confirm && !app.calendar_request && app.screen == CAL_SETTINGS);
    press(5);
    does(DOWN);
    does(CENTRE_PRESS);
    assert(!app.confirm && app.calendar_request == 5);
    app.calendar_request = 0;
    app.focus = 1;
    does(CENTRE_PRESS);
    assert(app.calendar_request == 3);
    does(RETURN_PRESS);
    assert(app.screen == CALENDAR);

    /* A day without events, and one with more than a page. */
    app.screen = CAL_AGENDA;
    app.year = 2026;
    app.month = 11;
    app.calendar_day = 21;
    assert(shows("No Events") && shows("December 21"));
    app.calendar_agenda_count = 7;
    for (int i = 0; i < 6; ++i) sprintf(app.calendar_agenda[i], "Event %d", i + 1);
    assert(shows("Event 1") && shows("Event 6") && shows("Next") && hides("Previous") && hides("No Events"));
    press(1);
    assert(app.calendar_page == 1 && shows("Previous") && hides("Next"));
    press(-1);
    assert(app.calendar_page == 0);
    does(RETURN_PRESS);
    assert(app.screen == CALENDAR);
}

/* The address as it is drawn. Calendar tries how many letters a line has room for; the last try is drawn, so it is said twice. */
static int address_lines(char *out)
{
    static char copy[sizeof spoken];
    char *rest = copy, *before = copy;
    int lines = 0;
    draw();
    strcpy(copy, spoken);
    out[0] = 0;
    for (char *text; (text = strsep(&rest, "\n")); before = text)
        if (*text && !strcmp(text, before) && strstr(app.calendar_url, text)) {
            strcat(out, text);
            assert(text_width(SMALL, text) <= WIDTH - 2 * 18);
            ++lines;
        }
    return lines;
}
/* What Google Calendar's settings say while the Q2 is connected with a phone, and the agenda's further pages. */
static void check_calendar_steps(void)
{
    static const struct { enum calendar_sync_result now; const char *says; } steps[] = {
        { CAL_SYNC_IDLE, "Not Connected" }, { CAL_SYNC_BUSY, "Working" GLYPH_ELLIPSIS }, { CAL_SYNC_PENDING, "Authorize on Your Phone" },
        { CAL_SYNC_CONNECTED, "Connected" }, { CAL_SYNC_OK, "Synced" }, { CAL_SYNC_AUTH, "Not Connected" }, { CAL_SYNC_ERROR, "Unavailable" } };
    const int count = sizeof steps / sizeof *steps;
    open_tool(CAL_SETTINGS);
    assert(shows("Last Synced: Never"));
    for (int i = 0; i < count; ++i) {
        app.calendar_status = steps[i].now;
        assert(shows(steps[i].says));
        app.calendar_connected = true; /* nothing asks to connect what is connected */
        assert(hides("Connect Google Calendar"));
        app.calendar_connected = false;
        assert(shows("Connect Google Calendar"));
        for (int k = 0; k < count; ++k) assert(k == 1 || !strcmp(steps[k].says, steps[i].says) || hides(steps[k].says)); /* "Working" is always got ready */
    }

    /* The address is typed on a phone, so every letter of it is there, however long the helper's name is. */
    static const struct { const char *address; int lines; } typed[] = {
        { "https://q2.example/authorize?code=AbCdEfGhIjKl", 1 },
        { "https://q2-calendar-helper-123456789012.europe-west1.run.app/authorize?code=WmWm-_MwIl1i", 2 },
        { "https://my-own-q2-calendar-helper-with-quite-a-long-name-123456789012.northamerica-northeast1.run.app/authorize?code=MWMWMWMWMWMW", 3 } };
    app.calendar_status = CAL_SYNC_PENDING;
    for (int i = 0; i < 3; ++i) {
        char seen[sizeof app.calendar_url];
        strcpy(app.calendar_url, typed[i].address);
        int lines = address_lines(seen);
        if (lines != typed[i].lines || strcmp(seen, typed[i].address)) fprintf(stderr, "%d lines: %s\n", lines, seen);
        assert(lines == typed[i].lines && !strcmp(seen, typed[i].address));
    }

    /* 20 events: Centre alone goes to the last page and all the way back, as the wheel stays on the button just used. */
    open_tool(CAL_AGENDA);
    app.calendar_day = 21;
    app.calendar_agenda_count = 20;
    for (int i = 0; i < 6; ++i) strcpy(app.calendar_agenda[i], "Event");
    static const int pages[] = { 1, 2, 3, 2, 1, 0, 1 };
    for (unsigned i = 0; i < sizeof pages / sizeof *pages; ++i) {
        does(CENTRE_PRESS);
        assert(app.calendar_page == pages[i]);
        assert(pages[i] ? shows("Previous") : hides("Previous"));
        assert(pages[i] < 3 ? shows("Next") : hides("Next"));
    }
}

/* The tools built of cards: Centre gives a card the wheel and takes it back, tabs change what is asked. */
static void turn(int steps)
{
    for (int i = 0; i < (steps < 0 ? -steps : steps); ++i) { now += 400; does(steps > 0 ? DOWN : UP); }
}
static void tap_at(int x, int y)
{
    char message[32];
    sprintf(message, "t d %d %d", x, y); does(message);
    sprintf(message, "t u %d %d", x, y); does(message);
}
static void check_cards(void)
{
    ExtraTools *t = &app.extra;
    /* Pomodoro opens on Start; the break's card is two before it. */
    app_open_tool(&app, POMODORO);
    assert(shows("Focus") && shows("25:00") && shows("Start"));
    turn(-2);
    does(CENTRE_PRESS);
    assert(app.tool_edit);
    turn(3);
    assert(t->pomo.break_minutes == 8 && t->pomo.work_minutes == 25);
    does(RETURN_PRESS);
    assert(!app.tool_edit && app.screen == POMODORO); /* the card first, then the tool */
    turn(2);
    does(CENTRE_PRESS);
    now += 7 * 60000 + 18000;
    assert(t->pomo.running && shows("17:42") && shows("Pause"));
    does(CENTRE_PRESS);
    assert(!t->pomo.running && shows("Paused") && shows("Resume"));
    turn(1);
    does(CENTRE_PRESS); /* Skip */
    assert(t->pomo.phase == 1 && shows("Break") && shows("08:00") && shows("Start"));
    does(RETURN_PRESS);
    assert(app.screen == HOME);

    /* Metronome opens on Start; the card before it is the tempo, which the wheel turns without a new bar. */
    app_open_tool(&app, METRONOME);
    assert(shows("120") && shows("BPM") && shows("Beat 1 of 4") && shows("Start"));
    does(CENTRE_PRESS);
    now += 1250;
    assert(t->metro.running && shows("Stop") && shows("Beat 3 of 4"));
    does(UP);
    does(CENTRE_PRESS);
    assert(app.tool_edit);
    for (int i = 0; i < 4; ++i) does(DOWN);
    assert(t->metro.bpm == 124 && t->metro.running && shows("124") && shows("Beat 3 of 4"));
    turn(-4);
    assert(t->metro.bpm == 120);
    for (int i = 0; i < 20; ++i) { now += 20; does(DOWN); } /* fast */
    assert(t->metro.bpm > 150);
    does(RETURN_PRESS);
    assert(!app.tool_edit && app.screen == METRONOME);
    t->metro.bpm = 100;
    does("t d 47 150"); does("t u 47 110");
    assert(t->metro.bpm == 100 + 40 / TOUCH_SLOP && !app.tool_edit);
    /* Under the four others the tempo's buttons, from the most down to the most up. */
    t->metro.bpm = 100;
    static const int by[] = { -10, -1, 1, 10 };
    for (int i = 0, bpm = 100; i < 4; ++i) {
        tap_at(62 + i * 84, 274);
        assert(t->metro.bpm == (bpm += by[i]));
    }
    tap_at(62, 238);
    assert(!t->metro.running && shows("Start"));
    tap_at(146, 238);
    assert(t->metro.beats_per_bar == 6 && shows("Beat 1 of 6"));
    tap_at(314, 238);
    assert(t->metro.muted && shows("Beat 1 of 6   Muted") && shows("Unmute"));
    does(RETURN_PRESS);
    assert(app.screen == HOME);

    static const enum screen pads[] = { CALCULATOR, CONVERTER, CURRENCY, BINARY }; /* all clear with the same key */
    for (int i = 0; i < 4; ++i) {
        open_tool(pads[i]);
        assert(shows("AC"));
    }
    open_tool(HOME);

    app_open_tool(&app, RANDOMIZER);
    does(CENTRE_PRESS);
    assert(t->random.before_count == 1 && shows("Generate"));
    tap_at(320, 140); /* To */
    assert(app.tool_edit);
    turn(5);
    assert(t->random.hi == 105);
    for (int i = 0; i < 60; ++i) { now += 20; does(DOWN); } /* fast */
    assert(t->random.hi > 1000);
    tap_at(187, 50); /* Dice */
    assert(t->random.kind == RANDOM_DICE && !app.tool_edit && shows("Roll") && shows("1 Die"));
    char total[16];
    sprintf(total, "Total %d", t->random.face[0] + t->random.face[1]);
    assert(shows(total));
    tap_at(250, 265);
    assert(t->random.dice == 1 && shows("2 Dice") && hides(total));
    tap_at(290, 50);
    tap_at(187, 265);
    assert(t->random.kind == RANDOM_COIN && t->random.heads_count + t->random.tails_count == 1 && shows("Flip"));

    app_open_tool(&app, DATE_CALC);
    assert(shows("Today"));
    does(CENTRE_PRESS);
    turn(1);
    assert(t->date.days == 1 && shows("In 1 day") && hides("In 1 days"));
    turn(-3);
    assert(t->date.days == -2 && shows("2 days ago"));
    does("t d 70 100"); does("t u 70 60"); /* a drag turns a card too */
    assert(t->date.months == 3 && !app.tool_edit && app.focus == 0);
    tap_at(187, 265);
    assert(!t->date.months && !t->date.days);

    app_open_tool(&app, ENGINEERING);
    assert(shows("100 " GLYPH_OMEGA) && shows("20 mA") && shows("2 V") && shows("40 mW"));
    does(CENTRE_PRESS);
    turn(1);
    assert(shows("110 " GLYPH_OMEGA) && shows("2.2 V"));
    tap_at(187, 50);
    assert(shows("4.7 k" GLYPH_OMEGA) && shows("10 k" GLYPH_OMEGA) && shows("3.4 V") && shows("Output"));
    tap_at(290, 50);
    assert(shows("3000 mAh") && shows("200 mA") && shows("15 hours"));

    app_open_tool(&app, EVENT_COUNTER);
    memset(app.extra.counter.values, 0, sizeof app.extra.counter.values);
    tap_at(300, 265); /* Reset at zero asks nothing */
    assert(!app.confirm);
    app_open_tool(&app, EVENT_COUNTER);
    does(CENTRE_PRESS); does(CENTRE_PRESS);
    assert(t->counter.values[0] == 2);
    tap_at(150, 60); /* B */
    tap_at(187, 265);
    assert(t->counter.selected == 1 && t->counter.values[1] == 1 && shows("Counter B"));
    tap_at(300, 265);
    assert(app.confirm == CONFIRM_RESET && t->counter.values[1] == 1);
    does(CENTRE_PRESS); /* Cancel comes first */
    assert(!app.confirm && t->counter.values[1] == 1);
    tap_at(300, 265);
    turn(1);
    does(CENTRE_PRESS);
    assert(!app.confirm && !t->counter.values[1] && t->counter.values[0] == 2);

    /* Unit Converter: the wheel chooses, the keypad types. */
    app_open_tool(&app, CONVERTER);
    assert(shows("Length") && shows("10") && shows("Kilometers") && shows("6.21371192") && shows("Miles"));
    turn(2);
    does(CENTRE_PRESS); /* To */
    turn(1);
    assert(shows("Meters") && shows("10000"));
    turn(-2);
    assert(shows("Kilometers") && t->converter.to == 0);
    turn(-1);
    assert(shows("Parsecs")); /* the list goes round */
    tap_at(57, 156); /* 7 */
    assert(!app.tool_edit && !strcmp(t->converter.entry, "7"));
    tap_at(318, 267); /* Swap */
    assert(!strcmp(converter_unit(&t->converter, false), "Parsecs"));
    app_open_tool(&app, CONVERTER);
    app.extra.converter.kind = 0;
    does(CENTRE_PRESS); /* the category */
    turn(2);
    assert(shows("Temperature") && shows("Celsius") && shows("Fahrenheit"));
    tap_at(318, 193); /* AC */
    assert(shows("32"));
    strcpy(app.extra.converter.entry, "-300");
    assert(shows("Below absolute zero"));
    does(RETURN_PRESS);
    assert(app.screen == HOME);

    app_open_tool(&app, BINARY);
    does(CENTRE_PRESS); /* on 1 */
    tap_at(60, 200);
    assert(t->binary.value == 2 && shows("0000 0000 0000 0010") && shows("Decimal 2 " GLYPH_DOT " Hex 2"));
    tap_at(275, 265); /* Bin, now Dec: the wheel stays on it */
    assert(t->binary.base == 10 && shows("Dec") && shows("9"));
    does(CENTRE_PRESS);
    assert(t->binary.base == 16 && shows("Hex") && shows("F"));
    does(CENTRE_PRESS);
    assert(t->binary.base == 2 && t->binary.value == 2);
    tap_at(320, 190); tap_at(60, 200); tap_at(335, 265); /* / 0 = */
    assert(t->binary.error && shows("Divide by zero"));
}

/* The Engineering Calculator's results, worked out by hand: Ohm's law, a divider, how long a battery lasts. */
static void check_engineering(void)
{
    static const struct { int mode, at[3]; const char *says[5]; } pages[] = {
        { ENG_OHM, { 112, 0 }, { "47 k" GLYPH_OMEGA, "100 " GLYPH_MICRO "A", "4.7 V", "470 " GLYPH_MICRO "W" } },
        { ENG_OHM, { 0, 0 }, { "1 " GLYPH_OMEGA, "100 " GLYPH_MICRO "A", "100 " GLYPH_MICRO "V" } },
        { ENG_OHM, { 168, 450 }, { "10 M" GLYPH_OMEGA, "10 A", "100 MV", "1 GW" } },
        { ENG_DIVIDER, { 90, 72, 72 }, { "1 V", "1 k" GLYPH_OMEGA, "500 mV" } },
        { ENG_BATTERY, { 0, 450 }, { "10 mAh", "10 A", "0.06 min" } },
        { ENG_BATTERY, { 180, 270 }, { "1000 mAh", "100 mA", "10 hours" } },
        { ENG_BATTERY, { 290, 180 }, { "30 Ah", "10 mA", "125 days" } },
        { ENG_BATTERY, { 290, 90 }, { "30 Ah", "1 mA", "3.42 years" } } };
    EngineeringState *e = &app.extra.engineering;
    open_tool(ENGINEERING);
    for (unsigned i = 0; i < sizeof pages / sizeof *pages; ++i) {
        e->mode = pages[i].mode;
        memcpy(e->at[e->mode], pages[i].at, sizeof pages[i].at);
        for (int k = 0; k < 5 && pages[i].says[k]; ++k) assert(shows(pages[i].says[k]));
    }
}

static void check_more(void)
{
    open_tool(STOPWATCH);
    does(CENTRE_PRESS);
    assert(app.running && app.started == now);
    now += 1500;
    does(CENTRE_PRESS);
    assert(!app.running && app.elapsed == 1500);

    static const struct { int percent, turns; } wheel[] = { { 10, 5 }, { 50, 1 }, { 55, 1 }, { 0, 1 }, { 100, 0 } };
    for (unsigned i = 0; i < sizeof wheel / sizeof *wheel; ++i) { /* the player's own setting; what is none of its steps is as usual */
        char config[64];
        open_tool(HOME);
        sprintf(config, "[Q2POD]\nWHEELSENSITIVITY=%d\n", wheel[i].percent);
        app_wheel_config(&app, config);
        for (int k = 0; !app.focus; ++k) { assert(k < 5); does(DOWN); }
        assert(wheel[i].turns ? app.focus == 1 : app.focus == 2);
    }
    /* A letter the font has not, a pop-up in the classic look, and shapes with no size. */
    open_tool(TODO);
    app.task_count = 1;
    strcpy(app.tasks[0].text, "Caf\xc3\xa9");
    draw();
    app_theme("[IPOD]\nTHEME=1\n", "", NULL, 12);
    app.screen = TASK_ACTIONS;
    press(1);
    does(DOWN);
    assert(app.confirm == CONFIRM_DELETE && app.confirm_act);
    draw();
    app_theme("", "", NULL, 12);
    assert(!round_alpha(-1, 0, 9, 9, 2) && !round_alpha(0, 9, 9, 9, 2) && round_alpha(4, 4, 9, 9, 2) == 255);
}

/* One hour and one year are not said as several, and in another language it is that language's word. */
static void check_battery(void)
{
    static const struct { int charge, current; const char *shown, *lasts; } known[] = {
        { 0, 180, "10 mA", "1 hour" }, { 258, 90, "8800 mAh", "1 year" }, { 259, 90, "8900 mAh", "1.02 years" } };
    open_tool(ENGINEERING);
    app.extra.engineering.mode = ENG_BATTERY;
    for (unsigned i = 0; i < sizeof known / sizeof *known; ++i) {
        app.extra.engineering.at[ENG_BATTERY][0] = known[i].charge;
        app.extra.engineering.at[ENG_BATTERY][1] = known[i].current;
        assert(shows(known[i].shown) && shows(known[i].lasts));
    }
    static const struct { const char *code, *lasts[4]; } others[] = { /* one hour, 1.1 hours, one year, 1.02 years */
        { "de", { "1 Std.", "1.1 Std.", "1 J", "1.02 J" } }, { "fr", { "1 h", "1.1 h", "1 an", "1.02 ans" } },
        { "it", { "1 h", "1.1 h", "1 anno", "1.02 anni" } }, { "pl", { "1 godz.", "1.1 godz.", "1 rok", "1.02 roku" } },
        { "ro", { "1 or\u0103", "1.1 ore", "1 an", "1.02 ani" } } };
    static const int at[4][2] = { { 0, 180 }, { 1, 180 }, { 258, 90 }, { 259, 90 } };
    for (unsigned i = 0; i < sizeof others / sizeof *others; ++i) {
        char files[200];
        sprintf(files, "mkdir -p build/host/battery && printf '[Q2POD]\\nLANG=%s\\n' > build/host/battery/config.ini && echo '#' > build/host/battery/q2-lang-%s.tsv",
                others[i].code, others[i].code);
        assert(!system(files) && q2l_init("build/host/battery", "lang"));
        for (int k = 0; k < 4; ++k) {
            memcpy(app.extra.engineering.at[ENG_BATTERY], at[k], sizeof at[k]);
            assert(shows(others[i].lasts[k]));
        }
    }
    assert(!q2l_init("build/host/no-such-folder", "lang"));
}

/* Exactly where a button, a handle or a part of the map ends. */
static void check_edges(void)
{
    static const enum screen tools[] = { COUNTDOWN, RINGTONE, WC_MAP };
    for (int i = 0; i < 3; ++i) { /* a key that is not the app's, and one that is only put down */
        struct app before;
        open_tool(tools[i]);
        clip_at(20, 10, 120);
        memcpy(&before, &app, sizeof app);
        does("k u 99"); does("k d 218"); does("k d 170"); does("nonsense");
        assert(!memcmp(&before, &app, sizeof app));
    }

    static const struct { int from, to, minutes; } fields[] = { { 76, 76, 59 }, { 77, 77, 0 }, { 158, 158, 0 }, { 159, 159, 1 }, { 130, 118, 0 }, { 130, 117, 1 }, { 118, 130, 0 }, { 117, 130, 59 }, { 130, 94, 3 } };
    for (unsigned i = 0; i < sizeof fields / sizeof *fields; ++i) {
        open_tool(COUNTDOWN);
        app.extra.countdown.remaining_ms = app.extra.countdown.preset_ms = 3600000;
        touch('d', 187, fields[i].from); touch('u', 187, fields[i].to);
        assert(app.focus == 1 && set_to(1, fields[i].minutes, 0) && app.timer_edit == !fields[i].minutes);
    }

    static const struct { int x, y, focus, request; } buttons[] = { { 128, 204, 3, 0 }, { 128, 205, 1, 0 }, { 129, 232, 0, 0 }, { 246, 220, 0, 0 }, { 247, 220, 2, 0 }, { 128, 233, 3, 0 },
        { 10, 250, 3, 0 }, { WIDTH / 2 - 1, 251, 3, 1 }, { WIDTH / 2, 303, 4, 2 }, { 10, 304, 3, 0 } };
    for (unsigned i = 0; i < sizeof buttons / sizeof *buttons; ++i) {
        open_tool(RINGTONE);
        clip_at(20, 10, 120);
        app.clip_focus = 3;
        tap(buttons[i].x, buttons[i].y);
        assert(app.clip_focus == buttons[i].focus && app.clip_request == buttons[i].request && app.clip_edit == (buttons[i].focus < 3) && clip(20, 10));
    }
    /* A button counts when the finger goes down and up on it: not when it slides there from another, or from beside them. */
    static const struct { int x, y; } places[] = { { 187, 220 }, { 60, 220 }, { 300, 220 }, { 90, 280 }, { 290, 280 }, { 187, 240 }, { 187, 40 } };
    for (int from = 0; from < 7; ++from)
        for (int to = 0; to < 7; ++to) {
            bool pressed = from == to && to < 5;
            open_tool(RINGTONE);
            clip_at(20, 10, 120);
            app.clip_focus = 3;
            touch('d', places[from].x, places[from].y); touch('m', 187, 310); touch('u', places[to].x, places[to].y);
            assert(app.clip_focus == (pressed ? to : 3) && app.clip_edit == (pressed && to < 3) && app.clip_request == (pressed && to > 2 ? to - 2 : 0) && clip(20, 10));
        }
    open_tool(RINGTONE);
    clip_at(20, 10, 120);
    tap(places[3].x, places[3].y);
    app.clip_request = 0;
    touch('u', places[3].x, places[3].y); /* a press is used once */
    assert(!app.clip_request);
    static const struct { int x, y, held; } handles[] = { { 75, 84, 0 }, { 75, 85, 1 }, { 75, 202, 1 }, { 75, 203, 0 }, { 66, 140, 3 }, { 67, 140, 1 }, { 83, 140, 1 }, { 84, 140, 3 }, { 94, 140, 3 }, { 95, 140, 2 }, { 111, 140, 2 }, { 112, 140, 3 } };
    for (unsigned i = 0; i < sizeof handles / sizeof *handles; ++i) {
        clip_at(20, 10, 120);
        touch('d', handles[i].x, handles[i].y);
        assert(app.clip_drag == handles[i].held);
        touch('u', handles[i].x, handles[i].y);
        assert(!app.clip_drag);
    }
    clip_at(1000, 5, 36000); /* both handles in one place: the start moves, the other way the end stays put */
    touch('d', 24, 140);
    assert(app.clip_drag == 1);

    const int right = WC_MAP_X + WC_MAP_W, bottom = WC_MAP_Y + WC_MAP_H, last = WC_MAP_INFO_Y - 1;
    const struct { int x, y; bool pins; } map[] = { { WC_MAP_X, WC_MAP_Y, true }, { right - 1, bottom - 1, true }, { WC_MAP_X - 1, WC_MAP_Y, false }, { right, WC_MAP_Y, false }, { WC_MAP_X, WC_MAP_Y - 1, false },
        { WC_MAP_X, bottom, false }, { WC_MAP_X, WC_MAP_STRIP_Y - 1, false }, { WC_MAP_X, WC_MAP_STRIP_Y, true }, { right - 1, last, true }, { WC_MAP_X - 1, last, false }, { right, last, false } };
    open_tool(WC_MAP);
    for (unsigned i = 0; i < sizeof map / sizeof *map; ++i) {
        app.wc_map = -1;
        tap(map[i].x, map[i].y);
        assert((app.wc_map >= 0) == map[i].pins && app.screen == WC_MAP);
    }
    app.wc_map = 0;
    tap(188, WC_MAP_INFO_Y + WC_MAP_INFO_H);
    assert(!app.wc_count && !app.wc_save_failed);
    tap(0, WC_MAP_INFO_Y + WC_MAP_INFO_H - 1);
    assert(app.wc_count || app.wc_save_failed);

    /* The question before a task is deleted: only a whole tap on an answer is one. */
    open_tool(TODO);
    app.task_count = 1;
    app.screen = TASK_ACTIONS;
    app.confirm = CONFIRM_DELETE;
    const int top = pop_y() + pop_top(), end = top + POP_ROWS * POP_ROW;
    tap(POP_X - 1, top); tap(POP_X + POP_W, top); tap(POP_X, top - 1); tap(POP_X, end);
    touch('d', POP_X, top); touch('u', POP_X, end - 1);
    does("k u 99"); does("k d 218");
    assert(app.confirm == CONFIRM_DELETE && app.task_count == 1);
    tap(POP_X, top);
    assert(!app.confirm && app.task_count == 1);
    app.confirm = CONFIRM_DELETE;
    app.confirm_act = true;
    does(RETURN_PRESS);
    assert(!app.confirm && app.task_count == 1);
}

/* The second half of a double tap on Delete Task or Disconnect falls on the pop-up's Delete, before anybody has read what it asks. */
static void check_double_tap(void)
{
    static const int waits[] = { 0, 150, 399, 400, 2000 };
    assert(!system("mkdir -p build/host/double-tap"));
    for (int i = 0; i < 10; ++i) {
        bool task = i % 2, answers = waits[i / 2] >= 400;
        app_init(&app, "build/host/double-tap/tasks.tsv");
        app.task_count = 1;
        strcpy(app.tasks[0].text, "Ask the neighbours to water the plants on the balcony"); /* two lines */
        app.screen = task ? TASK_ACTIONS : CAL_SETTINGS;
        const int y = pop_y() + pop_top() + POP_ROW + 5;
        tap(100, y);
        assert(app.confirm == (task ? CONFIRM_DELETE : CONFIRM_DISCONNECT) && app.task_count == 1 && !app.calendar_request);
        now += waits[i / 2];
        tap(100, y);
        assert(!app.confirm == answers && app.task_count == !(task && answers) && app.calendar_request == (!task && answers ? 5 : 0));
        if (answers) continue;
        now += 400;
        tap(100, y);
        assert(!app.confirm && app.task_count == !task && app.calendar_request == (task ? 0 : 5));
    }
}

/* Antarctica is south of the map: no dot of it lies on the scale below, and its pin stands on the map's edge. */
static void check_antarctica(void)
{
    const int bottom = WC_MAP_Y + WC_MAP_H;
    int south = 0;
    open_tool(WC_MAP);
    for (app.wc_map = 0; app.wc_map < WC_MAP_COUNT; ++app.wc_map) {
        if (map_py(pinned()->lat) < bottom) continue;
        ++south;
        draw();
        assert((pixels[(map_px(pinned()->lon) + 4) * HEIGHT + HEIGHT - bottom] & 0xffffff) == LOOK.lit);
        for (int x = 0; x < WIDTH; ++x)
            for (int y = bottom; y < WC_MAP_INFO_Y; ++y) {
                uint32_t colour = pixels[x * HEIGHT + HEIGHT - 1 - y] & 0xffffff;
                assert(colour != LOOK.ink && (colour != LOOK.lit || y < WC_MAP_STRIP_Y + 6));
            }
    }
    assert(south);
}
/* Currency Converter: the rates it was given, and a button that asks for new ones. */
static void check_currency(void)
{
    ConverterState *keys = &app.currency.keys;
    CurrencyRates *rates = &app.currency.rates;
    app_init(&app, "build/host/no-such-folder/tasks.tsv");
    app_open_tool(&app, CURRENCY);
    struct layout places;
    make_layout(&app, &places); /* clear of the highest title bar, 30 px, and a line's room between the button and the cards */
    assert(places.items[0].y >= 33 && places.items[1].y - places.items[0].y - places.items[0].h >= 21);
    assert(shows("Get Rates") && shows("USD " GLYPH_DOT " US Dollar") && shows("EUR " GLYPH_DOT " Euro") && shows(GLYPH_MINUS));
    app.currency.status = CURRENCY_FETCH_BUSY;
    assert(shows("Updating" GLYPH_ELLIPSIS));
    app.currency.status = CURRENCY_FETCH_FAILED;
    assert(shows("No Connection " GLYPH_DOT " Try Again") && hides("Rates By exchangerate-api.com"));
    assert(!app.currency.request);
    tap_at(187, 43);
    assert(app.currency.request);
    rates->fetched = rates->published = 1797897751; /* 22 December 2026 */
    rates->rate[0] = 1;
    rates->rate[1] = .8;
    rates->rate[currency_find("VND")] = 25000;
    assert(shows("Offline " GLYPH_DOT " 22 Dec 2026"));
    app.currency.status = CURRENCY_FETCH_DONE;
    assert(shows("Rates of 22 Dec 2026") && shows("1 USD = 0.8 EUR") && shows("0.8") && shows("Rates By exchangerate-api.com"));
    rates->source = CURRENCY_FRANKFURTER;
    assert(shows("Rates By frankfurter.dev"));

    app_open_tool(&app, CURRENCY);
    does(CENTRE_PRESS); /* From has the focus, and now the wheel */
    turn(1);
    assert(app.tool_edit && keys->from == 1 && hides("1 EUR = 1 EUR"));
    turn(-2);
    assert(keys->from == currency_count() - 1 && shows("ZWG " GLYPH_DOT " Zimbabwe Gold")); /* the list goes round */
    does(CENTRE_PRESS);
    assert(shows("No Rate for ZWG"));
    keys->from = 0;
    keys->to = currency_find("VND");
    tap_at(57, 230); tap_at(144, 230); /* 1 2 */
    tap_at(318, 230); /* 000 */
    assert(!strcmp(keys->entry, "12000") && shows("12,000") && shows("300,000,000") && shows("1 USD = 25,000 VND"));
    assert(shows("12,000\nUSD " GLYPH_DOT " US Dollar") && shows("300,000,000\nVND " GLYPH_DOT " Vietnamese Dong")); /* each number over its own currency */
    tap_at(318, 267); /* Swap */
    assert(!strcmp(currency_code(keys->from), "VND") && !keys->to && shows("0.48") && shows("1 VND = 0.00004 USD"));
    tap_at(318, 193); /* AC */
    tap_at(318, 230);
    assert(!strcmp(keys->entry, "0") && shows("0"));
    for (int i = 0; i < 30; ++i) tap_at(i ? 318 : 57, 230);
    assert(!strncmp(keys->entry, "1000000", 7));
    draw();

    /* Every name fits its card, in every theme, without being cut. */
    static const char *const themes[] = { "", "[IPOD]\nTHEME=1\n", "[IPOD]\nTHEME=2\n" };
    for (int i = 0; i < 3; ++i) {
        app_theme(themes[i], "", NULL, 12);
        for (int c = 0; c < currency_count(); ++c) {
            char name[48];
            keys->from = c;
            assert(text_width(SMALL, card_name(&app, 1, name, sizeof name)) <= 166);
        }
    }
    app_theme("", "", NULL, 12);
    does(RETURN_PRESS);
    assert(app.screen == HOME);
}

static uint32_t shade(int x, int y) { return pixels[x * HEIGHT + HEIGHT - 1 - y] & 0xffffff; }
/* How much of a part of the screen is not bare page. */
static int drawn(int x, int y, int w, int h)
{
    int n = 0;
    for (int i = x; i < x + w; ++i)
        for (int j = y; j < y + h; ++j) n += shade(i, j) != LOOK.page;
    return n;
}

/* In how many rows of a part of the metronome there is a tone that is none of its surfaces'. */
static int mixed(int x, int y, int w, int h)
{
    const uint32_t plain[] = { LOOK.page, LOOK.ink, LOOK.light ? 0x1c1c1c : 0x3a3a3a, 0x87452d, 0xf4e5c5, 0xb9bec4 };
    int rows = 0;
    for (int j = y; j < y + h; ++j) {
        bool found = false;
        for (int i = x; i < x + w && !found; ++i) {
            found = true;
            for (unsigned k = 0; k < sizeof plain / sizeof *plain; ++k) found = found && shade(i, j) != plain[k];
        }
        rows += found;
    }
    return rows;
}

/* A rounded box is its own mirror image both ways, with nothing outside it; a capital I is one upright bar in every face. */
static void check_shapes(void)
{
    static const struct { int w, h, r; } boxes[] = { { 163, 36, 18 }, { 117, 117, 58 } };
    for (int i = 0; i < 2; ++i) {
        const int w = boxes[i].w, h = boxes[i].h;
        memset(pixels, 0, sizeof pixels);
        round_fill(pixels, HEIGHT, 150, 100, w, h, boxes[i].r, 0xffffff);
        for (int x = 0; x < WIDTH; ++x)
            for (int y = 0; y < HEIGHT; ++y)
                if (x < 150 || x >= 150 + w || y < 100 || y >= 100 + h) assert(!shade(x, y));
                else assert(shade(x, y) == shade(299 + w - x, y) && shade(x, y) == shade(x, 199 + h - y));
        assert(!shade(150, 100) && shade(150 + w / 2, 100) == 0xffffff);
    }
    static const char *const looks[] = { "[IPOD]\nTHEME=1\n", "[IPOD]\nTHEME=2\n", "" };
    for (int i = 0; i < 3; ++i) {
        app_theme(looks[i], "", NULL, 12);
        for (enum role role = BODY; role <= BIG; ++role) {
            int left = 0, right = 0, rows = 0;
            memset(pixels, 0, sizeof pixels);
            draw_text(pixels, HEIGHT, role, 100, 100, "I", 0xffffff);
            for (int y = 95; y < 140; ++y) {
                int from = 0, to = 0;
                for (int x = 90; x < 130; ++x)
                    if (shade(x, y)) { from = from ? from : x; to = x; }
                if (!to) continue;
                if (!rows++) { left = from; right = to; }
                assert(from == left && to == right);
            }
            assert(rows >= 8);
        }
    }
}

/* Every control answers the finger that is on it, at once, alone, and until it leaves. */
static void check_touched(const char *theme)
{
    app_theme(theme, "", NULL, 12);
    static const int screens[] = { HOME, STOPWATCH, METRONOME, COUNTDOWN, CONVERTER, CURRENCY, POMODORO, RANDOMIZER, DATE_CALC, ENGINEERING,
        EVENT_COUNTER, BINARY, CALCULATOR, CALENDAR, CAL_SETTINGS, TODO, TASK_ACTIONS, EDIT_TASK, WORLD_CLOCK, WC_DETAIL };
    static uint32_t before[WIDTH * HEIGHT];
    for (unsigned s = 0; s < sizeof screens / sizeof *screens; ++s) {
        struct layout layout;
        open_tool(screens[s]);
        if (screens[s] == CALENDAR) app_open_calendar(&app, &today);
        make_layout(&app, &layout);
        for (int i = 0; i < layout.count; ++i) {
            const struct button b = layout.items[i];
            draw();
            memcpy(before, pixels, sizeof before);
            touch('d', b.x + b.w / 2, b.y + b.h / 2);
            draw();
            int in = 0, out = 0;
            for (int x = 0; x < WIDTH; ++x)
                for (int y = 0; y < HEIGHT; ++y)
                    if (pixels[x * HEIGHT + HEIGHT - 1 - y] != before[x * HEIGHT + HEIGHT - 1 - y])
                        ++*(x >= b.x && x < b.x + b.w && y >= b.y - 1 && y <= b.y + b.h ? &in : &out); /* a pill may be 1 px over its item */
            assert(in && !out);
            touch('m', 5000, b.y + b.h / 2);
            draw();
            assert(!memcmp(before, pixels, sizeof before));
            touch('u', 5000, b.y + b.h / 2);
        }
    }
    /* An event today is seen on today's grey too. */
    open_tool(CALENDAR);
    app_open_calendar(&app, &today);
    app.focus = today.tm_mday == 1;
    app.calendar_counts[today.tm_mday] = 1;
    draw();
    struct layout days;
    make_layout(&app, &days);
    assert(shade(days.items[today.tm_mday - 1].x + 24, days.items[today.tm_mday - 1].y + 21) == LOOK.ink);
    /* A question over the page: its row closes it, and the button that asked is not left shaded under it. */
    open_tool(TASK_ACTIONS);
    strcpy(app.tasks[app.task_count++].text, "Task");
    draw();
    memcpy(before, pixels, sizeof before);
    struct layout layout;
    make_layout(&app, &layout);
    ask(&app, CONFIRM_DELETE, now);
    app.touch_button = 0;
    app.finger_x = layout.items[0].x + 20;
    app.finger_y = layout.items[0].y + 20;
    draw();
    assert(held == INT_MIN);
    does(RETURN_PRESS);
    draw();
    assert(!app.confirm && app.touch_button < 0 && !memcmp(before, pixels, sizeof before));
}

static uint32_t key_tone(const char *name)
{
    struct layout layout;
    make_layout(&app, &layout);
    draw();
    for (int i = 0; i < layout.count; ++i)
        if (!strcmp(layout.items[i].label, name)) return shade(layout.items[i].x + 5, layout.items[i].y + layout.items[i].h / 2);
    assert(!"a key");
    return 0;
}
static double brightness(uint32_t colour) /* as the contrast rules for web pages have it */
{
    static const double share[] = { 0.0722, 0.7152, 0.2126 };
    double sum = 0.05;
    for (int i = 0; i < 3; ++i) {
        double part = (colour >> 8 * i & 255) / 255.0;
        sum += share[i] * (part <= 0.04045 ? part / 12.92 : pow((part + 0.055) / 1.055, 2.4));
    }
    return sum;
}
/* The main button's text is easy to read with every accent, on black and on a card theme's dark pages. */
static void check_main_button(void)
{
    static const char *const pages[] = { "", "1e1226", "202020", "2e3440", "464646" };
    for (unsigned p = 0; p < sizeof pages / sizeof *pages; ++p)
        for (int accent = 0; accent < 11; ++accent) {
            char config[64], card[64] = "";
            sprintf(config, "[IPOD]\nTHEME=0\nMINIMAL_ACCENT=%d\n", accent);
            if (*pages[p]) sprintf(card, "q2theme 1\ncolor bg #%s\nend\n", pages[p]);
            app_theme(config, card, NULL, 12);
            assert(LOOK.page == strtoul(*pages[p] ? pages[p] : "0", NULL, 16));
            open_tool(CALCULATOR);
            assert(key_tone("=") != LOOK.rest && brightness(LOOK.ink) >= 4.5 * brightness(key_tone("=")));
        }
    app_theme("", "", NULL, 12);
}
/* On a keypad what is typed is plain, what works on it stands apart, and = stands out. */
static void check_key_tones(void)
{
    static const struct { int screen; const char *typed, *works; } pads[] = {
        { CALCULATOR, "8 0 .", GLYPH_DIVIDE " " GLYPH_TIMES " + Del" }, { CONVERTER, "7 8 0 .", "Del AC Swap" }, { CURRENCY, "7 000 .", "Del AC Swap" },
        { BINARY, "0 1 9 A C F", "OR XOR NOT << >> + AC Del Hex" } };
    const uint32_t works = blend(LOOK.rest, LOOK.ink, 24);
    for (unsigned p = 0; p < sizeof pads / sizeof *pads; ++p) {
        char names[80];
        open_tool(pads[p].screen);
        if (app.screen == BINARY) app.extra.binary.base = 16;
        strcpy(names, pads[p].typed);
        for (char *key = strtok(names, " "); key; key = strtok(NULL, " ")) assert(key_tone(key) == LOOK.rest);
        strcpy(names, pads[p].works);
        for (char *key = strtok(names, " "); key; key = strtok(NULL, " ")) assert(key_tone(key) == works);
        if (app.screen == CALCULATOR) assert(key_tone(calculator_label('C')) == works); /* no digit there */
        if (app.screen == BINARY || app.screen == CALCULATOR) assert(key_tone("=") == blend(LOOK.rest, LOOK.lit, 110));
    }
}

/* A number turns while the finger moves, by as much as a finger that is only looked at when it leaves; out and back is no tap. */
static void check_turned_by_finger(void)
{
    static const struct { int screen, code; } cards[] = { { POMODORO, CARD + 1 }, { METRONOME, CARD }, { RANDOMIZER, CARD }, { DATE_CALC, CARD + 1 },
        { ENGINEERING, CARD }, { CONVERTER, CARD + 1 }, { CONVERTER, CARD + 2 }, { CURRENCY, CARD + 1 }, { CURRENCY, CARD + 2 }, { COUNTDOWN, 1 } };
    static const int ways[] = { 13, 24, 40, -13, -36, -50 };
    static struct app begin, once;
    static uint32_t before[WIDTH * HEIGHT];
    for (unsigned c = 0; c < sizeof cards / sizeof *cards; ++c) {
        struct layout layout;
        int x = 0, y = 0;
        open_tool(cards[c].screen);
        make_layout(&app, &layout);
        for (int i = 0; i < layout.count; ++i)
            if (layout.items[i].code == cards[c].code) { x = layout.items[i].x + 20; y = layout.items[i].y + layout.items[i].h / 2; }
        assert(x);
        draw();
        memcpy(before, pixels, sizeof before);
        begin = app;
        for (unsigned i = 0; i < sizeof ways / sizeof *ways; ++i) {
            app = begin;
            touch('d', x, y);
            touch('u', x, y - ways[i]);
            once = app;
            app = begin;
            touch('d', x, y);
            for (int way = 0; way != ways[i]; way += ways[i] > 0 ? 1 : -1) touch('m', x, y - way);
            touch('m', x, y - ways[i]);
            struct app moved = app; /* it is there before the finger leaves */
            once.extra.metro.turns = moved.extra.metro.turns; /* only in how many steps it came there */
            assert(!memcmp(&moved.extra, &once.extra, sizeof once.extra) && !memcmp(&moved.currency.keys, &once.currency.keys, sizeof once.currency.keys));
            draw();
            assert(held == INT_MIN && memcmp(before, pixels, sizeof before)); /* it is lit, not pressed */
            touch('u', x, y - ways[i]);
            assert(!memcmp(&app.extra, &once.extra, sizeof once.extra) && !memcmp(&app.currency.keys, &once.currency.keys, sizeof once.currency.keys));
            assert(app.focus == once.focus && !app.tool_edit && !app.timer_edit);
        }
        app = begin;
        touch('d', x, y);
        touch('m', x, y - 13);
        touch('m', x, y);
        touch('u', x, y);
        assert(!app.tool_edit && !app.timer_edit);
    }
    /* Moving beyond a limit and back must not turn the number the other way. */
    open_tool(POMODORO);
    app.extra.pomo.break_minutes = 1;
    touch('d', 325, 130); touch('m', 325, 154); touch('m', 325, 130); touch('u', 325, 130);
    assert(app.extra.pomo.break_minutes == 1 && !app.tool_edit);
    app.extra.pomo.break_minutes = 59;
    touch('d', 325, 130); touch('m', 325, 94);
    assert(app.extra.pomo.break_minutes == 60);
    touch('m', 325, 118);
    assert(app.extra.pomo.break_minutes == 60);
    touch('u', 325, 130);
    assert(app.extra.pomo.break_minutes == 59 && !app.tool_edit);
    open_tool(METRONOME);
    app.extra.metro.bpm = 31;
    touch('d', 40, 130); touch('m', 40, 166);
    assert(app.extra.metro.bpm == 30);
    touch('u', 40, 130);
    assert(app.extra.metro.bpm == 31 && !app.tool_edit);
    open_tool(RANDOMIZER);
    app.extra.random.lo = 1;
    touch('d', 40, 130); touch('m', 40, 166); touch('u', 40, 129);
    assert(app.extra.random.lo == 1 && !app.tool_edit);
    /* The Timer wraps past zero and back. */
    open_tool(COUNTDOWN);
    app.extra.countdown.remaining_ms = app.extra.countdown.preset_ms = 1000;
    touch('d', 300, 130); touch('m', 300, 154);
    assert(set_to(0, 0, 59));
    touch('u', 300, 130);
    assert(set_to(0, 0, 1) && !app.timer_edit);
    /* A category is not passed through: the units chosen in this one stay. */
    open_tool(CONVERTER);
    struct layout layout;
    make_layout(&app, &layout);
    const struct button category = layout.items[0];
    assert(category.code == CARD);
    app.extra.converter.from = 2;
    app.focus = 1;
    begin = app;
    touch('d', 187, category.y + 5);
    touch('m', 187, category.y + 45);
    assert(app.focus == 0 && app.touch_turned); /* but it is lit: leaving will turn it */
    touch('m', 187, category.y + 5);
    touch('m', 187, category.y + 10);
    assert(!memcmp(&app.extra.converter, &begin.extra.converter, sizeof begin.extra.converter));
    touch('u', 187, category.y + 45);
    assert(app.extra.converter.kind != begin.extra.converter.kind);
}

/* What the tools show beside their numbers: the lit card, arrows only while the wheel turns it, dots, hands and laps. */
static void check_marks(void)
{
    open_tool(HOME);
    app_open_tool(&app, POMODORO);
    draw();
    assert(shade(150, 266) == LOOK.lit && shade(20, 134) == LOOK.rest); /* Start, not the focus card */
    turn(-2);
    draw();
    assert(shade(301, 134) == LOOK.lit && shade(150, 266) == blend(LOOK.rest, LOOK.lit, 110) && shade(50, 266) == LOOK.rest); /* the break's card, x 295 to 360; Start still leads */
    for (int edit = 0; edit < 2; ++edit) {
        for (int x = 322; x <= 334; x += 12) /* an arrow's feet, both sides of the card's middle, over and under it */
            assert(shade(x, 96) == (edit ? LOOK.lit : LOOK.page) && shade(x, 171) == (edit ? LOOK.lit : LOOK.page));
        does(CENTRE_PRESS);
        draw();
    }
    static const struct { int rest, done, dots; } rows[] = { { 0, 0, 0 }, { 0, 3, 3 }, { 1, 4, 4 }, { 0, 4, 0 }, { 0, 5, 1 }, { 1, 5, 1 } };
    for (unsigned i = 0; i < sizeof rows / sizeof *rows; ++i) { /* four dots: the break after the fourth focus shows them all, then a new row */
        int lit = 0;
        app.extra.pomo.phase = rows[i].rest;
        app.extra.pomo.sessions = rows[i].done;
        draw();
        for (int k = 0; k < 4; ++k) {
            lit += shade(157 + k * 20, 178) == LOOK.lit;
            assert(shade(154 + k * 20, 178) == (k < rows[i].dots ? LOOK.lit : tab_tone())); /* an open one is hollow */
            assert(shade(157 + k * 20, 178) == (k < rows[i].dots ? LOOK.lit : LOOK.page));
        }
        assert(lit == rows[i].dots && shade(237, 178) == LOOK.page);
    }

    app_open_tool(&app, CONVERTER);
    app.extra.converter.kind = 0;
    app.focus = 0; /* the category; its arrows are beside it */
    draw();
    assert(!drawn(60, 40, 8, 15) && !drawn(307, 40, 8, 15));
    does(CENTRE_PRESS);
    draw();
    assert(shade(61, 47) == LOOK.lit && shade(66, 41) == LOOK.lit && shade(66, 53) == LOOK.lit && shade(308, 41) == LOOK.lit && shade(308, 53) == LOOK.lit);

    app_open_tool(&app, RANDOMIZER);
    tap_at(290, 50);
    tap_at(187, 265);
    /* The coin turns over five times before it lies, and is counted then. */
    const bool heads = app.extra.random.heads;
    for (int turns = 5; turns; --turns, now += 64)
        assert(app_rolling(&app, now) == 64 && app_rolling(&app, now + 63) == 1 &&
               shows((turns % 2 ? !heads : heads) ? "Heads" : "Tails") && shows("Heads 0" DOT "Tails 0"));
    assert(!app_rolling(&app, now));
    assert(shows(app.extra.random.heads_count ? "Heads 1" DOT "Tails 0" : "Heads 0" DOT "Tails 1") && shows(app.extra.random.heads_count ? "Heads" : "Tails"));
    assert(shade(38, 51) == LOOK.rest && shade(144, 51) == LOOK.rest && shade(250, 51) != LOOK.rest); /* only the open tab has the lighter pill */
    tap_at(187, 50);
    const int face = app.extra.random.face[0], dice = app.extra.random.dice;
    int rolls = 0;
    do tap_at(144, 265); while (app.extra.random.face[0] == face && ++rolls < 100);
    assert(rolls < 100 && app.extra.random.dice == dice); /* Roll rolls, and as many dice as before */
    /* Numbers go by, none of them the one that the next press brings; another button, or Reduce Motion, ends it. */
    tap_at(60, 50);
    app.extra.random.hi = 9999;
    app.extra.random.seed = 1; /* else an equal number goes by, once in some hundred runs */
    tap_at(187, 265);
    char number[8], next[8];
    RandomState after = app.extra.random;
    random_action(&after, 0);
    sprintf(number, "%d", app.extra.random.result);
    sprintf(next, "%d", after.result);
    for (int turns = 5; turns; --turns, now += 64) assert(hides(number) && hides(next));
    assert(shows(number));
    tap_at(187, 265);
    tap_at(187, 50);
    assert(!app_rolling(&app, now));
    app.still = true;
    tap_at(144, 265);
    assert(!app_rolling(&app, now));

    app_open_tool(&app, ENGINEERING);
    for (int mode = ENG_OHM; mode <= ENG_DIVIDER; ++mode) { /* the battery's wires are whole, up to the gap between its plates */
        app.extra.engineering.mode = mode;
        draw();
        for (int y = 84; y < 191; ++y) assert(y == 137 ? shade(52, y) == LOOK.page : (y > 134 && y < 140) || shade(52, y) != LOOK.page);
        for (int x = 52; x < 141; ++x) assert(shade(x, 84) != LOOK.page && shade(x, 190) != LOOK.page);
        for (int y = 85; y < 190; ++y) assert(drawn(mode == ENG_OHM ? 142 : 132, y, 17, 1)); /* the branch with the resistors */
        for (int x = 140; mode == ENG_DIVIDER && x < 199; ++x) assert(shade(x, 137) != LOOK.page); /* from between them to Output */
    }
    app.extra.engineering.mode = ENG_BATTERY;
    assert(shows("Runs About\n15 hours") && shows("Ideal, without losses"));

    static const int hand[4][2] = { { 187, 79 }, { 247, 139 }, { 187, 199 }, { 127, 139 } }; /* up, right, down and left of the middle */
    open_tool(STOPWATCH);
    app.stopwatch_mode = 1;
    for (int quarter = 0; quarter < 4; ++quarter) {
        app.elapsed = quarter * 15000;
        draw();
        for (int k = 0; k < 4; ++k) assert((shade(hand[k][0], hand[k][1]) == LOOK.lit) == (k == quarter));
    }
    assert(shows("60") && shows("10") && shows("20") && shows("30") && shows("40") && shows("50"));
    /* The metronome's slanted lines are smooth: in every row there is a tone between the plain ones. */
    open_tool(METRONOME);
    draw();
    assert(mixed(207, 60, 45, 110) == 110 && mixed(235, 179, 25, 18) == 18);
    for (int side = -1; side <= 1; side += 2) { /* also where the ivory ends in the wood, which has no line over it */
        int stepped = 0, smooth = 0;
        for (int y = 64; y < 170; ++y) {
            int x = 187 + side * 14;
            while (shade(x, y) == 0xf4e5c5) x += side;
            if (shade(x, y) != LOOK.ink) ++*(shade(x, y) == 0x87452d ? &stepped : &smooth); /* else a mark of the scale */
        }
        assert(smooth > 60 && stepped < 10);
    }
    app.extra.metro.running = true; /* and at the end of a swing the rod, from 217 to 208, with its weight above */
    app.extra.metro.bpm = 40;
    app.extra.metro.start_ms = now - 375;
    draw();
    assert(mixed(203, 125, 19, 20) == 20);

    open_tool(STOPWATCH);
    app.stopwatch_mode = 1;
    app.elapsed = 5000; /* the hand is between two numbers */
    draw();
    for (int i = 10; i <= 60; i += 10) { /* each number is clear of its mark, which ends 93 px from the middle */
        int at_x, at_y;
        watch_point(187, 139, 89, i, &at_x, &at_y);
        for (int x = at_x - 12; x <= at_x + 12; ++x)
            for (int y = at_y - 12; y <= at_y + 12; ++y) {
                int away = (x - 187) * (x - 187) + (y - 139) * (y - 139);
                assert(away < 88 * 88 || away > 90 * 90 || shade(x, y) == LOOK.rest);
            }
    }
    for (int face = 0; face < 3; ++face) { /* a dot for each face between the two buttons, its own lit */
        int dots = 0;
        app.stopwatch_mode = face;
        draw();
        for (int x = 120; x < 250; ++x)
            if (shade(x, 296) != LOOK.page && shade(x - 1, 296) == LOOK.page) assert((shade(x + 3, 296) == LOOK.ink) == (dots++ == face));
        assert(dots == 3);
    }
    app.elapsed = (45 * 60 + 15) * 1000; /* the seconds a quarter round, the minutes three */
    app.stopwatch_mode = 1;
    draw();
    assert(shade(237, 139) == LOOK.lit && shade(157, 139) == LOOK.quiet && shows("50\n45:15.00")); /* the dial's last number, then the time */
    app.stopwatch_mode = 2;
    draw();
    assert(shade(308, 78) == LOOK.lit && shade(175, 78) == LOOK.lit && shade(78, 66) == LOOK.lit);
    open_tool(STOPWATCH);
    tap(311, 282);
    now += 2000;
    tap(64, 282);
    now += 3000;
    tap(64, 282);
    assert(shows("Lap 2\n00:03.00") && shows("Lap 1\n00:02.00")); /* the newest first */

    open_tool(COUNTDOWN); /* both buttons, the one under the wheel lit */
    app.extra.countdown.remaining_ms = app.extra.countdown.preset_ms = 3600000;
    assert(shows("00\n00\n01\n01\nHours\n02\n02") && shows("59\n59\n00\n00\nMinutes\n01\n01") && shows("59\n59\n00\n00\nSeconds\n01\n01")); /* one less, the number, its unit, one more */
    for (int i = 0; i < 3; ++i) { /* the number under the wheel is lit, over its digits */
        for (int k = 0; k < 3; ++k) assert(shade(70 + k * 117, 80) == (k == i ? LOOK.lit : LOOK.rest));
        for (int edit = 0; edit < 2; ++edit) { /* those above and below it are plainer until the wheel turns them */
            draw();
            for (int k = 0; k < 3; ++k) {
                int ink = 0;
                for (int x = 14 + k * 117; x < 128 + k * 117; ++x)
                    for (int y = 49; y < 73; ++y) ink += shade(x, y) == LOOK.ink;
                assert(!ink == !(edit && k == i));
            }
            does(CENTRE_PRESS);
        }
        does(DOWN);
        draw();
    }
    tap(280, 240);
    assert(shows("1:00\n00")); /* from an hour on, the seconds are under it */
    now += 1;
    assert(shows("1:00\n00"));
    now += 999;
    assert(shows("59:59") && hides("59"));
    now -= 1000;
    for (int i = 0; i < 6; ++i) does(UP);
    draw();
    assert(shade(30, 266) == LOOK.lit && shade(210, 266) == blend(LOOK.rest, LOOK.lit, 110));
    now += 1800000; /* half the hour is left, and half of the ring */
    draw();
    assert(shade(283, 134) == LOOK.lit && shade(91, 134) == LOOK.rest);

    open_tool(RINGTONE);
    clip_at(20, 10, 120); /* 335 dots from 20 on are 120 seconds: the handles stand at 75 and 103 */
    draw();
    assert(shade(75, 143) == LOOK.ink && shade(103, 143) == LOOK.ink);
    touch('d', 72, 140); touch('m', 50, 140); touch('u', 50, 140);
    draw();
    assert(shade(47, 143) == LOOK.ink && shade(75, 143) != LOOK.ink);
    /* The song's first and last sounds and both handles are inside the card, which is from 14 to 360. */
    app.clip_wave_ready = true;
    memset(app.clip_wave, 255, sizeof app.clip_wave);
    for (int end = 0; end < 2; ++end) {
        clip_at(end * 110, 10, 120);
        draw();
        for (int y = 100; y < 186; ++y) {
            assert(shade(end ? 360 : 14, y) == LOOK.lit); /* the part goes on to the edge, */
            for (int x = 0; x < 7; ++x) assert(shade(end ? 14 + x : 360 - x, y) == LOOK.rest); /* and the other edge is bare */
        }
    }
    app.clip_wave_ready = false;
    static const int pill[] = { 140, 26, 250 }; /* the length, the start and the end; then the buttons */
    for (int i = 0; i < 8; ++i) {
        app.clip_focus = i / 2;
        app.clip_edit = i & 1;
        draw();
        for (int k = 0; k < 3; ++k) assert(shade(pill[k], 219) == (k != i / 2 ? LOOK.page : i & 1 ? LOOK.lit : LOOK.rest));
    }
}

/* Fixed places on the screen, each with what stands there: a key that has moved is found, too. */
static void check_places(void)
{
    static const struct { int x, value; } logic[] = { { 100, 3 }, { 274, 6 }, { 158, 7 }, { 332, 3 }, { 42, 1 }, { 216, 0xfffe } }; /* OR 1, <<, XOR 1, >>, AND 1, NOT */
    open_tool(BINARY);
    app.extra.binary.value = 2;
    for (int i = 0; i < 6; ++i) {
        tap(logic[i].x, 116);
        if (i % 2 == 0) { tap(190, 200); tap(335, 265); } /* 1 = */
        assert((int)app.extra.binary.value == logic[i].value);
    }

    /* Only the buttons that a page has can be hit, each to 4 px beyond its last pixel. */
    struct layout one = { .count = 1 };
    one.items[0] = (struct button){ .x = 0, .y = 0, .w = 10, .h = 10 };
    one.items[1] = (struct button){ .x = 100, .y = 100, .w = 50, .h = 50 };
    assert(hit(&one, 9, 9) == 0 && hit(&one, 13, 9) == 0 && hit(&one, 14, 9) == -1 && hit(&one, 9, 13) == 0 && hit(&one, 9, 14) == -1);
    assert(hit(&one, 120, 120) == -1);

    open_tool(CAL_SETTINGS);
    tap(187, 62);
    assert(app.calendar_request == 1);
    tap(187, 126);
    assert(app.calendar_request == 3);
    tap(187, 182);
    assert(app.confirm == CONFIRM_DISCONNECT);

    /* A tap on another card takes the wheel there, a second one gives it back. */
    const RandomState *r = &app.extra.random;
    open_tool(HOME);
    app_open_tool(&app, RANDOMIZER);
    assert(shows("1\nFrom") && shows("100\nTo"));
    tap(320, 140);
    turn(1);
    tap(47, 138);
    assert(app.tool_edit);
    turn(1);
    assert(r->lo == 2 && r->hi == 101);
    tap(47, 138);
    assert(!app.tool_edit);
    turn(1);
    assert(r->lo == 2 && r->hi == 101);
    tap(290, 50);
    assert(r->kind == RANDOM_COIN);
    tap(80, 50); /* back to a number */
    assert(r->kind == RANDOM_NUMBER && shows("Generate") && hides("Flip"));
}

/* The words and keys that belong to a page, and no others. */
static void check_words(void)
{
    static const char *const keypad[3][16] = {
        { ",", "abc", "def", "Del", "ghi", "jkl", "mno", "ABC", "pqrs", "tuv", "wxyz", "123", ".?!", "space", "Done", "Clear" },
        { ",", "ABC", "DEF", "Del", "GHI", "JKL", "MNO", "abc", "PQRS", "TUV", "WXYZ", "123", ".?!", "space", "Done", "Clear" },
        { "1", "2", "3", "Del", "4", "5", "6", NULL, "7", "8", "9", "abc", "0", "space", "Done", "Clear" } };
    for (int i = 0; i < 3; ++i) {
        struct layout keys;
        open_tool(EDIT_TASK);
        if (i) press(i == 1 ? T9_CASE : T9_DIGITS);
        make_layout(&app, &keys);
        assert(keys.count == 16);
        for (int k = 0; k < 16; ++k) assert(!keypad[i][k] || !strcmp(keys.items[k].label, keypad[i][k]));
    }

    open_tool(WC_MAP); /* put together, then drawn */
    pin("Honolulu");
    assert(shows("Thu 29 Feb" DOT "2h behind Los Angeles\nThu 29 Feb" DOT "2h behind Los Angeles"));

    static const int bases[] = { 2, 10, 16 };
    open_tool(BINARY);
    for (int b = 0; b < 3; ++b)
        for (int d = 0; d < 16; ++d) {
            const char key[2] = { "0123456789ABCDEF"[d], 0 };
            app.extra.binary.base = bases[b];
            assert(d < bases[b] ? shows(key) : hides(key));
        }

    static const struct { int year, month, days; } months[] = { { 2026, 11, 31 }, { 2026, 1, 28 }, { 2028, 1, 29 } };
    open_tool(CALENDAR);
    for (int i = 0; i < 3; ++i) {
        app.year = months[i].year;
        app.month = months[i].month;
        for (int day = 0; day < 33; ++day) {
            char text[4];
            sprintf(text, "%d", day);
            assert(day && day <= months[i].days ? shows(text) : hides(text));
        }
    }

    static const struct { enum screen screen; int confirm; const char *asks; } questions[] = {
        { TASK_ACTIONS, CONFIRM_DELETE, "Delete Task?" }, { CAL_SETTINGS, CONFIRM_DISCONNECT, "Disconnect?" }, { EVENT_COUNTER, CONFIRM_RESET, "Reset Counter?" } };
    app_theme("[IPOD]\nTHEME=2\n", "", NULL, 12); /* Minimal's title is drawn letter by letter */
    for (int i = 0; i < 3; ++i) {
        open_tool(questions[i].screen);
        assert(hides(questions[i].asks));
        app.confirm = questions[i].confirm;
        for (int k = 0; k < 3; ++k) assert(k == i ? shows(questions[k].asks) : hides(questions[k].asks));
    }
    app_theme("", "", NULL, 12);
    for (int i = 0; i < 3; ++i) { /* there it stands in the middle of its box, which is in the middle of the screen */
        int left = 0, right = 0;
        open_tool(questions[i].screen);
        app.confirm = questions[i].confirm;
        draw();
        for (int x = POP_X + 2; x < POP_X + POP_W - 2; ++x)
            for (int y = pop_y() + 4; y < pop_y() + 4 + POP_ROW; ++y)
                if (shade(x, y) == POPUP.title) { left = left ? left : x; right = x; }
        assert(left && abs(left + right - (WIDTH - 1)) <= 6);
    }

    /* A task's name is the owner's; what stands around it is in the player's language, in the next picture too. */
    assert(!system("mkdir -p build/host/german && printf '[Q2POD]\\nLANG=de\\n' > build/host/german/config.ini && echo '#' > build/host/german/q2-lang-de.tsv"));
    static uint32_t english[WIDTH * HEIGHT];
    open_tool(EDIT_TASK);
    strcpy(app.draft, "Milk");
    draw();
    memcpy(english, pixels, sizeof english);
    assert(q2l_init("build/host/german", "lang"));
    draw();
    draw();
    int title = 0, done = 0;
    for (int i = 0; i < WIDTH * HEIGHT; ++i) {
        const int x = i / HEIGHT, y = HEIGHT - 1 - i % HEIGHT;
        title += y < LOOK.bar_h && pixels[i] != english[i];
        done += x >= 188 && x < 270 && y >= 245 && y < 293 && pixels[i] != english[i];
    }
    assert(title && done);
    q2l_init("build/host/no-such-folder", "lang");

    /* Six events are six lines between the title and the button for the next page. */
    open_tool(CAL_AGENDA);
    app.calendar_agenda_count = 7;
    for (int i = 0; i < 6; ++i) sprintf(app.calendar_agenda[i], "Event %d", i + 1);
    draw();
    int lines = 0;
    for (int y = LOOK.bar_h, was = 0; y < 274; ++y) {
        const int ink = drawn(0, y, WIDTH, 1);
        lines += ink && !was;
        was = ink;
    }
    assert(lines == 6);

    /* A name that fits on one line of the task's page stays on it: it ends at x=310, the row of actions begins at y=70. */
    open_tool(TASK_ACTIONS);
    app.task_count = 1;
    strcpy(app.tasks[0].text, "Buy milk, eggs and bread for Sunday");
    draw();
    assert(drawn(265, 38, 45, 24) > 20);
    assert(!drawn(318, 118, 20, 48)); /* its actions lead to no other page: no '>' at their end */
    /* However long it grows, the editor keeps its end in view, and the task's page all of it. */
    static const char name[] = "Buy bread and milk for the trip tomorrow, call the school about the outing, then book a table for six at the new place near the old station";
    for (int n = 1; n <= TASK_LENGTH && n < (int)sizeof name; ++n) {
        sprintf(app.draft, "%.*s", n, name);
        strcpy(app.tasks[0].text, app.draft);
        for (int page = 0; page < 2; ++page) {
            app.screen = page ? TASK_ACTIONS : EDIT_TASK;
            draw();
            assert(!strstr(spoken, GLYPH_ELLIPSIS "\n"));
        }
    }
}

/* A new task's name: the caret stands after the text, or a line under the letter that can still change. */
static int caret(void)
{
    for (int x = 20, y; x < 355; ++x) {
        for (y = 40; y < 58 && shade(x, y) == LOOK.lit; ++y) {}
        if (y == 58) return x;
    }
    return 0;
}
static void check_caret(void)
{
    static const int keys[] = { T9_ABC, T9_DEF, T9_GHI, T9_JKL, T9_MNO, T9_COMMA };
    open_tool(EDIT_TASK);
    now += T9_REPEAT_MS;
    draw();
    int was = caret();
    assert(was > 20 && was < 30);
    for (int i = 0; i < 6; ++i) {
        press(keys[i]);
        draw();
        assert(!caret() && shade(i ? was : 24, 60) == LOOK.lit); /* the line begins where the caret was */
        now += T9_REPEAT_MS + 1;
        draw();
        assert(caret() > was);
        was = caret();
    }
    /* A digit just typed is no letter to change: 5, then the letters of the same key. */
    static const int typed[] = { T9_CLEAR, T9_DIGITS, T9_JKL, T9_DIGITS, T9_JKL, T9_JKL };
    for (int i = 0; i < 6; ++i) press(typed[i]);
    assert(!strcmp(app.draft, "5k"));
}

/* Between the keys there is no place where a tap does nothing, and beside them it still does nothing. */
static void check_gaps(void)
{
    static const enum screen pads[] = { CALCULATOR, EDIT_TASK, CONVERTER, CURRENCY, METRONOME, BINARY, BINARY, BINARY };
    for (unsigned s = 0; s < sizeof pads / sizeof *pads; ++s) {
        struct layout l;
        open_tool(pads[s]);
        app.extra.binary.base = s == 5 ? 2 : s == 6 ? 10 : 16;
        make_layout(&app, &l);
        int first = l.count, left = WIDTH, right = 0, top = HEIGHT, bottom = 0;
        while (first && !is_card(&l.items[first - 1]) && l.items[first - 1].h > 24) --first; /* the keys come last */
        for (int i = first; i < l.count; ++i) {
            const struct button *b = &l.items[i];
            left = b->x < left ? b->x : left;
            top = b->y < top ? b->y : top;
            right = b->x + b->w > right ? b->x + b->w : right;
            bottom = b->y + b->h > bottom ? b->y + b->h : bottom;
            for (int x = b->x; x < b->x + b->w; ++x)
                for (int y = b->y; y < b->y + b->h; ++y) assert(hit(&l, x, y) == i);
        }
        assert(l.count - first >= 8);
        const struct button *last = &l.items[l.count - 1]; /* Calculator has nothing on its right */
        for (int x = left; x < right; ++x)
            for (int y = top; y < bottom; ++y)
                if (x < last->x + last->w || y < last->y - 4) assert(hit(&l, x, y) >= first);
        assert(hit(&l, left - 5, top) < 0 && hit(&l, right + 4, bottom - 1) < 0 && hit(&l, left, bottom + 4) < 0);
    }
    /* 7 ends at 96 and 8 begins at 102, 4 begins 5 px below 7; the numbers' cards end 12 px above. */
    open_tool(CONVERTER);
    tap(318, 193); /* AC */
    tap(98, 150);
    tap(100, 150);
    tap(50, 178);
    assert(!strcmp(app.extra.converter.entry, "784"));
    tap(50, 138);
    assert(!strcmp(app.extra.converter.entry, "784") && !app.tool_edit);
}

/* Every page has one margin: its rows begin at 14 or end at 360, only a few buttons stand in the middle, and nothing is drawn beside them. */
static void check_margins(void)
{
    static const struct { enum screen screen; int kind; } pages[] = { { STOPWATCH, 0 }, { STOPWATCH, 1 }, { STOPWATCH, 2 }, { COUNTDOWN, 0 }, { COUNTDOWN, 1 }, { CALENDAR, 0 },
        { CAL_AGENDA, 0 }, { EDIT_TASK, 0 }, { CALCULATOR, 0 }, { CONVERTER, 0 }, { CURRENCY, 0 }, { METRONOME, 0 }, { POMODORO, 0 }, { RANDOMIZER, RANDOM_NUMBER },
        { RANDOMIZER, RANDOM_DICE }, { RANDOMIZER, RANDOM_COIN }, { DATE_CALC, 0 }, { ENGINEERING, ENG_OHM }, { ENGINEERING, ENG_DIVIDER }, { ENGINEERING, ENG_BATTERY },
        { EVENT_COUNTER, 0 }, { BINARY, 2 }, { BINARY, 10 }, { BINARY, 16 }, { RINGTONE, 0 } };
    for (unsigned p = 0; p < sizeof pages / sizeof *pages; ++p) {
        struct layout l;
        int left = WIDTH, right = 0;
        open_tool(pages[p].screen);
        clip_at(20, 10, 120);
        app.stopwatch_mode = pages[p].kind;
        app.timer_started = pages[p].kind; /* with its bar */
        app.lap_count = 3;
        app.calendar_page = 1;
        app.calendar_agenda_count = 13;
        app.extra.random.kind = pages[p].kind;
        app.extra.engineering.mode = pages[p].kind;
        app.extra.binary.base = pages[p].kind;
        make_layout(&app, &l);
        for (int i = 0; i < l.count; ++i) {
            const struct button *b = &l.items[i];
            if ((app.screen == COUNTDOWN && b->code < 3) || (app.screen == CALENDAR && b->code > 100)) continue; /* a wheel's column, a day */
            int from = b->x, to = b->x + b->w, next = WIDTH;
            for (int k = 0; k < l.count; ++k) {
                const struct button *other = &l.items[k];
                if (other->y != b->y) continue;
                if (other->x < from) from = other->x;
                if (other->x + other->w > to) to = other->x + other->w;
                if (other->x > b->x && other->x < next) next = other->x;
            }
            assert(from == 14 || to == 361 || (abs(from + to - WIDTH) <= 1 && to - from <= 303));
            assert(next - b->x - b->w >= (app.screen == RANDOMIZER || app.screen == ENGINEERING ? 1 : 5)); /* their tabs share a bar */
            left = from < left ? from : left;
            right = to > right ? to : right;
        }
        assert(app.screen == RINGTONE || (left == 14 && right == 361));
        draw();
        assert(!drawn(0, 31, 14, HEIGHT - 31) && !drawn(361, 31, 14, HEIGHT - 31));
        assert(drawn(14, 31, 1, HEIGHT - 31) && drawn(360, 31, 1, HEIGHT - 31));
    }
}

/* Any order of touches, keys and wheel turns, on every screen: the values stay in their limits. */
static void check_anything(void)
{
    static const enum screen screens[] = { COUNTDOWN, RINGTONE, WC_MAP, WC_DETAIL, WORLD_CLOCK, CALENDAR, CAL_AGENDA, STOPWATCH, CONVERTER, POMODORO,
                                           RANDOMIZER, DATE_CALC, ENGINEERING, EVENT_COUNTER, BINARY, CURRENCY, METRONOME };
    uint32_t seed = 20261221;
    for (unsigned s = 0; s < sizeof screens / sizeof *screens; ++s) {
        open_tool(screens[s]);
        clip_at(3, 10, 5 + (int)s * 60);
        app.clip_length = app.clip_duration < 10 ? 5 : 10;
        app.clip_start = 0;
        set_today(&app, &today);
        for (int i = 0; i < 20000; ++i) {
            seed = seed * 1664525 + 1013904223;
            unsigned r = seed >> 8;
            char message[32];
            if (r % 4 < 2) sprintf(message, "t %c %d %d", "dum"[r / 4 % 3], (int)(r / 16 % 380) - 2, (int)(r / 7919 % 325) - 2);
            else if (r % 4 == 2) sprintf(message, "w %d", (int)(r / 16 % 400) - 200);
            else sprintf(message, "k u %d", r / 16 % 9 ? 218 : 170);
            does(message);
            now += r % 1000;
            const CountdownState *t = &app.extra.countdown;
            assert(t->remaining_ms >= 0 && t->remaining_ms < 86400000 && t->preset_ms >= 0 && t->preset_ms < 86400000);
            assert(app.clip_length >= 5 && app.clip_length <= 30 && app.clip_start >= 0 && app.clip_start + app.clip_length <= app.clip_duration);
            assert(app.wc_map >= 0 && app.wc_map < WC_MAP_COUNT && app.wc_count <= 64 && app.month >= 0 && app.month < 12 && app.calendar_page >= 0);
            const ExtraTools *x = &app.extra;
            assert(x->pomo.work_minutes >= 1 && x->pomo.work_minutes <= 99 && x->pomo.break_minutes >= 1 && x->pomo.break_minutes <= 60);
            assert(x->pomo.remaining_ms >= 0 && x->pomo.remaining_ms <= 99 * 60000);
            assert(x->random.lo >= 0 && x->random.lo <= x->random.hi && x->random.hi <= RANDOM_LIMIT);
            assert(x->converter.kind >= 0 && *converter_unit(&x->converter, false) && *converter_unit(&x->converter, true));
            assert(x->binary.value <= 0xffff && x->counter.selected >= 0 && x->counter.selected < 4 && app.focus >= 0);
            assert(app.currency.keys.from >= 0 && app.currency.keys.from < currency_count() && app.currency.keys.to >= 0 && app.currency.keys.to < currency_count());
            assert(strlen(app.currency.keys.entry) < sizeof app.currency.keys.entry);
            assert(app.list_top >= 0 && (!list_screen(&app) || app.list_top < list_rows(&app)));
            if (i % 64) continue;
            draw();
            /* Every button is on the screen, and none on another. */
            struct layout l;
            make_layout(&app, &l);
            for (int k = 0; !list_screen(&app) && k < l.count; ++k) {
                const struct button *b = &l.items[k];
                assert(b->x >= 0 && b->y >= 0 && b->x + b->w <= WIDTH && b->y + b->h <= HEIGHT);
                for (const struct button *c = l.items; c < b; ++c) assert(c->x + c->w <= b->x || b->x + b->w <= c->x || c->y + c->h <= b->y || b->y + b->h <= c->y);
            }
        }
    }
}

int main(void)
{
    app_theme("", "", NULL, 12);
    check_timer();
    check_silent_timer();
    check_clip();
    check_remove();
    check_map();
    check_map_picture();
    check_times();
    check_land();
    check_letters();
    check_rows();
    check_add_zone();
    check_unread();
    check_refused();
    check_full();
    check_calendar();
    check_calendar_steps();
    check_cards();
    check_engineering();
    check_more();
    check_battery();
    check_edges();
    check_double_tap();
    check_antarctica();
    check_currency();
    check_shapes();
    check_headings();
    check_marks();
    check_touched("[IPOD]\nTHEME=1\n");
    check_touched("[IPOD]\nTHEME=2\nLIGHT=1\n");
    check_touched("[IPOD]\nTHEME=3\n");
    check_touched("");
    check_key_tones();
    check_main_button();
    check_turned_by_finger();
    check_places();
    check_words();
    check_caret();
    check_gaps();
    check_margins();
    check_anything();
    puts("Tool screen checks passed");
    return 0;
}
