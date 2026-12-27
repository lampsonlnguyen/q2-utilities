/* SPDX-License-Identifier: GPL-3.0-only
 * The part of a song that is chosen in the Ringtone Editor is the part that is seen, heard and saved. The user's keys and
 * finger (app.c) and the work on the files (browse.c) run together here, on a scratch card. Only FFmpeg is a stand-in: its
 * songs are silent but for the seconds a check makes loud, and its clips say which part of which song they are.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static char root[] = "/tmp/q2-ringtone-part-XXXXXX";
static int seconds, hundredths;                       /* the song's length */
static struct { int second, strength; } loud[2];      /* 0: that one is silent too */

static const char *at(const char *path)
{
    static char ring[4][PATH_MAX];
    static unsigned next;
    char *out = ring[next++ % 4];
    bool ours = !strncmp(path, "/mnt/mmc", 8) || !strncmp(path, "/tmp/q2-utilities", 17);
    assert(snprintf(out, sizeof ring[0], "%s%s", ours ? root : "", path) < (int)sizeof ring[0]);
    return out;
}
static FILE *card_fopen(const char *path, const char *mode) { return fopen(at(path), mode); }
static int card_rename(const char *from, const char *to) { return rename(at(from), at(to)); }
static int card_unlink(const char *path) { return unlink(at(path)); }
static int card_access(const char *path, int mode) { return access(at(path), mode); }
static int card_stat(const char *path, struct stat *st) { return stat(at(path), st); }
static char *card_realpath(const char *path, char *out)
{
    char real[PATH_MAX];
    return realpath(at(path), real) && !strncmp(real, root, strlen(root)) ? strcpy(out, real + strlen(root)) : NULL;
}
static int fake_ffmpeg(const char *path, char *const args[])
{
    (void)path;
    assert(!strcmp(args[1], "-max_pixels") && !strcmp(args[2], "1") && !strcmp(args[3], "-nostdin")); /* before the song: it is for what is read */
    const char *song = "", *start = NULL, *length = "", *out = "";
    int rate = 0;
    for (int i = 1; args[i]; ++i) {
        if (!strcmp(args[i], "-i")) song = args[i + 1];
        if (!strcmp(args[i], "-ss")) start = args[i + 1];
        if (!strcmp(args[i], "-t")) length = args[i + 1];
        if (!strcmp(args[i], "-ar")) rate = atoi(args[i + 1]);
        out = args[i];
    }
    if (!rate) { /* only asked about the song */
        dprintf(STDERR_FILENO, "  Duration: %02d:%02d:%02d.%02d, start: 0.000000, bitrate: 128 kb/s\n",
                seconds / 3600, seconds / 60 % 60, seconds % 60, hundredths);
        _exit(1);
    }
    if (start) {
        FILE *file = fopen(at(out), "wb");
        assert(file);
        fprintf(file, "%s %s %s\n", song, start, length);
        assert(!fflush(file) && !ftruncate(fileno(file), 100000)); /* more than a second of sound */
        _exit(fclose(file) ? 1 : 0);
    }
    assert(!strcmp(out, "pipe:1"));
    for (int second = 0; second < seconds; ++second) { /* 16 bit mono */
        int16_t sample = 0;
        for (int k = 0; k < 2; ++k)
            if (second == loud[k].second && loud[k].strength) sample = (int16_t)loud[k].strength;
        for (int i = 0; i < rate; ++i) fwrite(&sample, sizeof sample, 1, stdout);
    }
    _exit(fflush(stdout) ? 1 : 0);
}
#define fopen card_fopen
#define rename card_rename
#define unlink card_unlink
#define access card_access
#define stat(path, st) card_stat(path, st)
#define realpath card_realpath
#define execv fake_ffmpeg
#include "../src/browse.c"
#undef fopen
#undef rename
#undef unlink
#undef access
#undef stat
#undef realpath
#undef execv

#define ONE CARD "/Music/one.mp3"
#define TWO CARD "/Music/two.mp3"
#define CENTRE_PRESS "k u 218"

