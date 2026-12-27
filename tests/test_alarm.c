/* SPDX-License-Identifier: GPL-3.0-only
 * The timer's alarm and the Ringtone Editor's pages, on a scratch card: with the app where it always was and where
 * Q2 Pod moves it (q2app says relocatable=1). Only the encoder, the clock and Weather are stand-ins.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MUSIC "/mnt/mmc/Music"
#define SONG MUSIC "/one.mp3"
#define TEN "\xe0\xb8\x81\xe0\xb8\x81\xe0\xb8\x81\xe0\xb8\x81\xe0\xb8\x81\xe0\xb8\x81\xe0\xb8\x81\xe0\xb8\x81\xe0\xb8\x81\xe0\xb8\x81" /* Thai letters */
#define LONG "1 " TEN TEN TEN TEN TEN TEN TEN TEN TEN ".mp3" /* 276 bytes: a card has such names, this computer's folders do not */

static char root[PATH_MAX];
static const char *home;  /* the app's folder */
static const char *full;  /* writing a file with this in its name finds the card full */
static bool no_handle;    /* for the file that says when the alarm is due */
static const char *at(const char *path)
{
    static char ring[4][PATH_MAX + 64];
    static unsigned next;
    char *out = ring[next++ % 4];
    bool card = !strncmp(path, "/mnt/mmc", 8) || !strncmp(path, "/tmp/q2-", 8);
    const char *name = strstr(path, "/" LONG); /* its stand-in on the scratch card */
    snprintf(out, sizeof ring[0], "%s%.*s%s", card ? root : "", name ? (int)(name - path) : (int)strlen(path), path, name ? "/long.mp3" : "");
    return out;
}
static FILE *card_fopen(const char *path, const char *mode)
{
    if (no_handle && !strcmp(path, "/tmp/q2-utilities.timer")) return errno = EMFILE, NULL;
    return *mode == 'w' && full && strstr(path, full) ? fopen("/dev/full", mode) : fopen(at(path), mode);
}
static int card_rename(const char *from, const char *to) { return rename(at(from), at(to)); }
static bool write_protected;
static int card_unlink(const char *path) { return write_protected ? errno = EROFS, -1 : unlink(at(path)); }
static int card_access(const char *path, int mode) { return access(at(path), mode); }
static int card_stat(const char *path, struct stat *st) { return stat(at(path), st); }
/* A card gives its names in any order: here sorted, backwards, or from both ends in turn. */
static struct dirent **names;
static int name_count, name_next, order;
static DIR *card_opendir(const char *path)
{
    DIR *d = opendir(at(path));
    name_next = 0;
    if (d) assert((name_count = scandir(at(path), &names, NULL, alphasort)) >= 0);
    return d;
}
static struct dirent *card_readdir(DIR *d)
{
    (void)d;
    if (name_next == name_count) return NULL;
    int i = name_next++, last = name_count - 1;
    struct dirent *e = names[order == 0 ? i : order == 1 ? last - i : i % 2 ? last - i / 2 : i / 2];
    if (strcmp(e->d_name, "long.mp3")) return e;
    static union { struct dirent entry; char room[sizeof(struct dirent) + sizeof LONG]; } big;
    big.entry.d_type = e->d_type;
    memcpy(big.room + offsetof(struct dirent, d_name), LONG, sizeof LONG);
    return &big.entry;
}
static int card_closedir(DIR *d)
{
    while (name_count) free(names[--name_count]);
    free(names);
    return closedir(d);
}
static int lookups;
static char *card_realpath(const char *path, char *out)
{
    ++lookups;
    char real[PATH_MAX];
    if (!realpath(at(path), real)) return NULL;
    size_t n = strlen(root);
    return strcpy(out, strncmp(real, root, n) ? real : real[n] ? real + n : "/");
}

static int64_t now_ms, tick; /* tick: how much passes between two looks at the clock */
static int clock_now(clockid_t id, struct timespec *ts)
{
    assert(id == CLOCK_MONOTONIC);
    *ts = (struct timespec){ now_ms / 1000, now_ms % 1000 * 1000000 };
    now_ms += tick;
    return 0;
}

/* The encoder: what it says, how it ends, and the MP3 encoder it was built with. The Q2's own has none. */
static const char *says = "  Duration: 00:03:20.05, start: 0.0\n";
static const char *mp3_encoder = "libmp3lame";
static int ends, hangs, chatty;
static long sound = 100000; /* the size of what it makes: a second of WAV is 88200 bytes, of MP3 12000 */
static bool listed(const char *list, const char *name)
{
    size_t n = strlen(name);
    for (const char *p = list; (p = strstr(p, name)); p += n)
        if ((p == list || p[-1] == ',') && (!p[n] || p[n] == ',')) return true;
    return false;
}
static int fake_ffmpeg(const char *path, char *const args[])
{
    /* FFmpeg's names for what the endings of audio_file() hold; and some it must not take a song for: the first three open other files. */
    static const char *const music[] = { "mp3", "flac", "wav", "aac", "mov", "ogg", "ape", "asf", "aiff", "dsf", "iff" },
                      *const others[] = { "concat", "hls", "sdp", "avi", "mpeg", "image2", "srt" };
    const char *out = "", *codec = "";
    bool raw = false, probe = true;
    int input = 0;
    assert(!strcmp(path, "/usr/bin/ffmpeg"));
    for (int i = 0; args[i]; ++i) {
        if (!strcmp(args[i], "-c:a")) codec = args[i + 1];
        if (!strcmp(args[i], "s16le")) raw = true;
        if (!strcmp(args[i], "-y")) probe = false;
        if (!strcmp(args[i], "-i")) input = i;
        out = args[i];
    }
    assert(input > 2 && !strcmp(args[input - 2], "-format_whitelist"));
    for (unsigned i = 0; i < sizeof music / sizeof *music; ++i) assert(listed(args[input - 1], music[i]));
    for (unsigned i = 0; i < sizeof others / sizeof *others; ++i) assert(!listed(args[input - 1], others[i]));
    while (hangs) pause();
    if (probe || ends) fputs(says, stderr);
    for (int i = 0; i < chatty; ++i) fputs("  lyrics          : la la la la la la la la la la la la la la la la\n", stderr);
    if (probe) _exit(1);
    if (!raw && strcmp(codec, "pcm_s16le") && strcmp(codec, mp3_encoder)) {
        fprintf(stderr, "Unknown encoder '%s'\n", codec);
        _exit(1);
    }
    if (!raw && strcmp(strrchr(out, '.'), *codec == 'p' ? ".wav" : ".mp3")) _exit(1); /* its name says what a file is */
    if (!ends && !raw) {
        FILE *file = fopen(at(out), "w");
        fputs(codec, file);
        if (fflush(file) || ftruncate(fileno(file), sound)) _exit(1);
        fclose(file);
    }
    _exit(ends);
}

