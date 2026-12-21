/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <assert.h>
#include <string.h>
#include <unistd.h>

static int failure;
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

#define pipe test_pipe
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
