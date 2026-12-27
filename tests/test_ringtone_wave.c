/* SPDX-License-Identifier: GPL-3.0-only
 * Opening a song in the ringtone editor decodes all of it into /tmp, which is the player's memory
 * (128 MB, no swap). Runs the real loader with a stand-in for ffmpeg that writes what it is asked for.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { DAY = 86400, MEMORY = 16000000 };
static const char *says;  /* the length in the song's header */
static int64_t holds;     /* the seconds of sound it really has */
static int64_t largest;   /* the most bytes the loader left in /tmp */
static char raw_name[128];

static char *test_realpath(const char *path, char *out) { return strcpy(out, path); }
static int test_stat(const char *path, struct stat *st)
{
    (void)path;
    memset(st, 0, sizeof *st);
    st->st_mode = S_IFREG;
    st->st_size = 1000;
    return 0;
}
static FILE *test_fopen(const char *path, const char *mode)
{
    if (!strncmp(path, "/mnt/mmc", 8)) return NULL; /* nothing saved on the card */
    struct stat st;
    if (!stat(path, &st) && st.st_size > largest) largest = st.st_size;
    snprintf(raw_name, sizeof raw_name, "%s", path);
    return fopen(path, mode);
}
/* Mono 16 bit samples at the asked rate, silent but for one loud one in the middle of the song. */
static int test_exec(const char *path, char *const args[])
{
    (void)path;
    int64_t limit = INT64_MAX, rate = 0;
    const char *out = NULL, *filter = "";
    for (int i = 1; args[i]; ++i) {
        if (!strcmp(args[i], "-fs")) limit = atoll(args[i + 1]);
        if (!strcmp(args[i], "-ar")) rate = atoll(args[i + 1]);
        if (!strcmp(args[i], "-af")) filter = args[i + 1];
        if (!strcmp(args[i], "-i") && (i < 3 || strcmp(args[i - 2], "-format_whitelist"))) _exit(1); /* any file, not only a song */
        out = args[i];
    }
    if (!rate) { /* only asked about the song */
        dprintf(STDERR_FILENO, "  Duration: %s, start: 0.000000, bitrate: 64 kb/s\n", says);
        _exit(1);
    }
    char quick[64]; /* the short filter, once: FFmpeg would put its long one behind it for another rate */
    snprintf(quick, sizeof quick, "aresample=%d:filter_size=1", (int)rate);
    if (strcmp(filter, quick)) _exit(1);
    int64_t bytes = holds * rate * 2, loud = holds * rate / 2 * 2;
    if (bytes > limit) bytes = limit;
    FILE *file = fopen(out, "wb");
    int16_t peak = -32768;
    if (!file || ftruncate(fileno(file), bytes)) _exit(1);
    if (loud < bytes && (fseek(file, loud, SEEK_SET) || fwrite(&peak, sizeof peak, 1, file) != 1)) _exit(1);
    _exit(fclose(file) ? 1 : 0);
}
#define realpath test_realpath
#define stat(path, st) test_stat(path, st)
#define fopen test_fopen
#define execv test_exec
#include "../src/browse.c"
#undef stat

static struct app app;
static void load(const char *header, int64_t seconds)
{
    memset(&app, 0, sizeof app);
    says = header;
    holds = seconds;
    largest = 0;
    assert(ringtone_load(&app, "/mnt/mmc/Music/song.mp3"));
    assert(app.clip_status == 0 && app.clip_wave_ready);
    assert(access(raw_name, F_OK)); /* and nothing stays behind */
}
/* The one loud bar, or -1 for none. */
static int loud_bar(void)
{
    int bar = -1;
    for (int i = 0; i < 320; ++i)
        if (app.clip_wave[i]) {
            assert(bar < 0 && app.clip_wave[i] == 255);
            bar = i;
        }
    return bar;
}

int main(void)
{
    /* Songs, and a two hour mix, are decoded whole. */
    load("00:03:30.00", 210);
    assert(app.clip_duration == 210 && largest == 420000 && loud_bar() == 160);
    load("02:00:00.00", 7200);
    assert(largest == 14400000 && loud_bar() == 160);

    /* The longest song the editor takes, and a short header on a very long file. */
    load("24:00:00.00", DAY);
    assert(app.clip_duration == DAY && largest > 0 && largest <= MEMORY);
    load("00:00:10.00", DAY);
    assert(app.clip_duration == 10 && largest > 0 && largest <= MEMORY);

    puts("Ringtone waveform checks passed");
    return 0;
}