/* The menu's socket, its poll and the two ways accept fails. */
static int no_bind, accept_error;
static int menu_bind(int fd, const struct sockaddr *address, socklen_t size)
{
    struct sockaddr_un a = *(const struct sockaddr_un *)address;
    assert(size == sizeof a && !strcmp(a.sun_path, "/tmp/q2-utilities.browse.sock"));
    if (no_bind) return -1;
    assert(snprintf(a.sun_path, sizeof a.sun_path, "%s", at("/tmp/q2-utilities.browse.sock")) < (int)sizeof a.sun_path);
    return bind(fd, (struct sockaddr *)&a, sizeof a);
}
static int menu_connect(int fd, const struct sockaddr *address, socklen_t size)
{
    struct sockaddr_un a = *(const struct sockaddr_un *)address;
    assert(size == sizeof a && !strcmp(a.sun_path, "/tmp/q2-utilities.browse.sock"));
    assert(snprintf(a.sun_path, sizeof a.sun_path, "%s", at("/tmp/q2-utilities.browse.sock")) < (int)sizeof a.sun_path);
    return connect(fd, (struct sockaddr *)&a, sizeof a);
}
static int menu_accept(int fd, struct sockaddr *a, socklen_t *size)
{
    if (!accept_error) return accept(fd, a, size);
    errno = accept_error;
    accept_error = 0;
    return -1;
}
static int short_wait(int fd, int level, int name, const void *value, socklen_t size)
{
    assert(((const struct timeval *)value)->tv_sec == 2);
    return setsockopt(fd, level, name, &(struct timeval){ .tv_usec = 20000 }, size);
}
static bool no_memory;
static FILE *menu_fdopen(int fd, const char *mode) { return no_memory ? errno = ENOMEM, NULL : fdopen(fd, mode); }
static int (*step)(int turn);
static int turn, ticks, weather_stopped, may_sleep;
static volatile sig_atomic_t menu_fd;
static int menu_poll(struct pollfd *p, nfds_t n, int wait)
{
    if (!p || p->fd != menu_fd) return poll(p, n, wait);
    may_sleep = wait;
    int asked = step(turn++);
    if (asked > 0 && !accept_error) assert(poll(p, n, 2000) == 1);
    return asked;
}
static char forwarded[64];
void weather_browse_reply(int fd, const char *request) { (void)fd; snprintf(forwarded, sizeof forwarded, "%.60s", request); }
void weather_browse_tick(void) { ++ticks; }
void weather_browse_stop(void) { ++weather_stopped; }

#define fopen card_fopen
#define rename card_rename
#define unlink card_unlink
#define access card_access
#define stat(path, st) card_stat(path, st)
#define opendir card_opendir
#define readdir card_readdir
#define closedir card_closedir
#define realpath card_realpath
#define execv fake_ffmpeg
#define clock_gettime clock_now
#define bind menu_bind
#define accept menu_accept
#define connect menu_connect
#define fdopen menu_fdopen
#define setsockopt short_wait
#define poll menu_poll
#define HOST_TEST
#include "../src/browse.c"
#undef fopen
#undef unlink
#undef access
#undef stat
#undef opendir
#undef readdir
#undef closedir
#undef poll
#undef connect

static const char *in_app(const char *name)
{
    static char ring[4][PATH_SIZE];
    static unsigned next;
    char *out = ring[next++ % 4];
    snprintf(out, PATH_SIZE, "%s/%s", home, name);
    return out;
}
static bool there(const char *path) { return !access(at(path), F_OK); }
static const char *text(const char *path)
{
    static char ring[2][PATH_SIZE * 2];
    static unsigned next;
    char *out = ring[next++ % 2];
    FILE *f = fopen(at(path), "r");
    out[f ? fread(out, 1, PATH_SIZE * 2 - 1, f) : 0] = 0;
    if (f) fclose(f);
    return out;
}
static void put_file(const char *path, const char *value)
{
    FILE *f = fopen(at(path), "w");
    assert(f && fputs(value, f) >= 0 && !fclose(f));
}
static int files(const char *path)
{
    int count = 0;
    DIR *d = opendir(at(path));
    if (!d) return -1;
    for (struct dirent *e; (e = readdir(d));) count += e->d_name[0] != '.';
    closedir(d);
    return count;
}
/* Q2 Pod was asked to play this file of the app, by a list next to it. */
static bool rings(const char *name)
{
    char list[PATH_SIZE + 2], want[PATH_SIZE + 40];
    const char *request = text("/tmp/q2-utilities.play");
    bool asked = *request;
    if (asked) {
        const char *queue = in_app(strcmp(name, "preview.wav") ? "alarm.m3u" : "preview.m3u");
        snprintf(want, sizeof want, "%lld%09lld %s\n", (long long)(now_ms / 1000), (long long)(now_ms % 1000 * 1000000), queue);
        snprintf(list, sizeof list, "%s\n", in_app(name));
        assert(!strcmp(request, want) && !strcmp(text(queue), list));
    }
    unlink(at("/tmp/q2-utilities.play"));
    return asked;
}
static bool silent(void) { return !there("/tmp/q2-utilities.play"); }

