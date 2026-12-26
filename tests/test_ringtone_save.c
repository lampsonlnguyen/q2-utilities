/* SPDX-License-Identifier: GPL-3.0-only
 * Saving a ringtone replaces three files: the clip, its song and its start.
 * Runs the real save code on a scratch card and refuses one step at a time. A power cut can empty a
 * file that took its place on the card before its text was written out, so none may.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static char root[PATH_MAX];
static const char *full;   /* writing a file with this in its name finds the card full */
static const char *stuck;  /* nothing can be renamed onto a file with this name */
static int encoder;        /* the encoder's exit status; -1: killed after it has written */
static int slow_ms;        /* how long each run of it takes */
static bool endless;       /* its times stand still: it goes on until it is stopped by size */
static int running = -1;   /* a pipe that says when it has begun */
static const char *mp3_encoder = "libmp3lame"; /* the one it was built with: the Q2's own has none */

/* After so many steps that change the card the power goes, or no more can be written, or one step is refused. */
enum { CUT = 1, FULL, REFUSED };
static int trouble, steps;
static bool fails(bool writes)
{
    bool now = trouble && steps-- < 1;
    if (now && trouble == CUT) _exit(9);
    return now && (trouble == FULL ? writes : steps == -1);
}

static const char *at(const char *path)
{
    static char ring[4][PATH_MAX + 64];
    static unsigned next;
    char *out = ring[next++ % 4];
    bool card = !strncmp(path, "/mnt/mmc", 8) || !strncmp(path, "/tmp/q2-", 8);
    snprintf(out, sizeof ring[0], "%s%s", card ? root : "", path);
    return out;
}
static FILE *card_fopen(const char *path, const char *mode)
{
    if (*mode == 'w' && (fails(true) || (full && strstr(path, full)))) {
        FILE *empty = fopen(at(path), mode); /* the name fits, the text does not */
        assert(empty && !fclose(empty));
        return fopen("/dev/full", mode);
    }
    return fopen(at(path), mode);
}
/* The files written out to the card, by number; a deleted file's number is used again. */
static ino_t flushed_files[64];
static bool flushed_file(ino_t file, ino_t now)
{
    for (unsigned i = 0; i < 64; ++i)
        if (flushed_files[i] == file) {
            flushed_files[i] = now;
            return true;
        }
    return false;
}
static char written[4096]; /* what was written out to the card, renamed and removed, in turn */
static void note(const char *what) { size_t n = strlen(written); snprintf(written + n, sizeof written - n, "%s", what); }
int card_fsync(int fd)
{
    struct stat st;
    char link[32], path[PATH_MAX] = "";
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    assert(readlink(link, path, sizeof path - 1) > 0);
    note(strrchr(path, '/'));
    assert(!fstat(fd, &st) && (flushed_file(st.st_ino, st.st_ino) || flushed_file(0, st.st_ino)));
    return fails(false) || (stuck && !strcmp(stuck, "fsync")) ? (errno = EIO, -1) : fsync(fd);
}
static int card_rename(const char *from, const char *to)
{
    struct stat st;
    if (!strncmp(to, "/mnt/mmc", 8) && !strstr(to, "preview"))
        assert(!stat(at(from), &st) && flushed_file(st.st_ino, st.st_ino));
    if (!stat(at(to), &st)) flushed_file(st.st_ino, 0);
    if (fails(false) || (stuck && !strcmp(strrchr(to, '/') + 1, stuck))) {
        errno = EIO;
        return -1;
    }
    char source[PATH_MAX + 64];
    snprintf(source, sizeof source, "%s", at(from));
    note(" renamed");
    return rename(source, at(to));
}
static int card_unlink(const char *path)
{
    struct stat st;
    if (!stat(at(path), &st)) flushed_file(st.st_ino, 0);
    if (fails(false)) return -1;
    int gone = unlink(at(path));
    if (!gone) note(" removed");
    return gone;
}
static int card_open(const char *path, int how) { return open(at(path), how); }
static int card_access(const char *path, int mode) { return access(at(path), mode); }
static int card_stat(const char *path, struct stat *st) { return stat(at(path), st); }
static char *card_realpath(const char *path, char *out)
{
    char real[PATH_MAX];
    if (!realpath(at(path), real) || strncmp(real, root, strlen(root)))
        return NULL;
    return strcpy(out, real + strlen(root));
}
/* The encoder: its output names the song, start and length it was asked for. */
static int fake_ffmpeg(const char *path, char *const args[])
{
    (void)path;
    if (running >= 0) assert(write(running, "", 1) == 1);
    nanosleep(&(struct timespec){ .tv_sec = slow_ms / 1000, .tv_nsec = slow_ms % 1000 * 1000000L }, NULL);
    const char *song = "", *start = "", *length = "", *codec = "", *out = "";
    long most = 0;
    for (int i = 0; args[i]; ++i) {
        if (!strcmp(args[i], "-i")) song = args[i + 1];
        if (!strcmp(args[i], "-ss")) start = args[i + 1];
        if (!strcmp(args[i], "-t")) length = args[i + 1];
        if (!strcmp(args[i], "-fs")) most = atol(args[i + 1]);
        if (!strcmp(args[i], "-c:a")) codec = args[i + 1];
        out = args[i];
    }
    /* A sound clip is never cut, not even its header or last frame; a damaged one gets no second more. */
    long sound = atoi(length) * (strcmp(codec, "pcm_s16le") ? 12000L : 88200L);
    assert(most > sound + 1000 && most < sound + 12000);
    if (strcmp(codec, "pcm_s16le") && strcmp(codec, mp3_encoder)) {
        fprintf(stderr, "Unknown encoder '%s'\n", codec);
        _exit(1);
    }
    if (encoder <= 0) {
        FILE *file = fopen(at(out), "w");
        fprintf(file, "%s %s %s,", song, start, length);
        if (fflush(file) || ftruncate(fileno(file), endless ? most : 100000)) _exit(1); /* more than a second of sound */
        fclose(file);
    }
    if (encoder < 0) raise(SIGKILL);
    _exit(encoder);
}