static struct app app;
static int64_t now;
static const struct tm today = { .tm_year = 126, .tm_mon = 11, .tm_mday = 25, .tm_hour = 10 };
static void does(const char *message) { app_input(&app, message, now += 1000, &today); }
static void turn(int steps)
{
    for (int i = 0; i < abs(steps); ++i) does(steps > 0 ? "w -28" : "w 28");
}
static void tap(int x, int y)
{
    char message[32];
    for (int up = 0; up < 2; ++up) {
        snprintf(message, sizeof message, "t %c %d %d", "du"[up], x, y);
        does(message);
    }
}
static void song_of(int whole, int rest) { seconds = whole; hundredths = rest; }
/* As the program opens the editor: with the song chosen in the menu, or for Edit Ringtone without one. */
static void open_song(const char *song)
{
    app_init(&app, "/nowhere/tasks.tsv");
    app_open_tool(&app, RINGTONE);
    assert(ringtone_load(&app, song));
}
/* The wheel's places: the part itself, its start, its end, Preview and Save. */
enum { PART, START, END, HEAR, SAVE };
static void go(int place) { turn(-SAVE); turn(place); }
static void change(int place, int by)
{
    go(place);
    does(CENTRE_PRESS);
    turn(by);
    does(CENTRE_PRESS);
}
static bool press(int place)
{
    go(place);
    does(CENTRE_PRESS);
    assert(app.clip_request == (place == SAVE ? 2 : 1));
    bool ok = ringtone_apply(&app, place == SAVE);
    app.clip_request = 0;
    return ok;
}
static void line_of(const char *path, char line[PATH_MAX])
{
    FILE *file = fopen(at(path), "r");
    assert(file && fgets(line, PATH_MAX, file) && !fclose(file));
    line[strcspn(line, "\n")] = 0;
}
/* What Q2 Pod plays now that it was asked to: the request names a list, and the list a clip. */
static bool plays(const char *song, int start, int length)
{
    char line[PATH_MAX], clip[PATH_MAX], want[PATH_MAX];
    line_of(PLAY, line);
    assert(!unlink(at(PLAY)) && strchr(line, ' '));
    line_of(strchr(line, ' ') + 1, clip);
    line_of(clip, line);
    snprintf(want, sizeof want, "%s %d %d", song, start, length);
    if (!strcmp(line, want)) return true;
    fprintf(stderr, "plays: %s\nchosen: %s\n", line, want);
    return false;
}
static bool part(int start, int length) { return app.clip_start == start && app.clip_length == length; }

static void check_heard(void)
{
    song_of(200, 0);
    open_song(ONE);
    change(PART, 17);
    change(END, -2);
    assert(part(17, 8) && press(HEAR) && plays(ONE, 17, 8));
    change(PART, 6); /* the preview from before is still on the card */
    assert(press(HEAR) && plays(ONE, 23, 8));
    change(START, -4);
    assert(press(HEAR) && plays(ONE, 19, 12));
    assert(press(SAVE) && alarm_play() && plays(ONE, 19, 12));

    /* Listening to another song leaves the timer's ringtone, and what Edit Ringtone opens, as they were. */
    open_song(TWO);
    assert(part(0, 10));
    change(PART, 40);
    change(END, 15);
    assert(press(HEAR) && plays(TWO, 40, 25));
    assert(alarm_play() && plays(ONE, 19, 12));
    open_song(NULL);
    assert(!strcmp(app.clip_path, ONE) && part(19, 12) && press(HEAR) && plays(ONE, 19, 12));
    open_song(TWO);
    assert(part(0, 10) && press(SAVE) && alarm_play() && plays(TWO, 0, 10));

    /* Version 1.4.5 kept only where the part starts: it was always ten seconds long. */
    FILE *file = fopen(at(OFFSET), "w");
    assert(file && fputs("42", file) >= 0 && !fclose(file));
    open_song(NULL);
    assert(part(42, 10));
}

/* A bell of a few seconds is a ringtone like any other: all of it is chosen, and there is nothing to move. */
static void check_short(void)
{
    static const int lengths[][2] = {{5, 0}, {7, 50}, {9, 99}, {10, 0}};
    for (unsigned i = 0; i < sizeof lengths / sizeof *lengths; ++i) {
        int whole = lengths[i][0];
        song_of(whole, lengths[i][1]);
        card_unlink(SONG_FILE); /* or the part that was saved before is the one it opens with */
        open_song(ONE);
        assert(part(0, whole));
        change(PART, 3);
        change(END, 3);
        assert(part(0, whole) && press(HEAR) && plays(ONE, 0, whole));
        assert(press(SAVE) && alarm_play() && plays(ONE, 0, whole));
        open_song(NULL);
        assert(part(0, whole));
    }

    /* The song's file was replaced by a shorter one: the part that was saved moves back into it, and is cut only then. */
    song_of(200, 0);
    open_song(ONE);
    change(PART, 42);
    change(END, 2);
    assert(part(42, 12) && press(SAVE));
    song_of(50, 0);
    open_song(NULL);
    assert(part(38, 12) && press(HEAR) && plays(ONE, 38, 12));
    song_of(8, 0);
    open_song(NULL);
    assert(part(0, 8) && press(HEAR) && plays(ONE, 0, 8));
}