static struct app app;
static bool edit(const char *song, bool save)
{
    memset(&app, 0, sizeof app);
    assert(ringtone_load(&app, song) && app.clip_duration == 200);
    app.clip_start = 42;
    app.clip_length = 12;
    return ringtone_apply(&app, save);
}
/* A ringtone is previewed, saved, found again and played, all in the app's own folder. */
static void check_folder(void)
{
    assert(!ringtone_load(&app, NULL) && !alarm_play());
    assert(edit(SONG, false) && !unlink(at("/tmp/q2-utilities.play")));
    assert(edit(SONG, true));
    full = ".m3u"; /* the card fills up before the alarm rings for the first time */
    assert(alarm_play() && rings("alarm.mp3"));
    full = NULL;
    assert(edit(SONG, false) && rings("preview.wav"));
    assert(!strncmp(text(in_app("alarm.mp3")), "libmp3lame", 10) && !strcmp(text(in_app("alarm-song")), SONG));
    memset(&app, 0, sizeof app);
    assert(ringtone_load(&app, NULL) && !strcmp(app.clip_path, SONG) && !strcmp(app.clip_title, "one.mp3"));
    assert(app.clip_start == 42 && app.clip_length == 12 && app.clip_status == -1); /* no waveform came */
    assert(alarm_play() && rings("alarm.mp3"));
    /* Another song starts from the beginning. */
    put_file("/tmp/q2-utilities-wave.raw", "left by an editor that was killed");
    assert(ringtone_load(&app, MUSIC "/two.mp3") && !app.clip_start && app.clip_length == 10 && !there("/tmp/q2-utilities-wave.raw"));
    assert(files(home) == 7); /* the program, the clip, its song and start, the preview and the two lists */
}

static void check_alarm(void)
{
    const char *state = "/tmp/q2-utilities.state", *deadline = "/tmp/q2-utilities.timer";
    put_file(state, "hold=1\n");
    alarm_poll();
    assert(!there(state) && silent());

    now_ms = 1000;
    alarm_deadline(61000);
    assert(!strcmp(text(deadline), "61000\n")); /* the next Timer page reads this too, and takes nothing else */
    full = ".state"; /* the deadline was saved but the request to stay awake cannot be written */
    assert(alarm_poll() == 250 && !there(state) && there(deadline));
    now_ms += 250;
    full = NULL;
    assert(alarm_poll() == 30000);
    assert(!strcmp(text(state), "hold=1\n") && silent()); /* the player stays awake */
    now_ms = 60999;
    alarm_poll();
    assert(there(state) && silent());
    now_ms = 61000;
    alarm_poll();
    assert(rings("alarm.mp3") && !there(state) && !there(deadline));
    alarm_poll();
    assert(silent()); /* once */

    alarm_deadline(70000);
    alarm_poll();
    alarm_deadline(0); /* paused or cancelled */
    now_ms = 80000;
    alarm_poll();
    assert(silent() && !there(state));
    now_ms = 81499;
    alarm_deadline(81500);
    full = ".state";
    assert(alarm_poll() == 1 && !there(state)); /* a retry must not delay a nearer alarm */
    full = NULL;
    assert(silent());
    now_ms = 81500;
    alarm_poll();
    assert(rings("alarm.mp3") && !there(state));
    static const char *const damaged[] = { "", "soon\n", "0\n", "-5\n" };
    for (unsigned i = 0; i < sizeof damaged / sizeof *damaged; ++i) {
        put_file(deadline, damaged[i]);
        put_file(state, "hold=1\n");
        alarm_poll();
        assert(silent() && !there(state) && !there(deadline));
    }

    /* The card is full or was made read-only: the list of the last time still names the clip. */
    full = "alarm.m3u";
    now_ms = 90000;
    alarm_deadline(90000);
    alarm_poll();
    assert(rings("alarm.mp3"));
    full = NULL;
    /* Also when a preview was the last thing played. */
    assert(edit(SONG, false) && rings("preview.wav"));
    full = ".m3u";
    assert(alarm_play() && rings("alarm.mp3"));
    /* But never another sound than the one asked for. */
    put_file(in_app("alarm.m3u"), "/mnt/mmc/Music/two.mp3\n");
    assert(!alarm_play() && silent());
    full = NULL;

    /* A ringtone from before MP3 is used until there is a new one. */
    put_file(in_app("alarm.wav"), "old");
    assert(alarm_play() && rings("alarm.mp3"));
    assert(!rename(at(in_app("alarm.mp3")), at("/tmp/q2-aside")) && alarm_play() && rings("alarm.wav"));
    assert(!unlink(at(in_app("alarm.wav"))) && !alarm_play() && silent());
    assert(!rename(at("/tmp/q2-aside"), at(in_app("alarm.mp3"))));
}