#define fopen card_fopen
#define open card_open
#define rename card_rename
#define fsync card_fsync
#define unlink card_unlink
#define access card_access
#define stat(path, st) card_stat(path, st)
#define realpath card_realpath
#define execv fake_ffmpeg
#include "../src/browse.c"
#undef fopen
#undef open
#undef rename
#undef fsync
#undef unlink
#undef access
#undef stat
#undef realpath

#define ALL_OUT "/alarm.mp3/.utilities/alarm-song/.utilities/alarm-offset/.utilities"
#define ONE "/mnt/mmc/Music/one.mp3"
#define TWO "/mnt/mmc/Music/two.mp3"

static void text(const char *path, char *out, size_t size)
{
    FILE *file = fopen(at(path), "r");
    size_t n = file ? fread(out, 1, size - 1, file) : 0;
    out[n] = 0;
    if (file) fclose(file);
}
static void write_file(const char *path, const char *value)
{
    FILE *file = fopen(at(path), "w");
    assert(file && fputs(value, file) >= 0 && !fclose(file));
}
static int files(void)
{
    int count = 0;
    DIR *dir = opendir(at("/mnt/mmc/.utilities"));
    assert(dir);
    for (struct dirent *entry; (entry = readdir(dir));)
        count += entry->d_name[0] != '.';
    closedir(dir);
    return count;
}
static struct app app;
static bool save(const char *song, int start, int length)
{
    memset(&app, 0, sizeof app);
    snprintf(app.clip_path, sizeof app.clip_path, "%s", song);
    app.clip_start = start;
    app.clip_length = length;
    app.clip_duration = 200;
    *written = 0;
    return ringtone_apply(&app, true);
}
/* The alarm that plays, the song the menu names and the start the editor opens at agree, and
 * nothing half-written is left beside them. */
