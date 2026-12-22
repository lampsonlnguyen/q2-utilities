/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <assert.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

static int failure, late; /* late: nothing is read before FFmpeg has ended */
static const char *diagnostic;

static int test_pipe(int fd[2]) { return failure == 1 ? -1 : pipe(fd); }
static pid_t test_fork(void) { return failure == 2 ? -1 : fork(); }
static int test_exec(const char *path, char *const args[])
{
    (void)path;
    (void)args;
    size_t n = strlen(diagnostic);
    _exit(write(STDERR_FILENO, diagnostic, n) == (ssize_t)n ? 1 : 127);
}

static int test_poll(struct pollfd *p, nfds_t n, int ms)
{
    return late ? usleep(1000), 0 : poll(p, n, ms);
}

#define pipe test_pipe
#define poll test_poll
#define fork test_fork
#define execv test_exec
#include "../src/browse.c"

int main(void)
{
    char *args[] = {"ffmpeg", NULL};
    for (failure = 1; failure <= 2; ++failure) {
        char log[32] = "Unknown encoder";
        assert(ffmpeg(args, log, sizeof log) == -1 && !log[0]);
        assert(song_length("song.flac") == 0);
    }
    failure = 0;
    /* The real pipe reader gets a nonzero probe exit, just as with -i alone. */
    diagnostic = "Input #0, from 'Duration: 00:00:06.flac':\n"
                 "    comment : Duration: 00:00:08\n"
                 "  Duration: 01:02:03.95, start: 0.000000, bitrate: 192 kb/s\n";
    assert(song_length("song.flac") == 3723);
    diagnostic = "  Duration: 24:00:00.00\n";
    assert(song_length("song.flac") == 86400);
    diagnostic = "  Duration: 00:00:05.01, start: 0\n";
    assert(song_length("song.flac") == 5);
    /* FFmpeg prints the tags of FLAC, MP3 and M4A before the length, those of Ogg and Opus after it. */
    static const char lyric[] = "                    : [01:02.03]  Duration: 00:00:08, said the clock, and then it rang\n";
    static char report[65536];
    for (int at = 0; at <= 400; at += 400) { /* the line that has the length */
        char *end = report;
        for (int i = 0; i <= 400; ++i)
            end = stpcpy(end, i == at ? "  Duration: 00:03:20.05, start: 0.000000, bitrate: 900 kb/s\n" : lyric);
        diagnostic = report;
        assert(song_length("song.flac") == 200);
    }
    /* What there is no room for is left out, wherever in a read the room ends. The pipe holds the whole report, so it
     * can also all be read after FFmpeg has ended. */
    char log[1026];
    for (late = 0; late < 2; ++late) {
        assert(song_length("song.flac") == 200);
        for (size_t size = 1024; size <= sizeof log; ++size)
            assert(ffmpeg(args, log, size) == 1 && strlen(log) == size - 1 && !strncmp(log, report, size - 1));
    }
    late = 0;
    diagnostic = "\n"; /* FFmpeg ends the last line of a tag with a write of its own. */
    assert(ffmpeg(args, log, sizeof log) == 1 && !strcmp(log, diagnostic));
    const char *invalid[] = {
        "    comment : Duration: 00:00:08\n", "  Duration: N/A\n",
        "  Duration: 00:60:00\n", "  Duration: 00:00:60\n",
        "  Duration: 24:00:01\n", "  Duration: 00:01:10.\n",
        "  Duration: 00:01:10x\n", "  Duration: 00:01:1",
    };
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        diagnostic = invalid[i];
        assert(song_length("song.flac") == 0);
    }
    puts("Ringtone duration and startup checks passed");
    return 0;
}