/* What the encoder does wrong is said in words, and the ringtone that was there stays. */
static void check_encoder(void)
{
    static const struct { const char *says; int ends; const char *error; } cases[] = {
        { "Permission denied\n", 1, "Storage permission denied" }, { "No space left on device\n", 1, "SD card full" },
        { "Invalid data\n", 1, "Audio conversion failed" }, { "", 127, "FFmpeg unavailable" } };
    const char *probe = says;
    char before[64];
    mp3_encoder = "libshine";
    assert(edit(SONG, true) && !strncmp(text(in_app("alarm.mp3")), "libshine", 8));
    /* A preview is named .wav, so it is one, whatever else FFmpeg can make. */
    assert(edit(SONG, false) && rings("preview.wav") && !strncmp(text(in_app("preview.wav")), "pcm_s16le", 9));
    snprintf(before, sizeof before, "%.60s", text(in_app("alarm.mp3")));
    mp3_encoder = "libmp3lame";
    assert(ringtone_load(&app, SONG));
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; ++i) {
        says = cases[i].says;
        ends = cases[i].ends;
        assert(!ringtone_apply(&app, true) && !strcmp(app.clip_error, cases[i].error));
        assert(!strcmp(text(in_app("ringtone-error.txt")), cases[i].says));
    }
    ends = 0;
    says = probe;
    /* Beyond the end of a damaged song FFmpeg succeeds and writes a header only: that must not become the alarm. */
    static const struct { const char *mp3; long sound; bool save; } empty[] = {
        { "libmp3lame", 45, true }, { "libmp3lame", 11999, true }, { "none", 78, true }, { "none", 88199, true }, { "none", 78, false } };
    for (unsigned i = 0; i < sizeof empty / sizeof *empty; ++i) {
        mp3_encoder = empty[i].mp3;
        sound = empty[i].sound;
        assert(!ringtone_apply(&app, empty[i].save) && !strcmp(app.clip_error, "No sound in this part of the song"));
    }
    mp3_encoder = "libmp3lame";
    sound = 100000;
    hangs = 1;
    tick = 60000;
    assert(!ringtone_apply(&app, true) && !strcmp(app.clip_error, "Audio conversion timed out"));
    hangs = 0;
    tick = 0;
    assert(!strncmp(text(in_app("alarm.mp3")), before, 60));
    /* A song with long lyrics, and one that is too short for a ringtone. */
    chatty = 400;
    assert(ringtone_load(&app, SONG) && app.clip_duration == 200);
    chatty = 0;
    says = "  Duration: 00:00:04.99, start: 0.0\n";
    assert(!ringtone_load(&app, SONG));
    says = probe;
    assert(edit(SONG, true) && !there(in_app("ringtone-error.txt")));
}

/* The player's own FFmpeg makes no MP3. The ringtone is then a WAV, by that name, and the only one there. */
static void check_wav(void)
{
    mp3_encoder = "";
    assert(edit(SONG, true) && !app.clip_error[0] && !there(in_app("ringtone-error.txt")));
    assert(!strncmp(text(in_app("alarm.wav")), "pcm_s16le", 9) && !there(in_app("alarm.mp3")) && ringtone_saved());
    memset(&app, 0, sizeof app);
    assert(ringtone_load(&app, "") && !strcmp(app.clip_path, SONG)); /* Edit Ringtone names no song, by an empty text */
    assert(app.clip_start == 42 && app.clip_length == 12);
    /* Not even that one: said, and the ringtone stays. */
    const char *probe = says;
    says = "Unknown encoder 'pcm_s16le'\n";
    ends = 1;
    assert(!ringtone_apply(&app, true) && !strcmp(app.clip_error, "Audio conversion failed"));
    ends = 0;
    says = probe;
    full = ".m3u";
    alarm_deadline(now_ms);
    alarm_poll();
    assert(rings("alarm.wav"));
    full = NULL;
    /* Another FFmpeg can: the other way round. */
    mp3_encoder = "libmp3lame";
    assert(edit(SONG, true) && !there(in_app("alarm.wav")) && alarm_play() && rings("alarm.mp3"));
}

/* One request to the menu and its whole answer. */
static const char *asks(const char *request, size_t size)
{
    static char out[65536];
    int pair[2];
    size_t used = 0;
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair) && write(pair[0], request, size) == (ssize_t)size && !shutdown(pair[0], SHUT_WR));
    reply(pair[1]);
    close(pair[1]);
    for (ssize_t n; (n = read(pair[0], out + used, sizeof out - 1 - used)) > 0;) used += (size_t)n;
    out[used] = 0;
    close(pair[0]);
    return out;
}
/* A folder is asked for as Q2 Pod does: the field of a cursor is there only when there is a cursor. */
static const char *page(const char *op, const char *folder, const char *cursor)
{
    char request[PATH_SIZE * 2];
    int n = snprintf(request, sizeof request, "Q2SPOT/1\n7\t%s\t%s%s%s\n", op, folder, *cursor ? "\t" : "", cursor);
    return asks(request, (size_t)n);
}
static bool is(const char *got, const char *want)
{
    if (strcmp(got, want)) fprintf(stderr, "got:\n%s\nexpected:\n%s\n", got, want);
    return !strcmp(got, want);
}
#define OK "Q2SPOT/1\n7\tok\t\t\n"
#define CHOOSE "list\tfolder\tChoose Song\t\t/mnt/mmc\t\n"
#define UNAVAILABLE OK "info\t\tFolder unavailable\t\t\t\n"