static void saved(const char *song, int start, int length)
{
    char value[PATH_MAX], want[PATH_MAX];
    const char *clip = access(at(CLIP), F_OK) ? OLD_CLIP : CLIP;
    text(clip, value, sizeof value);
    snprintf(want, sizeof want, "%s %d %d,", song, start, length);
    assert(!strncmp(value, want, strlen(want)));
    assert(selected_song(value, sizeof value) && !strcmp(value, song));
    int seconds;
    assert(saved_offset(&seconds) == start && seconds == length);
    text("/mnt/mmc/.utilities/alarm.m3u", value, sizeof value);
    snprintf(want, sizeof want, "%s\n", clip);
    assert(!strcmp(value, want)); /* ready for the alarm, which may find the card full */
    assert(files() == 4);
}
/* The alarm plays this clip, although the card has no room for a new list. */
static bool rings(const char *song, int start, int length)
{
    char value[PATH_MAX], want[PATH_MAX];
    full = "alarm.m3u";
    assert(alarm_play());
    full = NULL;
    text("/mnt/mmc/.utilities/alarm.m3u", value, sizeof value);
    text(strstr(value, "alarm.wav") ? OLD_CLIP : CLIP, value, sizeof value);
    snprintf(want, sizeof want, "%s %d %d,", song, start, length);
    return !strncmp(value, want, strlen(want));
}
/* A save that goes wrong at any step, with the old and the new ringtone an MP3 or a WAV: one of the two rings, whole. */
static void check_steps(void)
{
    static const char *const encoders[] = { "libmp3lame", "" };
    char command[PATH_MAX + 64];
    snprintf(command, sizeof command, "rm -f '%s'/mnt/mmc/.utilities/*", root);
    for (int change = 0; change < 12; ++change) {
        bool done = false;
        for (int step = 0; !done; ++step) {
            int status;
            assert(!system(command));
            memset(flushed_files, 0, sizeof flushed_files);
            mp3_encoder = encoders[change / 6];
            assert(save(ONE, 3, 10));
            saved(ONE, 3, 10);
            mp3_encoder = encoders[change / 3 % 2];
            pid_t child = fork();
            if (!child) {
                trouble = CUT + change % 3;
                steps = step;
                bool ok = save(TWO, 40, 25);
                _exit(ok + (steps < 0 ? 0 : 2));
            }
            assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
            unlink(at("/mnt/mmc/.utilities/ringtone-error.txt"));
            switch (WEXITSTATUS(status)) {
            case 0: /* it failed, and the owner was told */
                saved(ONE, 3, 10);
                assert(rings(ONE, 3, 10));
                break;
            case 1:
                assert(rings(TWO, 40, 25));
                break;
            case 9: /* the next save puts it right */
                assert(rings(ONE, 3, 10) || rings(TWO, 40, 25));
                assert(save(TWO, 40, 25) && rings(TWO, 40, 25) && access(at(CLIP), F_OK) != access(at(OLD_CLIP), F_OK));
                break;
            default: /* nothing went wrong in so many steps */
                assert(WEXITSTATUS(status) == 3 && !access(at(*mp3_encoder ? CLIP : OLD_CLIP), F_OK));
                saved(TWO, 40, 25);
                assert(rings(TWO, 40, 25));
                done = true;
            }
        }
    }
}

/* Q2 Pod closes the editor while it saves, and kills it three seconds later. A save that is nearly done is finished. One that
 * takes longer, here as a WAV after two encoders that are missing, is given up in time: the old ringtone, nothing left behind. */
static void check_closing(void)
{
    static const struct { int slow_ms; const char *encoder; bool done; } saves[] = { { 700, "libmp3lame", true }, { 900, "", false } };
    for (unsigned i = 0; i < 2; ++i) {
        assert(save(ONE, 3, 10));
        saved(ONE, 3, 10);
        int status;
        pid_t child = fork();
        if (!child) {
            struct timespec from, to;
            slow_ms = saves[i].slow_ms;
            mp3_encoder = saves[i].encoder;
            signal(SIGALRM, browse_stop);
            ualarm(100000, 0);
            clock_gettime(CLOCK_MONOTONIC, &from);
            bool ok = save(TWO, 40, 25);
            clock_gettime(CLOCK_MONOTONIC, &to);
            assert(ok == saves[i].done && (to.tv_sec - from.tv_sec) * 1000 + (to.tv_nsec - from.tv_nsec) / 1000000 < 2600);
            assert(waitpid(-1, &status, 0) == -1 && errno == ECHILD); /* no encoder runs on */
            _exit(0);
        }
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
        if (saves[i].done) saved(TWO, 40, 25);
        else {
            assert(!unlink(at("/mnt/mmc/.utilities/ringtone-error.txt")));
            saved(ONE, 3, 10);
        }
    }
}

