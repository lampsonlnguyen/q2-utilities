/* SPDX-License-Identifier: GPL-3.0-only
 * Opening a song in the ringtone editor decodes all of it, and keeps only the waveform's bars: /tmp is the player's memory
 * (128 MB, no swap). Runs the real loader with a stand-in for ffmpeg that writes what it is asked for.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum { DAY = 86400, MOST = 16000000 };
static const char *says;  /* the length in the song's header */
static int64_t holds;     /* the seconds of sound it really has */
static int hangs;         /* 1: as it looks at the song, 2: in the middle of the sound */
static bool damaged;      /* it fails after half of the sound */
static bool late;         /* the loader looks only once all is written */
static int keys[2];       /* the editor's input, and where a press goes in */
static void press(const char *message) { assert(send(keys[1], message, strlen(message), 0) > 0); }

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
    assert(!strncmp(path, "/mnt/mmc", 8)); /* nothing is written to /tmp */
    return fopen("/dev/null/none", mode);  /* and nothing is saved on the card */
}
static int test_poll(struct pollfd *p, nfds_t n, int ms)
{
    if (late) usleep(100000);
    return poll(p, n, ms);
}
/* Mono 16 bit samples at the asked rate, no more than a hiss but for one loud one in the middle of the song. */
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
        if (hangs == 1) press("k u 170");
        while (hangs == 1) pause();
        dprintf(STDERR_FILENO, "  Duration: %s, start: 0.000000, bitrate: 64 kb/s\n", says);
        _exit(1);
    }
    char quick[64]; /* the short filter, once: FFmpeg would put its long one behind it for another rate */
    snprintf(quick, sizeof quick, "aresample=%d:filter_size=1", (int)rate);
    if (strcmp(filter, quick)) _exit(1);
    int64_t bytes = holds * rate * 2, loud = holds * rate / 2 * 2;
    if (limit > MOST || strcmp(out, "pipe:1")) _exit(1);
    if (bytes > limit) bytes = limit;
    for (int64_t at = 0; at < bytes;) { /* in pieces that end in the middle of a sample */
        char piece[32767];
        int64_t n = bytes - at < (int64_t)sizeof piece ? bytes - at : (int64_t)sizeof piece;
        for (int64_t i = 0; i < n; ++i) piece[i] = (at + i) % 2 || loud >= bytes ? 0 : 100; /* loud with its halves the wrong way round */
        if (loud >= at && loud < at + n) piece[loud - at] = 0;
        if (loud + 1 >= at && loud + 1 < at + n) piece[loud + 1 - at] = (char)0x80; /* -32768 */
        if (write(STDOUT_FILENO, piece, (size_t)n) != n) _exit(1);
        if (!at) usleep(50000); /* so that the loader comes to the end of a piece */
        at += n;
        if (damaged && at >= bytes / 2) _exit(1);
        if (hangs < 2 || at < bytes / 2) continue;
        press("k u 170");
        for (;;) pause();
    }
    _exit(0);
}
#define realpath test_realpath
#define stat(path, st) test_stat(path, st)
#define fopen test_fopen
#define execv test_exec
#define poll(p, n, ms) test_poll(p, n, ms)
#include "../src/browse.c"
#undef stat

static struct app app;
static void load(const char *header, int64_t seconds)
{
    memset(&app, 0, sizeof app);
    says = header;
    holds = seconds;
    assert(ringtone_load(&app, "/mnt/mmc/Music/song.mp3"));
    assert(app.clip_status == 0 && app.clip_wave_ready);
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

/* Return closes the editor at once, whatever FFmpeg is doing; no other key does. */
static void check_return(void)
{
    assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, keys));
    says = "00:03:30.00";
    holds = 210;
    for (hangs = 2; hangs >= 0; --hangs) {
        press("t d 280 270");
        press("w 28");
        press("k d 170");
        press("k u 1700");
        press("k u 218");
        memset(&app, 0, sizeof app);
        app.clip_keys = keys[0];
        alarm(20); /* FFmpeg would have two minutes */
        assert(ringtone_load(&app, "/mnt/mmc/Music/song.mp3") == (hangs != 1));
        alarm(0);
        assert(app.quit == (hangs > 0) && app.clip_wave_ready == !hangs && waitpid(-1, NULL, 0) < 0);
        char left[16];
        while (recv(keys[0], left, sizeof left, MSG_DONTWAIT) > 0) {}
    }
    assert(loud_bar() == 160);
    close(keys[0]);
    close(keys[1]);
}

int main(void)
{
    /* Songs, and a two hour mix, are decoded whole. */
    load("00:03:30.00", 210);
    assert(app.clip_duration == 210 && loud_bar() == 160);
    load("02:00:00.00", 7200);
    assert(loud_bar() == 160);

    /* The longest song the editor takes, and a short header on a very long file: not to their middle. */
    load("24:00:00.00", DAY);
    assert(app.clip_duration == DAY && loud_bar() == -1);
    load("00:00:10.00", DAY);
    assert(app.clip_duration == 10 && loud_bar() == -1);
    check_return();

    /* What is still in the pipe when FFmpeg has ended counts too. */
    late = true;
    load("00:00:20.00", 20);
    assert(loud_bar() == 160);
    late = false;
    /* A song that breaks off has no waveform, and the page says so. */
    damaged = true;
    says = "00:03:30.00";
    holds = 210;
    memset(&app, 0, sizeof app);
    assert(ringtone_load(&app, "/mnt/mmc/Music/song.mp3") && app.clip_status == -1 && !app.clip_wave_ready);
    damaged = false;

    puts("Ringtone waveform checks passed");
    return 0;
}