static void check_menu(void)
{
    /* Every tool the menu offers opens. */
    char menu[4096];
    int screens = 0;
    enum screen found = HOME;
    snprintf(menu, sizeof menu, "%s", page("menu", "", ""));
    for (char *line = strtok(menu, "\n"); line; line = strtok(NULL, "\n"))
        if (!strncmp(line, "screen\t", 7)) {
            line[7 + strcspn(line + 7, "\t")] = 0;
            assert(menu_screen(line + 7, &found) && found != HOME);
            ++screens;
        }
    assert(screens == 15 && menu_screen("ringtone", &found) && found == RINGTONE && menu_screen("timer", &found) && found == COUNTDOWN);
    assert(!menu_screen("", &found) && !menu_screen("time", &found) && found == COUNTDOWN);
    assert(is(page("timer", "", ""), OK "screen\ttimer\tSet Timer\t\t\t\nlist\tsound\tRingtone Editor\t\t\t\n"));

    /* The ringtone's page: saved, saved but its song is gone, cleared. */
    assert(is(page("sound", "", ""), OK "info\t\tTimer Ringtone\tSaved\t\t\ninfo\t\tSong\tone.mp3\t\t\n" CHOOSE
        "screen\tringtone\tEdit Ringtone\t\t\t\naction\tpreview\tPreview Ringtone\t\t\t\nlist\tclear\tClear Ringtone\t\t\t\n"));
    assert(is(page("preview", "", ""), "Q2SPOT/1\n7\tok\tPlaying\t\n") && rings("alarm.mp3"));
    assert(!rename(at(SONG), at("/tmp/q2-aside")));
    assert(is(page("sound", "", ""), OK "info\t\tTimer Ringtone\tSaved\t\t\n" CHOOSE
        "action\tpreview\tPreview Ringtone\t\t\t\nlist\tclear\tClear Ringtone\t\t\t\n"));
    assert(!rename(at("/tmp/q2-aside"), at(SONG)));
    put_file(in_app("alarm-song"), ""); /* nor is a song named that nobody knows */
    assert(is(page("sound", "", ""), OK "info\t\tTimer Ringtone\tSaved\t\t\n" CHOOSE
        "action\tpreview\tPreview Ringtone\t\t\t\nlist\tclear\tClear Ringtone\t\t\t\n"));
    assert(is(page("clear", "", ""), OK "info\t\tTimer Ringtone\tSaved\t\t\naction\tclearnow\tClear Ringtone\t\t\t\n") && there(in_app("alarm.mp3")));
    write_protected = true; /* as Linux makes a damaged card: the ringtone is still there, and still rings */
    assert(is(page("clearnow", "", ""), "Q2SPOT/1\n7\tok\tThat did not work\t\n") && there(in_app("alarm.mp3")) && there(in_app("alarm-song")));
    write_protected = false;
    assert(is(page("clearnow", "", ""), "Q2SPOT/1\n7\tok\tCleared\t\n"));
    assert(!there(in_app("alarm.mp3")) && !there(in_app("alarm-song")) && !there(in_app("alarm-offset")) && there(SONG));
    assert(is(page("sound", "", ""), OK "info\t\tTimer Ringtone\tNone\t\t\n" CHOOSE));
    assert(is(page("clear", "", ""), OK "info\t\tTimer Ringtone\tNone\t\t\n"));
    assert(is(page("preview", "", ""), "Q2SPOT/1\n7\tok\tNo Ringtone\t\n") && silent());

    /* What is no request gets no answer, or a clear one. */
    static const char *const wrong[] = { "", "Q2SPOT/2\n7\tmenu\t\t\n", "Q2SPOT/1\nx\tmenu\t\t\n", "Q2SPOT/1\n7\n", "GET / HTTP/1.1\r\n\r\n" };
    for (unsigned i = 0; i < sizeof wrong / sizeof *wrong; ++i) assert(is(asks(wrong[i], strlen(wrong[i])), ""));
    static char flood[9000];
    memset(flood, '7', sizeof flood);
    memcpy(flood, "Q2SPOT/1\n", 9);
    assert(strlen(asks(flood, sizeof flood)) < 64); /* read as far as it fits, and not repeated back */
    assert(is(page("format", "", ""), "Q2SPOT/1\n7\tunsupported\t\t\n"));
    assert(is(asks("Q2SPOT/1\n7\tfolder", 17), "Q2SPOT/1\n7\tok\tFolder unavailable\t\n"));
    static const char *const weather[] = { "weather", "wx-now", "search" };
    for (unsigned i = 0; i < 3; ++i) assert(is(page(weather[i], "a", "b"), "") && strstr(forwarded, weather[i]));
}