/* The picture of the song: how much of it is in each column, above the plain bar it is drawn on. */
enum { TOP = 87, BOTTOM = 199 };
static uint32_t plain[WIDTH * HEIGHT], picture[WIDTH * HEIGHT];
static int column[WIDTH];
static void look(void)
{
    assert(app.clip_wave_ready);
    app.clip_wave_ready = false;
    app_draw(&app, plain, HEIGHT, now, 0, &today);
    app.clip_wave_ready = true;
    app_draw(&app, picture, HEIGHT, now, 0, &today);
    for (int x = 0; x < WIDTH; ++x) {
        column[x] = 0;
        for (int y = TOP; y < BOTTOM; ++y)
            column[x] += picture[x * HEIGHT + HEIGHT - 1 - y] != plain[x * HEIGHT + HEIGHT - 1 - y];
    }
}
/* The middle of the tallest bars. */
static int tallest(void)
{
    int first = 0, last = 0;
    for (int x = 0; x < WIDTH; ++x) {
        if (column[x] > column[first]) first = x;
        if (column[x] >= column[last]) last = x;
    }
    return (first + last) / 2;
}
static void check_seen(void)
{
    /* Whoever puts a finger on the loudest place gets a part with that sound in it, wherever it is, but for a finger on a handle. */
    card_unlink(SONG_FILE); /* no part is saved */
    song_of(60, 0);
    for (int second = 0; second < 60; ++second) {
        loud[0].second = second;
        loud[0].strength = 20000;
        open_song(ONE);
        look();
        int x = tallest();
        tap(x, (TOP + BOTTOM) / 2);
        /* Tapping either grip selects it without changing the part. */
        if (abs(x - (20 + 335 * 10 / 60)) <= 8) { assert(app.clip_focus == 2 && part(0, 10)); continue; }
        if (abs(x - 20) <= 8) { assert(!second && app.clip_focus == 1 && part(0, 10)); continue; }
        assert(app.clip_start <= second && second + 1 <= app.clip_start + app.clip_length);
    }

    /* A quiet recording has the same picture as a loud one, and in both the louder place is the taller. */
    static uint32_t quiet[WIDTH * HEIGHT];
    loud[0].second = 20;
    loud[1].second = 50;
    for (int k = 0; k < 2; ++k) {
        loud[0].strength = k ? 15000 : 500;
        loud[1].strength = k ? 30000 : 1000;
        open_song(ONE);
        look();
        if (!k) memcpy(quiet, picture, sizeof quiet);
    }
    assert(!memcmp(quiet, picture, sizeof quiet));
    int height[2] = { 0, 0 }; /* of the tallest bar in each half */
    for (int x = 0; x < WIDTH; ++x)
        if (column[x] > height[x > WIDTH / 2]) height[x > WIDTH / 2] = column[x];
    assert(height[0] * 10 > height[1] * 4 && height[0] * 10 < height[1] * 6);
}

int main(void)
{
    static const char *const folders[] = {"/mnt", CARD, CARD "/Music", CARD "/.utilities", "/tmp"};
    char command[128];
    assert(mkdtemp(root));
    for (unsigned i = 0; i < sizeof folders / sizeof *folders; ++i) {
        snprintf(command, sizeof command, "%s%s", root, folders[i]);
        assert(!mkdir(command, 0755));
    }
    for (int i = 0; i < 2; ++i) {
        FILE *song = fopen(at(i ? TWO : ONE), "w");
        assert(song && !fclose(song));
    }
    app_theme("", "", NULL, 12);
    check_heard();
    check_short();
    check_seen();
    snprintf(command, sizeof command, "rm -rf '%s'", root);
    assert(!system(command));
    puts("Ringtone part checks passed");
    return 0;
}