/* An editor that is killed takes its encoder along, which would hold the card until the song is over. */
static void check_killed(void)
{
    int alive[2], status;
    char byte;
    assert(!pipe(alive));
    pid_t child = fork();
    if (!child) {
        running = alive[1];
        slow_ms = 5000;
        save(TWO, 40, 25);
        _exit(0);
    }
    close(alive[1]);
    assert(read(alive[0], &byte, 1) == 1 && !kill(child, SIGKILL) && waitpid(child, &status, 0) == child && WIFSIGNALED(status));
    struct pollfd ends = { alive[0], POLLIN, 0 };
    assert(poll(&ends, 1, 2000) == 1 && !read(alive[0], &byte, 1)); /* nobody holds the other end */
    close(alive[0]);
}

int main(void)
{
    char scratch[] = "/tmp/ringtone-save.XXXXXX", command[PATH_MAX + 32];
    static const char *const folders[] = { "/mnt", "/mnt/mmc", "/mnt/mmc/.utilities", "/mnt/mmc/Music", "/tmp" };
    assert(mkdtemp(scratch) && realpath(scratch, root));
    for (unsigned i = 0; i < sizeof folders / sizeof *folders; ++i) {
        snprintf(command, sizeof command, "%s%s", root, folders[i]);
        assert(!mkdir(command, 0755));
    }
    write_file(ONE, "one");
    write_file(TWO, "two");

    /* The very first save, refused: still no ringtone, and nothing left behind. */
    static const char *const first[] = { "alarm-offset", "alarm.m3u" };
    for (unsigned i = 0; i < 3; ++i) {
        *(i < 2 ? &full : &stuck) = first[i < 2 ? i : 1];
        assert(!save(ONE, 3, 10) && !strcmp(app.clip_error, "Cannot save ringtone on SD card"));
        assert(!ringtone_saved() && files() == 0);
        full = stuck = NULL;
    }
    assert(save(ONE, 3, 10) && !app.clip_error[0]);
    /* Until each file is written out after it was renamed, and their folder, FAT has the old ones for half a minute. */
    assert(strstr(written, " renamed/alarm.m3u/.utilities renamed") && !strcmp(strrchr(written, ' '), " renamed" ALL_OUT));
    saved(ONE, 3, 10);

    /* A song with damaged times: the ringtone, MP3 or WAV, still ends after the chosen 10 seconds. */
    endless = true;
    for (int i = 0; i < 2; ++i) {
        struct stat clip;
        mp3_encoder = i ? "" : "libmp3lame";
        assert(save(ONE, 3, 10) && !stat(at(i ? OLD_CLIP : CLIP), &clip) && clip.st_size < 11 * (i ? 88200 : 12000));
    }
    endless = false;
    mp3_encoder = "libmp3lame";
    assert(save(ONE, 3, 10));
    saved(ONE, 3, 10);

    /* A full card, at each of the two text files: the old ringtone stays whole. */
    static const char *const texts[] = { "alarm-song", "alarm-offset" };
    for (unsigned i = 0; i < 2; ++i) {
        full = texts[i];
        assert(!save(TWO, 40, 25) && !strcmp(app.clip_error, "Cannot save ringtone on SD card"));
        full = NULL;
        saved(ONE, 3, 10);
    }
    /* The clip cannot be replaced: the same. */
    stuck = "alarm.mp3";
    assert(!save(TWO, 40, 25) && !strcmp(app.clip_error, "Cannot save ringtone on SD card"));
    stuck = NULL;
    saved(ONE, 3, 10);
    /* The card does not take the new files: the same. */
    stuck = "fsync";
    assert(!save(TWO, 40, 25) && *app.clip_error);
    stuck = NULL;
    unlink(at("/mnt/mmc/.utilities/ringtone-error.txt"));
    saved(ONE, 3, 10);
    /* The song cannot be encoded: the same, but for the encoder's report. */
    encoder = 1;
    assert(!save(TWO, 40, 25) && !strcmp(app.clip_error, "Audio conversion failed"));
    encoder = 0;
    assert(!unlink(at("/mnt/mmc/.utilities/ringtone-error.txt")));
    saved(ONE, 3, 10);
    encoder = -1; /* nor is a part of it taken when the encoder is killed */
    assert(!save(TWO, 40, 25) && *app.clip_error);
    encoder = 0;
    assert(!unlink(at("/mnt/mmc/.utilities/ringtone-error.txt")));
    saved(ONE, 3, 10);

    /* The clip was replaced and its song or start could not follow: the new clip plays, and what
     * is missing is left out, never the previous clip's. */
    char value[PATH_MAX];
    int seconds;
    stuck = "alarm-song";
    assert(save(TWO, 40, 25));
    text(CLIP, value, sizeof value);
    assert(!strncmp(value, TWO " 40 25,", sizeof TWO " 40 25," - 1));
    assert(!selected_song(value, sizeof value));
    assert(saved_offset(&seconds) == 40 && seconds == 25 && files() == 3);
    stuck = "alarm-offset";
    assert(save(ONE, 7, 12));
    text(CLIP, value, sizeof value);
    assert(!strncmp(value, ONE " 7 12,", sizeof ONE " 7 12," - 1));
    assert(selected_song(value, sizeof value) && !strcmp(value, ONE));
    assert(saved_offset(&seconds) == 0 && seconds == 10 && files() == 3);
    stuck = NULL;

    /* The next save repairs it, and a WAV from an old version goes only when a save succeeds. */
    write_file(OLD_CLIP, "an old version's clip");
    full = "alarm-song";
    assert(!save(TWO, 40, 25) && !access(at(OLD_CLIP), F_OK));
    mp3_encoder = ""; /* also when the new one would be a WAV */
    assert(!save(TWO, 40, 25) && !access(at(OLD_CLIP), F_OK));
    mp3_encoder = "libmp3lame";
    full = NULL;
    assert(save(TWO, 40, 25) && access(at(OLD_CLIP), F_OK));
    assert(strstr(written, " renamed removed" ALL_OUT) && !strcmp(strstr(written, ALL_OUT), ALL_OUT)); /* the old format too, for good */
    saved(TWO, 40, 25);
    check_steps();
    check_closing();
    check_killed();
    assert(save(TWO, 40, 25));

    /* A preview leaves the saved ringtone alone, whether or not it can be played. */
    snprintf(app.clip_path, sizeof app.clip_path, "%s", ONE);
    app.clip_start = 0;
    app.clip_length = 5;
    assert(ringtone_apply(&app, false));
    *written = 0;
    assert(ringtone_apply(&app, false) && !strncmp(written, " removed/.utilities renamed", 27)); /* the one before is gone for good */
    assert(!unlink(at(PREVIEW)) && !unlink(at("/mnt/mmc/.utilities/preview.m3u")));
    saved(TWO, 40, 25);
    for (int i = 0; i < 2; ++i) {
        *(i ? &full : &stuck) = "preview.m3u";
        assert(!ringtone_apply(&app, false) && !strcmp(app.clip_error, "Cannot request playback"));
        stuck = full = NULL;
        assert(!unlink(at(PREVIEW)));
        saved(TWO, 40, 25);
    }

    /* Clear Ringtone, for good. */
    int menu[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, menu) && write(menu[0], "Q2SPOT/1\n7\tclearnow\n", 20) == 20 && !shutdown(menu[0], SHUT_WR));
    *written = 0;
    reply(menu[1]);
    assert(!ringtone_saved() && !strcmp(written, " removed removed removed/.utilities"));

    snprintf(command, sizeof command, "rm -rf '%s'", root);
    assert(!system(command));
    puts("Ringtone save checks passed");
    return 0;
}