/* Any number of songs, whatever order the card gives them in, 48 a page: none twice, none missing. */
static void check_songs(void)
{
    char path[PATH_SIZE], cursor[64], want[128], got[8192];
    /* Choose Song starts at the card itself; the app's own folder is hidden. */
    assert(is(page("folder", "/mnt/mmc", ""), OK "list\tfolder\tMusic\t\t/mnt/mmc/Music\t\n"));
    mkdir(at(MUSIC "/Many"), 0755);
    for (int i = 0; i < 97; ++i) {
        snprintf(path, sizeof path, MUSIC "/Many/%02d.mp3", i * 37 % 97);
        put_file(path, "song");
    }
    put_file(MUSIC "/Many/cover.jpg", "no song");
    put_file(MUSIC "/Many/README", "no song");
    put_file(MUSIC "/Many/.hidden.mp3", "hidden");
    for (int look = 0; look < 9; ++look) { /* three pages, for each order */
        static int songs;
        int pages = look % 3 + 1;
        order = look / 3;
        if (pages == 1) songs = cursor[0] = 0;
        snprintf(got, sizeof got, "%s", page("folder", MUSIC "/Many", cursor));
        char *line = strtok(got, "\n");
        assert(line && (line = strtok(NULL, "\n")));
        snprintf(cursor, sizeof cursor, "%s", strrchr(line, '\t') + 1);
        for (line = strtok(NULL, "\n"); line; line = strtok(NULL, "\n"), ++songs) {
            snprintf(want, sizeof want, "screen\tringtone\t%02d.mp3\t\t" MUSIC "/Many/%02d.mp3\t", songs, songs);
            assert(is(line, want));
        }
        assert(songs == (pages < 3 ? 48 * pages : 97) && !strcmp(cursor, pages == 1 ? "47.mp3" : pages == 2 ? "95.mp3" : ""));
    }
    /* The folder, what is on the page and one that shows there is more: not each of its files. Backwards, each song may be on the page. */
    for (order = 0; order < 2; ++order) {
        lookups = 0;
        page("folder", MUSIC "/Many", "");
        assert(lookups == (order ? 1 + 97 : 1 + 48 + 1));
    }
    for (int i = 95; i < 97; ++i) { /* exactly a page more: no empty third page */
        snprintf(path, sizeof path, MUSIC "/Many/%02d.mp3", i);
        assert(!unlink(at(path)));
    }
    put_file(MUSIC "/Many/95.mp3", "song");
    assert(!strncmp(page("folder", MUSIC "/Many", "47.mp3"), OK, strlen(OK)));

    /* Names with the protocol's own characters, both ways. */
    char codes[] = "%4a%4A%5f%5F%6b%4e%25";
    assert(decode(codes) && !strcmp(codes, "JJ__kN%"));
    char escapes[64] = "";
    FILE *out = fmemopen(escapes, sizeof escapes, "w");
    escaped(out, "50%\ta\rb\nc");
    fclose(out);
    assert(!strcmp(escapes, "50%25%09a%0Db%0Ac"));
    mkdir(at(MUSIC "/100% Hits"), 0755);
    put_file(MUSIC "/100% Hits/50%.flac", "song");
    mkdir(at(MUSIC "/100% Hits/Empty"), 0755);
    assert(strstr(page("folder", MUSIC, ""), "list\tfolder\t100%25 Hits\t\t" MUSIC "/100%25 Hits\t\n"));
    assert(is(page("folder", MUSIC "/100%25 Hits", ""), OK "screen\tringtone\t50%25.flac\t\t" MUSIC "/100%25 Hits/50%25.flac\t\n"
        "list\tfolder\tEmpty\t\t" MUSIC "/100%25 Hits/Empty\t\n"));
    assert(is(page("folder", MUSIC "/100%25 Hits", "50%25.flac"), OK "list\tfolder\tEmpty\t\t" MUSIC "/100%25 Hits/Empty\t\n"));
    assert(is(page("folder", "/mnt/mmc/%4d%75%73%69%63/100%25%20Hits/Empty", ""), OK "info\t\tNo Songs\t\t\t\n"));
    static const char *const undecodable[] = { "/mnt/mmc/%00", "/mnt/mmc/%G1", "/mnt/mmc/%1g", "/mnt/mmc/%4", "/mnt/mmc/%" };
    for (unsigned i = 0; i < sizeof undecodable / sizeof *undecodable; ++i)
        assert(is(page("folder", undecodable[i], ""), "Q2SPOT/1\n7\tok\tFolder unavailable\t\n"));
    assert(is(page("folder", MUSIC, "%zz"), "Q2SPOT/1\n7\tok\tFolder unavailable\t\n"));

    /* Nothing outside the card, and no song that is a link to outside. */
    assert(!symlink("/etc", at(MUSIC "/100% Hits/etc")) && !symlink("/etc/passwd", at(MUSIC "/100% Hits/passwd.mp3")));
    static const char *const outside[] = { "/etc", "/mnt/mmc/../../etc", "/mnt/mmc/Music/100%25 Hits/etc", "/mnt/mmc/Music/none", "/mnt/mmc/Music/one.mp3", "" };
    for (unsigned i = 0; i < sizeof outside / sizeof *outside; ++i) assert(is(page("folder", outside[i], ""), UNAVAILABLE));
    assert(!strstr(page("folder", MUSIC "/100%25 Hits", ""), "passwd") && !ringtone_load(&app, MUSIC "/100% Hits/passwd.mp3"));
}

/* Songs and folders named in every way, more than two pages of them: each is offered once, in whatever order. */
static void check_names(void)
{
    static const char *const starts[] = { "ABBA", "Zero 7", "deadmau5", "x & y + #1", "\xc3\x89t\xc3\xa9", "\xc3\xa9t\xc3\xa9", "\xe5\x91\xa8" };
    static const char *const kinds[] = { ".mp3", ".MP3", ".Flac", ".WAV", "" }; /* the last is a folder */
    enum { COUNT = 98 }; /* the first page then ends among the letters, where ignoring capitals changes the order */
    static char rows[COUNT][256];
    mkdir(at(MUSIC "/Rock + Pop"), 0755);
    for (int i = 0; i < COUNT; ++i) {
        const char *kind = kinds[i % 5];
        char name[64], path[PATH_SIZE];
        snprintf(name, sizeof name, "%s %02d%s", starts[i % 7], i, kind);
        snprintf(path, sizeof path, MUSIC "/Rock + Pop/%s", name);
        if (*kind) put_file(path, "song");
        else assert(!mkdir(at(path), 0755));
        snprintf(rows[i], sizeof rows[i], "%s\t%s\t\t" MUSIC "/Rock + Pop/%s\t\n", *kind ? "screen\tringtone" : "list\tfolder", name, name);
    }
    for (order = 0; order < 3; ++order) {
        char cursor[256] = "";
        int offered = 0, seen[COUNT] = { 0 };
        do {
            const char *got = page("folder", MUSIC "/Rock + Pop", cursor);
            assert(!strncmp(got, OK, strlen(OK) - 1));
            got += strlen(OK) - 1;
            snprintf(cursor, sizeof cursor, "%.*s", (int)strcspn(got, "\n"), got);
            for (int i = 0; i < COUNT; ++i) seen[i] += strstr(got, rows[i]) != NULL;
            for (; (got = strchr(got, '\n')) && got[1]; ++got) ++offered;
            assert(offered <= COUNT);
        } while (*cursor);
        assert(offered == COUNT);
        for (int i = 0; i < COUNT; ++i) assert(seen[i] == 1);
    }
}

/* A name in letters of three bytes each: whole in the editor, and one of more than 255 bytes can be chosen. */
static void check_long_names(void)
{
    static const char some[] = "1 " TEN TEN TEN TEN ".mp3";
    mkdir(at(MUSIC "/Thai"), 0755);
    char path[PATH_SIZE];
    snprintf(path, sizeof path, MUSIC "/Thai/%s", some);
    put_file(path, "song");
    assert(ringtone_load(&app, path) && !strcmp(app.clip_title, some));
    put_file(MUSIC "/Thai/" LONG, "song");
    for (order = 0; order < 3; ++order) {
        const char *got = page("folder", MUSIC "/Thai", "");
        assert(!strncmp(got, OK, strlen(OK)) && strstr(got, "screen\tringtone\t" LONG "\t\t" MUSIC "/Thai/" LONG "\t\n") && strstr(got, some));
    }
    assert(ringtone_load(&app, MUSIC "/Thai/" LONG) && !strcmp(app.clip_path, MUSIC "/Thai/" LONG));
    assert(strlen(app.clip_title) == 255 && !strncmp(app.clip_title, LONG, 255)); /* far more than the line shows */
}

static int phone;
static void connects(const char *request)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s", at("/tmp/q2-utilities.browse.sock"));
    phone = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(!connect(phone, (struct sockaddr *)&a, sizeof a));
    if (request) assert(write(phone, request, strlen(request)) == (ssize_t)strlen(request) && !shutdown(phone, SHUT_WR));
}
static int runs_short(int at_turn)
{
    char got[256];
    switch (at_turn) {
    case 0: accept_error = EMFILE; return 1;
    case 1: accept_error = ENOMEM; now_ms += 5000; return 1;
    case 2: assert(rings("alarm.mp3")); connects("Q2SPOT/1\n7\ttimer\t\t\n"); return 1;
    case 3: got[read(phone, got, sizeof got - 1)] = 0; assert(!strncmp(got, OK, strlen(OK))); close(phone); raise(SIGTERM); return 0;
    }
    assert(0);
    return 0;
}
static int serve(int at_turn)
{
    char got[256];
    switch (at_turn) {
    case 0: assert(there("/tmp/q2-utilities.state") && silent()); now_ms += 5000; return 0;
    case 1: assert(rings("alarm.mp3")); connects("Q2SPOT/1\n7\ttimer\t\t\n"); return 1;
    case 2: got[read(phone, got, sizeof got - 1)] = 0; assert(!strncmp(got, OK, strlen(OK))); close(phone); errno = EINTR; return -1;
    case 3: connects("Q2SPOT/1\n7\tmenu\t\t\n"); close(phone); return 1;     /* gone before its answer */
    case 4: connects(NULL); return 1;                                          /* says nothing: not waited for long */
    case 5: assert(read(phone, got, 1) == 0); close(phone); accept_error = EINTR; return 1;
    case 6: connects("Q2SPOT/1\n7\ttimer\t\t\n"); return 1;
    case 7: assert(read(phone, got, sizeof got) > 0); close(phone); assert(ticks == 8); raise(SIGTERM); return 0;
    }
    assert(0);
    return 0;
}
static int breaks(int at_turn) { assert(!at_turn); accept_error = EBADF; return 1; }
static int leaves(int at_turn) { assert(!at_turn); raise(SIGTERM); return 0; }
static int comes_back(int at_turn)
{
    char got[256];
    switch (at_turn) {
    case 0: assert(silent() && !there("/tmp/q2-utilities.timer") && !there("/tmp/q2-utilities.state")); connects("Q2SPOT/1\n7\ttimer\t\t\n"); return 1;
    case 1: got[read(phone, got, sizeof got - 1)] = 0; assert(!strncmp(got, OK, strlen(OK))); close(phone);
        alarm_deadline(now_ms + 1000); now_ms += 3600000; return 0; /* the next one, and the service itself is held up for as long */
    case 2: assert(rings("alarm.mp3")); raise(SIGTERM); return 0;
    }
    assert(0);
    return 0;
}
/* It sleeps until the alarm is due, and at once knows of one that is set, changed or taken back meanwhile. */
static int sleeps(int at_turn)
{
    bool held = there("/tmp/q2-utilities.state");
    switch (at_turn) {
    case 0: assert(may_sleep == 30000 && !held); alarm_deadline(now_ms + 1000); return 1;
    case 1: assert(may_sleep == 1000 && held); alarm_deadline(0); return 1;
    case 2: assert(may_sleep == 30000 && !held && silent()); alarm_deadline(now_ms + 40000); return 1;
    case 3: assert(may_sleep == 30000 && held); now_ms += 30000; return 0;
    case 4: assert(may_sleep == 10000 && held && silent()); now_ms += 10000; return 0;
    case 5: assert(may_sleep == 30000 && !held && rings("alarm.mp3")); alarm_deadline(now_ms + 60000); no_handle = true; return 1;
    case 6: assert(may_sleep == 250); no_handle = false; now_ms += 250; return 0; /* the alarm is still to come */
    case 7: assert(may_sleep == 30000 && held); raise(SIGTERM); return 1; /* just before it falls asleep: it does not */
    }
    assert(0);
    return 0;
}
/* The Timer never waits for a service that takes no calls. */
static int crowded(int at_turn)
{
    assert(!at_turn);
    int next = dup(0); /* the number of the next file */
    close(next);
    alarm(5);
    for (int i = 0; i < 10; ++i) alarm_deadline(now_ms + 5000);
    alarm(0);
    assert(dup(0) == next && !close(next));
    raise(SIGTERM);
    return 0;
}
/* The menu's service keeps answering and keeps the alarm going, until it is told to stop. */
static void check_service(void)
{
    assert(edit(SONG, true));
    alarm_deadline(now_ms + 5000);
    step = serve;
    assert(menu_serve() == 0 && turn == 8 && weather_stopped == 1 && !there("/tmp/q2-utilities.browse.sock"));
    /* While no file or memory is left it cannot answer. The alarm rings all the same, and later it answers again. */
    stopped = turn = 0;
    step = runs_short;
    alarm_deadline(now_ms + 5000);
    assert(menu_serve() == 0 && turn == 4 && weather_stopped == 2);
    no_memory = true;
    alarm(5);
    assert(is(page("menu", "", ""), "")); /* the end of an empty reply, not a wait for one */
    alarm(0);
    no_memory = false;
    stopped = 0;
    turn = 0;
    step = breaks;
    alarm_deadline(now_ms + 5000);
    assert(menu_serve() == 0 && turn == 1 && weather_stopped == 3 && !there("/tmp/q2-utilities.browse.sock"));
    /* A Timer that runs outlives the service, for the next one to ring. */
    alarm_poll();
    assert(silent() && there("/tmp/q2-utilities.state"));
    now_ms += 5000;
    alarm_poll();
    assert(rings("alarm.mp3") && !there("/tmp/q2-utilities.timer"));
    /* One that came due while no service ran, as while a computer had the card, rings only if that was just now. */
    static const struct { int64_t ago; bool rings; } due[] = { { 0, true }, { 60000, true }, { 60001, false }, { 3600000, false } };
    now_ms += 7200000;
    for (unsigned i = 0; i < sizeof due / sizeof *due; ++i) {
        alarm_deadline(now_ms - due[i].ago);
        stopped = turn = 0;
        assert(menu_serve() == 0 && turn == 1 && !there("/tmp/q2-utilities.timer"));
        assert(due[i].rings ? rings("alarm.mp3") : silent());
    }
    no_bind = 1;
    assert(menu_serve() == 1);
    no_bind = 0;
    char deep[200];
    memset(deep, 'd', sizeof deep);
    deep[sizeof deep - 1] = 0;
    setenv("WEATHER_ROOT", deep, 1);
    assert(menu_serve() == 1 && turn == 1);
    unsetenv("WEATHER_ROOT");
    /* A Timer that runs when a computer takes the card. */
    stopped = turn = 0;
    step = leaves;
    alarm_deadline(now_ms + 5000);
    assert(menu_serve() == 0 && turn == 1 && silent() && there("/tmp/q2-utilities.state") && there("/tmp/q2-utilities.timer"));
    now_ms += 3600000;
    stopped = turn = 0;
    step = comes_back;
    assert(menu_serve() == 0 && turn == 3 && !there("/tmp/q2-utilities.timer"));
    stopped = turn = 0;
    step = sleeps;
    assert(menu_serve() == 0 && turn == 8);
    stopped = turn = 0;
    step = crowded;
    assert(menu_serve() == 0 && turn == 1);
    alarm_deadline(0);
    alarm_poll();
    assert(silent() && !there("/tmp/q2-utilities.state"));
}

static void card(const char *folder)
{
    char scratch[] = "/tmp/alarm.XXXXXX", command[PATH_MAX * 4];
    assert(mkdtemp(scratch) && realpath(scratch, root));
    home = folder;
    snprintf(command, sizeof command, "mkdir -p '%s%s' '%s" MUSIC "' '%s/tmp'", root, folder, root, root);
    assert(!system(command));
    put_file(SONG, "song");
    put_file(MUSIC "/two.mp3", "song");
    put_file(in_app("q2-utilities"), "program");
    now_ms = 5000;
    turn = ticks = weather_stopped = stopped = 0;
    check_folder();
    check_alarm();
    check_encoder();
    check_wav();
    check_menu();
    check_songs();
    check_names();
    check_long_names();
    check_service();
    snprintf(command, sizeof command, "rm -rf '%s'", root);
    assert(!system(command));
}
int main(void)
{
    unsetenv("WEATHER_ROOT");
    pid_t child = fork(); /* the app looks for its folder once */
    if (!child) {
        setenv("Q2_APP_DIR", "/mnt/mmc/.q2/apps/utilities", 1);
        card("/mnt/mmc/.q2/apps/utilities");
        exit(0);
    }
    unsetenv("Q2_APP_DIR");
    card("/mnt/mmc/.utilities");
    int status;
    assert(waitpid(child, &status, 0) == child && !status);
    puts("Alarm and ringtone page checks passed");
    return 0;
}
