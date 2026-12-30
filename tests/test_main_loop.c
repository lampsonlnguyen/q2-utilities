/* SPDX-License-Identifier: GPL-3.0-only
 * The app's main() from start to exit, on a stand-in screen, clock, input socket and Calendar worker. What it draws,
 * how it reacts to input and when it wakes up are the app's own code.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include "app.h"
#include "browse.h"
#include "calendar_sync.h"
#include "currency_fetch.h"
#include "look.h"
#include "metronome_audio.h"
#include "q2_lang.h"
#include "worldclock.h"

#define ROOT "build/host/main-loop"
#define LENGTH_FILE ROOT "/length"
#define PAUSED ROOT "/paused" /* what is left of a paused timer */
static unsigned line; /* pixels a row, of which HEIGHT are shown */

/* The screen: two pages in a file, and what the driver was asked. */
static struct fb_var_screeninfo mode;
static struct fb_fix_screeninfo memory_info;
static int no_screen /* below 0: it opens, but cannot be mapped */, no_settings, no_pan, no_bind, pans, private;
static int screen_open(const char *path, int flags, ...)
{
    if (!strcmp(path, LENGTH_FILE)) return open(path, flags);
    assert(!strcmp(path, "/dev/fb0") && (flags & O_CLOEXEC));
    if (no_screen > 0) return -1;
    int fd = memfd_create("screen", MFD_CLOEXEC);
    assert(fd >= 0 && !ftruncate(fd, memory_info.smem_len));
    return fd;
}
static time_t wall;
static int wall_ms; /* and this much of its next second */
static bool slow;   /* a second ends while the next page waits for the screen */
static int screen_ioctl(int fd, unsigned long request, void *out)
{
    (void)fd;
    if (request == FBIOGET_VSCREENINFO) memcpy(out, &mode, sizeof mode);
    else if (request == FBIOGET_FSCREENINFO) memcpy(out, &memory_info, sizeof memory_info);
    else {
        assert(request == FBIOPAN_DISPLAY);
        if (no_pan) return -1;
        ++pans;
        if (slow) slow = false, ++wall, wall_ms = 5;
        mode.yoffset = ((struct fb_var_screeninfo *)out)->yoffset;
        return 0;
    }
    return no_settings ? -1 : 0;
}
static uint32_t *screen, *drawn;
static void *screen_map(void *at, size_t size, int protection, int flags, int fd, off_t offset)
{
    return screen = no_screen < 0 ? MAP_FAILED : mmap(at, size, protection, flags, fd, offset);
}

/* Time passes only while the app waits. */
static int64_t now_ms;
static int now(clockid_t id, struct timespec *ts)
{
    assert(id == CLOCK_MONOTONIC || id == CLOCK_REALTIME);
    *ts = id == CLOCK_REALTIME ? (struct timespec){ wall, wall_ms * 1000000 } : (struct timespec){ now_ms / 1000, now_ms % 1000 * 1000000 };
    return 0;
}
static time_t today(time_t *out) { return out ? *out = wall : wall; }

/* The input socket. step() plays the user: a message, NULL to let the wait run out, or one of these. */
#define HANGUP "hangup"
#define INTERRUPTED "interrupted"
#define BROKEN "broken"
static const char *(*step)(int turn, int wait);
static const char *message, *behind[41]; /* and those that wait behind it, up to a NULL */
static int turn, unlinked, given;
static bool emptied, answered;
static struct app *shown;
static int input_fd;
static int input_bind(int fd, const struct sockaddr *address, socklen_t size)
{
    (void)size;
    input_fd = fd;
    assert(!strcmp(((const struct sockaddr_un *)address)->sun_path, "/tmp/q2-utilities.input.sock"));
    return no_bind ? -1 : 0;
}
#define SUM "/tmp/q2-utilities.sum" /* what was typed when Q2 Pod closed the tool */
#define TASK "/tmp/q2-utilities.task"
#define CLIP "/tmp/q2-utilities.clip"
#define MAP "/tmp/q2-utilities.map"
#define SET "/tmp/q2-utilities.set"
#define DIM "/tmp/q2-utilities.dim"
#define CAPS "/tmp/q2-addon.caps"
#define TOOLS "/tmp/q2-utilities.converter /tmp/q2-utilities.engineering /tmp/q2-utilities.date /tmp/q2-utilities.binary " \
              "/tmp/q2-utilities.metronome /tmp/q2-utilities.random /tmp/q2-utilities.amount " MAP " " CLIP " " SET
static int input_unlink(const char *path)
{
    if (!strcmp(path, "/tmp/q2-utilities.paused")) return unlink(PAUSED);
    if (strncmp(path, "/tmp/", 5)) return unlink(path);
    if (!strcmp(path, SUM) || !strcmp(path, TASK) || !strcmp(path, DIM) || strstr(TOOLS, path)) return unlink(path);
    ++unlinked;
    return 0;
}
static struct tm marked; /* what the page takes for today */
static time_t taken;     /* and for now */
static int fading, faded; /* the pictures of a change that is coming in: of this one, and all */
static bool late;         /* the card waited for them */
static bool halfway(void);
static bool complete(struct app *app, const uint32_t *pixels, int64_t at, time_t utc, const struct tm *day);
static int input_poll(struct pollfd *p, nfds_t n, int wait)
{
    assert(n == 1 && p->events == POLLIN && wait >= 0);
    assert(drawn == screen + mode.yoffset * line); /* what was drawn last is what is on the screen */
    if (!wait) {
        assert(!no_pan && !shown->still && halfway());
        if (!behind[given]) {
            ++faded;
            late |= shown->extra.counter.unsaved;
            assert(++fading < 5); /* it comes to an end */
            p->revents = 0;
            return 0;
        }
    } else
        assert(complete(shown, drawn, now_ms, taken, &marked)); /* the app rests only when it is all there */
    if (shown->screen == CALENDAR || shown->screen == CAL_SETTINGS || shown->screen == CAL_AGENDA)
        assert(!wait || wait == (shown->calendar_status == CAL_SYNC_BUSY ? 250 : 1000)); /* its end is soon seen */
    emptied = false;
    p->revents = POLLIN;
    if (behind[given]) { message = behind[given++]; return 1; }
    memset(behind, 0, sizeof behind);
    given = 0;
    message = step(turn++, wait);
    fading = 0;
    p->revents = 0;
    if (!message) { now_ms += wait; return 0; }
    if (message == (const char *)INTERRUPTED) { errno = EINTR; return -1; }
    if (message == (const char *)BROKEN) { errno = EBADF; return -1; }
    p->revents = message == (const char *)HANGUP ? POLLHUP : POLLIN;
    answered = false;
    return 1;
}
static ssize_t input_recv(int fd, void *out, size_t size, int flags)
{
    (void)fd;
    assert(flags == MSG_DONTWAIT && !emptied);
    if (!message && behind[given]) message = behind[given++];
    if (!message) { emptied = true; errno = EAGAIN; return -1; }
    if (strlen(message) < size) size = strlen(message);
    memcpy(out, message, size); /* no terminator, as from the socket */
    message = NULL;
    return (ssize_t)size;
}
static int new_socket(int domain, int type, int protocol)
{
    return no_bind == 2 ? -1 : socket(domain, type, protocol);
}
/* The player's settings, read when the app starts and at every full minute (Auto Light Mode follows the clock). */
#define STOPWATCH_KEPT "/tmp/q2-utilities.stopwatch"
static int settings_read, stopwatch_writes;
static FILE *settings_open(const char *path, const char *how)
{
    if (!strcmp(path, LOOK_CONFIG)) ++settings_read;
    if (!strcmp(path, STOPWATCH_KEPT ".new")) ++stopwatch_writes;
    if (!strcmp(path, "/tmp/q2-utilities.timer")) path = ROOT "/timer"; /* when the pending alarm rings */
    if (!strcmp(path, "/tmp/q2-utilities.paused")) path = PAUSED;
    /* By name, not by look.h's: these are where Q2 Pod has them. Only check_settings() writes any. */
    if (!strcmp(path, "/mnt/data/config.ini")) path = ROOT "/config.ini";
    if (!strcmp(path, "/mnt/data/q2pod-theme")) path = ROOT "/q2pod-theme";
    return fopen(path, how);
}
static int no_new_rights;
static int no_dumps(int option, unsigned long a, unsigned long b, unsigned long c, unsigned long d)
{
    if (option == PR_SET_NO_NEW_PRIVS) assert(!b && !c && !d); /* or the kernel refuses it */
    if (option == PR_SET_DUMPABLE && !a) ++private;
    if (option == PR_SET_NO_NEW_PRIVS && a == 1) ++no_new_rights;
    return 0;
}
static int said;         /* of the ringtone */
static void watch(struct app *app, uint32_t *pixels, unsigned stride, int64_t at, time_t utc, const struct tm *day)
{
    shown = app;
    marked = *day;
    taken = utc;
    said = app->clip_status;
    assert(stride == line && at == now_ms && utc == wall);
    drawn = pixels;
    /* Never into the page that is on the screen, while there are two. */
    if (memory_info.smem_len >= 2 * WIDTH * line * 4 && !no_pan)
        assert(pixels == screen + (mode.yoffset ? 0 : WIDTH) * line);
}

/* Whether a page has all that one drawn in full has. */
static bool complete(struct app *app, const uint32_t *pixels, int64_t at, time_t utc, const struct tm *day)
{
    static uint32_t full[WIDTH * (HEIGHT + 8)];
    app_draw(app, full, line, at, utc, day);
    for (int x = 0; x < WIDTH; ++x)
        if (memcmp(full + (unsigned)x * line, pixels + (unsigned)x * line, HEIGHT * sizeof *full)) return false;
    return true;
}
/* Whether the page on the screen is in the middle between the one before and the one to come. */
static bool halfway(void)
{
    static uint32_t full[WIDTH * (HEIGHT + 8)];
    const uint32_t *before = screen + (mode.yoffset ? 0 : WIDTH) * line;
    app_draw(shown, full, line, now_ms, taken, &marked);
    for (int x = 0; x < WIDTH; ++x)
        for (int y = 0; y < HEIGHT; ++y) {
            uint32_t to = full[(unsigned)x * line + (unsigned)y], from = before[(unsigned)x * line + (unsigned)y], is = drawn[(unsigned)x * line + (unsigned)y];
            for (int part = 0; part < 24; part += 8)
                if ((is >> part & 255) != ((to >> part & 255) + (from >> part & 255)) / 2) return false;
            if (is >> 24 != 255) return false;
        }
    return true;
}
/* The first page after input, and what its file on the card had by then. */
static struct app answer;
static char card_then[64];
static const char *card_file = "";
static const char *says(const char *path);
static bool part; /* of the last page only the rows that move were drawn */
static void draw_running(struct app *app, uint32_t *pixels, unsigned stride, int64_t at, time_t utc, const struct tm *day, int *whole)
{
    watch(app, pixels, stride, at, utc, day);
    if (!answered) {
        answered = true;
        answer = *app;
        snprintf(card_then, sizeof card_then, "%s", says(card_file));
    }
    uint32_t corner = *pixels; /* in the last row; what is drawn is never 0 */
    *pixels = 0;
    app_draw_running(app, pixels, stride, at, utc, day, whole);
    part = !*pixels;
    if (part) *pixels = corner;
    assert(complete(app, pixels, at, utc, day));
}

/* Whether the page on the screen says that there never was a sync. */
static bool says_never(void)
{
    static uint32_t page[WIDTH * (HEIGHT + 8)];
    struct app never = *shown;
    strcpy(never.calendar_last, "Last Synced: Never");
    app_draw(&never, page, line, now_ms, wall, &marked);
    for (int x = 0; x < WIDTH; ++x)
        if (memcmp(page + (unsigned)x * line, drawn + (unsigned)x * line, HEIGHT * sizeof *page)) return false;
    return true;
}

/* What a file in /tmp says, "" without one; and what Q2 Pod or the menu service writes there. */
#define SOUND "/tmp/q2-utilities.audio"
#define SONG "/tmp/q2-utilities.play"
#define IN_USE "/tmp/q2-addon.seen"
#define PAUSE "/tmp/q2-utilities.sleep"
static const char *says(const char *path)
{
    static char text[64];
    FILE *f = fopen(path, "r");
    text[f ? fread(text, 1, sizeof text - 1, f) : 0] = 0;
    if (f) fclose(f);
    return text;
}
static void write_there(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}

/* The parts of the app next to the main loop. */
static int alarms, loads, applies, apply_ok, metro_starts, metro_stops, metro_bpm, served;
static int metro_opens = 1, metro_alive; /* what a start answers, 0 for a busy device or the one it has; whether it plays */
static int64_t alarm_due, metro_since;
static char metro_device[128];
bool menu_screen(const char *uri, enum screen *out)
{
    static const struct { const char *uri; enum screen screen; } known[] = {
        { "timer", COUNTDOWN }, { "stopwatch", STOPWATCH }, { "calendar", CALENDAR }, { "metronome", METRONOME },
        { "ringtone", RINGTONE }, { "converter", CONVERTER }, { "pomodoro", POMODORO }, { "currency", CURRENCY },
        { "calculator", CALCULATOR }, { "todo", TODO }, { "engineering", ENGINEERING }, { "date", DATE_CALC }, { "binary", BINARY },
        { "random", RANDOMIZER }, { "world-clock", WORLD_CLOCK }, { "counter", EVENT_COUNTER } };
    for (unsigned i = 0; i < sizeof known / sizeof *known; ++i)
        if (!strcmp(uri, known[i].uri)) { *out = known[i].screen; return true; }
    return false;
}
static volatile sig_atomic_t told; /* the signal that a ringtone being saved knows of */
void browse_stop(int sig) { told = sig; }
int menu_serve(void) { assert(no_new_rights == 1); ++served; return 7; }
static bool expect_length_link;
void alarm_deadline(int64_t due)
{
    if (expect_length_link) {
        struct stat st;
        assert(due && !lstat(LENGTH_FILE, &st) && S_ISLNK(st.st_mode)); /* alarm first */
    }
    ++alarms;
    alarm_due = due;
}
static int song_seconds = 60;
static bool ringtone_there = true, closed_meanwhile;
static const char *const *pressed_meanwhile;
bool ringtone_saved(void) { return ringtone_there; }
bool ringtone_load(struct app *app, const char *context)
{
    /* This takes seconds: the page is on the screen by now, in the right look, and says so. */
    assert(++loads == 1 && said == 2 && !app->clip_status && settings_read == 1 && (no_pan || pans == 1) && drawn == screen + mode.yoffset * line);
    assert(app->clip_keys == input_fd); /* where Return would come from */
    app->clip_status = 2;
    assert(complete(app, drawn, now_ms, wall, &marked));
    app->clip_status = 0;
    if (closed_meanwhile) raise(SIGTERM);
    for (int i = 0; pressed_meanwhile && pressed_meanwhile[i]; ++i) behind[i] = pressed_meanwhile[i];
    app->clip_duration = song_seconds;
    app->clip_length = 20;
    snprintf(app->clip_path, sizeof app->clip_path, "%s", context ? context : "");
    return context != NULL;
}
bool ringtone_apply(struct app *app, bool save)
{
    assert(app->clip_status == 2 && app->clip_request == 1 + save);
    assert(complete(app, drawn, now_ms, wall, &marked)); /* this takes seconds too */
    ++applies;
    return apply_ok;
}
int metro_worker_start(const char *device, const char *volume) { ++metro_starts; snprintf(metro_device, sizeof metro_device, "%s %s", device, volume); metro_alive |= metro_opens; return metro_opens; }
bool metro_worker_alive(void) { return metro_alive; }
void metro_worker_update(const MetronomeState *state) { metro_bpm = state->bpm; metro_since = state->start_ms; }
void metro_worker_stop(void) { assert(!metro_starts || strcmp(says(SOUND), "music")); ++metro_stops; metro_alive = 0; } /* before the sound goes back */

/* The Calendar worker: every operation asked for, and how it ends. */
static char asked[64];
static enum calendar_sync_result outcome;
static int stopped, no_link; /* no_link: the worker forgets the old link when Connect fails */
int calendar_operation_start(enum calendar_operation op, const char *base, const char *cache)
{
    assert(!strcmp(base, "https://helper.example") && !strcmp(cache, ROOT "/calendar.json"));
    strcat(asked, op == CAL_OP_PAIR ? "P" : op == CAL_OP_STATUS ? "?" : op == CAL_OP_SYNC ? "S" : "D");
    outcome = CAL_SYNC_BUSY;
    return 1;
}
int calendar_sync_start(const char *base, const char *cache) { return calendar_operation_start(CAL_OP_SYNC, base, cache); }
enum calendar_sync_result calendar_sync_poll(void) { return outcome; }
const char *calendar_pairing_url(void) { return no_link ? "" : "https://helper.example/authorize?code=abc"; }
/* What is kept for later is on file before the wait for the network, which may be longer than Q2 Pod's patience. */
static uint32_t kept_by_then;
static int ended; /* by _exit(): exit() would clean up under a request that was left behind */
static uint32_t kept(void)
{
    char list[] = SUM " " TASK " " PAUSED " " ROOT "/currency-pair.txt " TOOLS;
    uint32_t sum = 0;
    for (char *path = strtok(list, " "); path; path = strtok(NULL, " "))
        for (const char *c = says(path); *c; ++c) sum = sum * 31 + (unsigned char)*c;
    return sum;
}
void calendar_sync_stop(void) { ++stopped; kept_by_then = kept(); }

/* The currency worker. */
static int fetches, fetch_stops, no_worker;
static enum currency_fetch fetching;
bool currency_fetch_start(const char *cache, const char *log)
{
    assert(!strcmp(cache, ROOT "/currency.txt") && !strcmp(log, ROOT "/currency-error.txt"));
    if (no_worker) return false;
    ++fetches;
    fetching = CURRENCY_FETCH_BUSY;
    return true;
}
enum currency_fetch currency_fetch_poll(CurrencyRates *out)
{
    enum currency_fetch now_is = fetching;
    if (now_is == CURRENCY_FETCH_DONE) {
        *out = (CurrencyRates){ .published = wall - 3600, .fetched = wall };
        for (int i = 0; i < 40; ++i) out->rate[i] = i + 1;
        assert(currency_save(ROOT "/currency.txt", out));
    }
    if (now_is != CURRENCY_FETCH_BUSY) fetching = CURRENCY_FETCH_IDLE;
    return now_is;
}
void currency_fetch_stop(void) { ++fetch_stops; fetching = CURRENCY_FETCH_IDLE; }

/* The language is the real one, from the same settings. */
static int language(const char *data, const char *files)
{
    assert(!strcmp(data, "/mnt/data"));
    return q2l_init(ROOT, files);
}
#define q2l_init language
#define open screen_open
#define ioctl screen_ioctl
#define mmap screen_map
#define clock_gettime now
#define time today
#define fopen settings_open
#define socket new_socket
#define bind input_bind
#define unlink input_unlink
#define poll input_poll
#define recv input_recv
#define prctl no_dumps
static bool early; /* the last pair was saved in the middle of a change */
static bool pair_save(const char *path, int from, int to)
{
    early = !complete(shown, drawn, now_ms, taken, &marked);
    return currency_pair_save(path, from, to);
}
#define currency_pair_save pair_save
#define app_draw_running draw_running
#define METRO_AUDIO
#define _exit(code) return ended = 1, (code)
#define main app_main
#include "../src/platform_q2.c"
#undef main
#undef _exit
#undef open
#undef unlink
#undef time
#undef fopen
#undef app_draw_running
#undef currency_pair_save

static int open_files(void)
{
    int n = 0;
    DIR *d = opendir("/proc/self/fd");
    while (readdir(d)) ++n;
    closedir(d);
    return n;
}
static void put(const char *name, const char *text)
{
    char path[128];
    snprintf(path, sizeof path, ROOT "/%s", name);
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}
static const char *reported(void)
{
    static char text[128];
    FILE *f = fopen(ROOT "/launch-error.txt", "r");
    text[f ? fread(text, 1, sizeof text - 1, f) : 0] = 0;
    if (f) fclose(f);
    return text;
}
static void healthy(void)
{
    mode = (struct fb_var_screeninfo){ .xres = HEIGHT, .yres = WIDTH, .yres_virtual = 2 * WIDTH, .bits_per_pixel = 32, .red.offset = 16 };
    memory_info = (struct fb_fix_screeninfo){ .line_length = line * 4, .smem_len = 2 * WIDTH * line * 4 };
    no_screen = no_settings = no_pan = no_bind = 0;
}
/* A program does not start on a clean stack: what main() leaves unset holds this, not the zeros it may find by luck. */
static __attribute__((noinline)) void leftovers(void)
{
    char stack[65536];
    memset(stack, 'x', sizeof stack);
    __asm__ volatile("" : : "r"(stack) : "memory"); /* keeps the compiler from leaving it out */
}
/* Runs the app and gives back its exit code. Whatever happens, it lets go of everything it took. */
static char *argv[] = { "q2-utilities", "hw:7", "40", NULL };
static int run_with(int argc, const char *uri, const char *(*user)(int, int))
{
    if (uri) setenv("Q2_URI", uri, 1); else unsetenv("Q2_URI");
    step = user;
    /* Each launch gets a new socket, including when the last one closed with input waiting. */
    memset(behind, 0, sizeof behind);
    given = 0;
    message = NULL;
    emptied = false;
    late = false;
    turn = pans = faded = fading = unlinked = alarms = loads = applies = metro_starts = metro_stops = stopped = private = settings_read = ended = 0;
    asked[0] = 0;
    outcome = CAL_SYNC_IDLE;
    stopping = 0;
    int files = open_files();
    leftovers();
    int code = app_main(argc, argv);
    assert(open_files() == files);
    assert(!stopped || (kept() == kept_by_then && ended));
    return code;
}
static int run(const char *uri, const char *(*user)(int, int)) { return run_with(1, uri, user); }
static const char *nobody(int at, int wait) { (void)at; (void)wait; assert(!"the app should not have started"); return NULL; }
static const char *leave(int at, int wait) { (void)at; (void)wait; return "k u 170"; }

static void refuses(const char *why)
{
    assert(run(NULL, nobody) == 1);
    if (strcmp(reported(), why)) { fprintf(stderr, "reported: %s", reported()); assert(!"the reported reason"); }
    healthy();
}

/* A screen it cannot use is reported and left alone. */
static void check_screens(void)
{
    static const char unusable[] = "Unsupported framebuffer dimensions or pixel format\n";
    healthy(); no_screen = 1; refuses("Could not open /dev/fb0\n");
    no_settings = 1; refuses("Could not read framebuffer settings\n");
    mode.xres = WIDTH; refuses(unusable);
    mode.yres = HEIGHT; refuses(unusable);
    mode.xoffset = 1; refuses(unusable);
    mode.bits_per_pixel = 16; refuses(unusable);
    mode.red.offset = 0; refuses(unusable);
    memory_info.line_length = line * 4 + 2; refuses(unusable);
    memory_info.line_length = HEIGHT * 4 - 4; refuses(unusable);
    memory_info.smem_len = (WIDTH - 1) * line * 4; refuses(unusable);
    mode.yres_virtual = WIDTH - 1; refuses(unusable);
    mode.yoffset = WIDTH + 1; refuses(unusable); /* the page on the screen would end past the memory */
    no_screen = -1; refuses("Could not map the framebuffer\n");
    no_bind = 1; refuses("Could not bind the Q2 Pod input socket\n");
    no_bind = 2; refuses("Could not bind the Q2 Pod input socket\n");
    assert(run("no-such-tool", nobody) == 1);
}

static int fatal;
static const char *few_turns(int at, int wait)
{
    assert(wait == 1000);
    if (at == 1) return INTERRUPTED; /* a signal is no reason to stop */
    if (at < 4) return NULL;
    if (fatal == 1) return HANGUP;
    if (fatal == 2) return BROKEN;
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *minutes_pass(int at, int wait)
{
    (void)wait;
    static const time_t clocks[] = { 1797849059, 1797849060, 1797852660, 1797852661 }; /* 10:30:59, 10:31, 11:31 */
    wall = clocks[at];
    if (at < 3) return "a message that is far longer than any the app knows, and longer than it keeps, so the rest of it is lost";
    wall = 1797849000;
    return "k u 170";
}
/* Drawing alternates between two pages, and the page Q2 Pod had on the screen is put back. */
static void check_pages(void)
{
    for (int before = 0; before < 2; ++before)
        for (fatal = 0; fatal < 3; ++fatal) {
            line = HEIGHT + 8 * (unsigned)before;
            healthy();
            mode.yoffset = before * WIDTH;
            assert(run(NULL, few_turns) == (fatal != 0) && turn == 5 && pans - faded == 5 + 1 && stopped == 1 && unlinked == 2);
            assert(mode.yoffset == (unsigned)before * WIDTH);
            assert(!strcmp(reported(), fatal ? "Q2 Pod input socket stopped responding\n" : ""));
        }
    fatal = 0;
    /* With one page, one that is not at a page's start, or a driver that will not switch, it draws where the screen is. */
    healthy(); memory_info.smem_len = WIDTH * line * 4;
    assert(run(NULL, few_turns) == 0 && !pans);
    healthy(); mode.yoffset = 5;
    no_pan = 1;
    assert(run(NULL, few_turns) == 0 && mode.yoffset == 5);
    healthy(); no_pan = 1;
    assert(run(NULL, few_turns) == 0 && !pans && !mode.yoffset);
    healthy();
    assert(run(NULL, leave) == 0 && turn == 1 && settings_read == 1);
    assert(run(NULL, minutes_pass) == 0 && turn == 4 && settings_read == 3);
    char *menu[] = { "q2-utilities", "--menu", NULL };
    assert(no_new_rights); /* the tools' own */
    no_new_rights = 0;
    assert(app_main(2, menu) == 7 && served == 1);
}

static const char *use_timer(int at, int wait)
{
    CountdownState *t = &shown->extra.countdown;
    switch (at) {
    case 0: assert(wait == 1000 && !alarms); t->remaining_ms = t->preset_ms = 90500; shown->focus = 4; return "k u 218";
    case 1: assert(t->running && alarms == 1 && alarm_due == now_ms + 90500 && wait == 500); return NULL; /* to the next whole second */
    case 2: assert(wait == 1000); now_ms += 250; return "w 0"; /* nothing: the alarm is not set again */
    case 3: assert(wait == 750 && alarms == 1); return "k u 218";
    case 4: assert(!t->running && alarms == 2 && alarm_due == 0 && wait == 1000); return "k u 218";
    case 5: assert(t->running && alarms == 3 && alarm_due == t->due_ms); now_ms = t->due_ms + 5; return "w 0";
    case 6: assert(wait == 1000 || wait == 1); return "k u 170";
    default: assert(at < 12); return "k u 170";
    }
}
/* An alarm outlives the page that set it, and the next Timer page takes it over. */
static const char *set_and_leave(int at, int wait)
{
    (void)wait;
    if (at) return "k u 170";
    shown->extra.countdown.remaining_ms = shown->extra.countdown.preset_ms = 600000;
    shown->focus = 4;
    return "k u 218";
}
static const char *set_and_end(int at, int wait)
{
    if (!at) return set_and_leave(at, wait);
    raise(SIGTERM); /* Q2 Pod closes the page */
    return INTERRUPTED;
}
/* Without a saved ringtone the alarm would be silent: the Timer says so on its page. */
static uint32_t page[2]; /* a sum of the picture */
static const char *sum_page(int at, int wait)
{
    (void)at; (void)wait;
    assert(shown->timer_silent == !ringtone_there);
    page[ringtone_there] = 0;
    for (unsigned i = 0; i < WIDTH * line; ++i) page[ringtone_there] = page[ringtone_there] * 31 + drawn[i];
    return "k u 170";
}
static void check_silent_timer(void)
{
    for (int there = 0; there < 2; ++there) {
        ringtone_there = there;
        assert(run("timer", sum_page) == 0 && turn == 1);
    }
    assert(page[0] != page[1]);
}
static int64_t rings_at, set_length;
static void still_running(void)
{
    const CountdownState *t = &shown->extra.countdown;
    assert(t->running && shown->timer_started && t->due_ms == rings_at && !alarms);
    assert(t->preset_ms == set_length); /* what the ring shows it against */
}
static const char *look_again(int at, int wait)
{
    static const char *const harmless[] = { "w 40", "w -40", "t d 187 10", "t u 187 10", "k u 170" };
    still_running();
    assert(at < 5 && wait == 250); /* to the next whole second */
    return harmless[at];
}
static const char *pause_and_resume(int at, int wait)
{
    const CountdownState *t = &shown->extra.countdown;
    (void)wait;
    switch (at) {
    case 0: still_running(); assert(shown->focus == 4); return "k u 218";
    case 1: assert(!t->running && shown->timer_started && t->remaining_ms == rings_at - now_ms && alarms == 1 && alarm_due == 0); now_ms += 3000; return "k u 218";
    default: assert(t->running && alarms == 2 && alarm_due == rings_at + 3000); return "k u 170";
    }
}
static const char *cancel_alarm(int at, int wait)
{
    (void)wait;
    if (at == 0) { still_running(); return "t d 95 245"; }
    if (at == 1) return "t u 95 245";
    /* What Start runs next is what the pickers show: whole seconds. */
    assert(!shown->extra.countdown.running && !shown->timer_started && shown->extra.countdown.remaining_ms % 1000 == 0 && alarms == 1 && alarm_due == 0);
    return "k u 170";
}
static const char *wait_for_alarm(int at, int wait)
{
    if (at == 0) { still_running(); now_ms = rings_at - wait; return NULL; }
    assert(shown->timer_alarm && !alarms); /* "Time's Up"; the service rings */
    return "k u 170";
}
static const char *no_alarm(int at, int wait)
{
    (void)at;
    assert(!shown->extra.countdown.running && !shown->timer_started && !shown->timer_alarm && wait == 1000);
    return "k u 170";
}
static void check_pending_alarm(void)
{
    /* A failed cache replacement cannot stop the alarm. */
    assert(!unlink(LENGTH_FILE) || errno == ENOENT);
    assert(!mkdir(LENGTH_FILE, 0700));
    assert(run("timer", set_and_end) == 0 && turn == 2 && alarms == 1 && alarm_due == now_ms + 600000);
    assert(!rmdir(LENGTH_FILE));
    put("untouched", "keep me");
    assert(!symlink("untouched", LENGTH_FILE));
    expect_length_link = true;
    assert(run("timer", set_and_leave) == 0 && turn == 2 && alarms == 1 && alarm_due == now_ms + 600000);
    expect_length_link = false;
    struct stat st;
    assert(!strcmp(says(ROOT "/untouched"), "keep me"));
    assert(!lstat(LENGTH_FILE, &st) && S_ISREG(st.st_mode) && !(st.st_mode & 077));
    rings_at = alarm_due;
    set_length = 600000;
    char text[80];
    snprintf(text, sizeof text, "%lld\n", (long long)rings_at);
    put("timer", text);
    assert(run("timer", cancel_alarm) == 0 && turn == 3 && alarms == 1); /* at once: never offers more than was set */
    now_ms += 99750;
    assert(run("timer", look_again) == 0 && turn == 5 && !alarms && unlinked == 2); /* its own socket, not the alarm */
    assert(run("timer", pause_and_resume) == 0 && turn == 3 && alarms == 2);
    /* What is kept is for the alarm that was resumed: of this one, and with a damaged file, only what is left is known. */
    set_length = (rings_at - now_ms + 999) / 1000 * 1000;
    assert(run("timer", cancel_alarm) == 0 && turn == 3 && alarms == 1);
    /* Ignore a link even to plausible data, and never wait for a pipe. */
    snprintf(text, sizeof text, "%lld 600000\n", (long long)rings_at);
    put("other", text);
    assert(!unlink(LENGTH_FILE) && !symlink("other", LENGTH_FILE));
    assert(run("timer", look_again) == 0 && turn == 5);
    assert(!unlink(LENGTH_FILE) && !mkfifo(LENGTH_FILE, 0600));
    assert(run("timer", look_again) == 0 && turn == 5);
    assert(!unlink(LENGTH_FILE));
    static const char *const lengths[] = { "", "%lld\n", "%lld 1000\n", "%lld 600500\n", "%lld 86400000\n", "%lld -600000\n", "%lld long\n",
                                           "%lld 600000extra\n", "%lld 99999999999999999999\n" };
    for (unsigned i = 0; i < sizeof lengths / sizeof *lengths; ++i) {
        snprintf(text, sizeof text, lengths[i], (long long)rings_at);
        write_there(LENGTH_FILE, text);
        assert(run("timer", look_again) == 0 && turn == 5);
    }
    assert(run("timer", wait_for_alarm) == 0 && turn == 2 && !alarms);
    assert(run("timer", no_alarm) == 0 && !alarms); /* it is over */
    static const char *const damaged[] = { "", "soon\n", "0\n", "-5\n", "36000000oops\n", "9223372036854775807\n" };
    for (unsigned i = 0; i < sizeof damaged / sizeof *damaged; ++i) {
        put("timer", damaged[i]);
        assert(run("timer", no_alarm) == 0 && !alarms);
    }
}
/* A paused timer waits for its owner, who may look at another tool, or whose page Q2 Pod may close. */
static int64_t left;
static void still_paused(void)
{
    const CountdownState *t = &shown->extra.countdown;
    assert(!t->running && shown->timer_started && !shown->timer_alarm && t->remaining_ms == left && t->preset_ms == 600000);
}
static const char *pause_and_leave(int at, int wait)
{
    (void)wait;
    if (!at) return set_and_leave(0, 0);
    if (at == 1) { now_ms += 1250; return "k u 218"; }
    left = 600000 - 1250;
    still_paused();
    return "k u 170";
}
static const char *look_at_pause(int at, int wait)
{
    static const char *const harmless[] = { "w 40", "w -40", "t d 187 10", "t u 187 10" };
    still_paused();
    if (at < 4) return harmless[at];
    assert(at == 4 && wait == 1000 && !alarms);
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *go_on(int at, int wait)
{
    (void)wait;
    if (!at) { still_paused(); assert(shown->focus == 4); return "k u 218"; }
    assert(shown->extra.countdown.running && alarms == 1 && alarm_due == now_ms + left);
    return "k u 170";
}
static const char *cancel_pause(int at, int wait)
{
    (void)wait;
    if (!at) { still_paused(); return "t d 95 245"; }
    if (at == 1) return "t u 95 245";
    assert(!shown->timer_started && shown->extra.countdown.remaining_ms == 600000);
    return "k u 170";
}
static const char *short_pause(int at, int wait)
{
    (void)at; (void)wait;
    assert(shown->timer_started && shown->extra.countdown.remaining_ms == 5000 && shown->extra.countdown.preset_ms == 6000);
    return "k u 170";
}
static void check_pause(void)
{
    put("timer", "");
    assert(run("timer", pause_and_leave) == 0 && turn == 3);
    now_ms += 7200000;
    assert(run("timer", look_at_pause) == 0 && turn == 5);
    assert(run("timer", go_on) == 0 && turn == 2);
    assert(run("timer", no_alarm) == 0); /* it rang long ago: the pause does not come back */
    assert(run("timer", pause_and_leave) == 0 && run("timer", cancel_pause) == 0 && turn == 3);
    assert(run("timer", no_alarm) == 0);
    static const char *const damaged[] = { "", "soon\n", "5000\n", "5000 6000", "5000 6000 1\n", "0 6000\n", "-5 6000\n",
                                           "7000 6000\n", "5000 6500\n", "5000 86400000\n", "5000 9223372036854775807\n" };
    for (unsigned i = 0; i < sizeof damaged / sizeof *damaged; ++i) {
        put("paused", damaged[i]);
        assert(run("timer", no_alarm) == 0 && !alarms);
    }
    put("paused", "5000 6000\n"); /* a whole one, so the others are refused for what is wrong with them */
    assert(run("timer", short_pause) == 0 && turn == 1);
    remove(PAUSED);
}
static const char *use_stopwatch(int at, int wait)
{
    if (at == 0) { assert(wait == 1000); return "k u 218"; }
    if (at == 1) { assert(wait == 50 && shown->running); return NULL; }
    return "k u 170";
}
/* It asks for the sound, waits for the answer, and gives the sound back when it is left alone or an alarm rings. */
static const char *use_metronome(int at, int wait)
{
    MetronomeState *m = &shown->extra.metro;
    switch (at) {
    case 0: assert(wait == 1000 && metro_bpm == m->bpm && !strcmp(says(SOUND), "game")); return INTERRUPTED;
    case 1: /* no answer yet: Start works, without clicks */
        assert(!metro_starts && !strcmp(says(SOUND), "game"));
        m->running = true; m->bpm = 77; m->start_ms = now_ms;
        remove(SOUND); /* Q2 Pod was still busy with an earlier "music" */
        return "w 0";
    case 2: assert(!metro_starts && wait == 20 && !strcmp(says(SOUND), "game")); m->running = false; now_ms += 120000; return INTERRUPTED;
    case 3: /* what it has not got yet, it does not give back */
        assert(!metro_starts && !metro_stops && !strcmp(says(SOUND), "game"));
        write_there(SOUND, "plug:bluealsa 40\n");
        m->running = true;
        return INTERRUPTED;
    case 4: /* the pendulum starts again with the first click */
        assert(metro_starts == 1 && !strcmp(metro_device, "plug:bluealsa 40") && metro_bpm == 77 && m->start_ms == now_ms && metro_since == now_ms);
        now_ms += 3600000;
        return INTERRUPTED;
    case 5: assert(m->running && metro_starts == 1 && !metro_stops && m->start_ms == now_ms - 3600000); m->running = false; return "w 0"; /* never while it runs */
    case 6: now_ms += 119999; return INTERRUPTED;
    case 7: assert(!metro_stops && !strcmp(says(SOUND), "plug:bluealsa 40\n")); ++now_ms; return INTERRUPTED;
    case 8: assert(metro_stops == 1 && !strcmp(says(SOUND), "music")); return INTERRUPTED;
    case 9: assert(metro_stops == 1 && !strcmp(says(SOUND), "music")); return "w 0"; /* used again */
    case 10: assert(metro_starts == 1 && !strcmp(says(SOUND), "game")); write_there(SOUND, "plughw:0,0\n"); return INTERRUPTED;
    case 11: assert(metro_starts == 2 && !strcmp(metro_device, "plughw:0,0 h")); m->running = true; return "w 0";
    case 12: assert(m->running && metro_stops == 1 && access(IN_USE, F_OK)); write_there(SONG, "2000 alarm.m3u\n"); return INTERRUPTED;
    case 13: assert(!m->running && metro_stops == 2 && !strcmp(says(SOUND), "music") && !strcmp(says(IN_USE), "1")); return INTERRUPTED;
    case 14: assert(metro_starts == 2 && !strcmp(says(SOUND), "music")); return "w 0"; /* the alarm keeps it until the next input */
    case 15: assert(!strcmp(says(SOUND), "game")); write_there(SOUND, "usb h40\n"); return INTERRUPTED;
    case 16: assert(metro_starts == 3 && !strcmp(metro_device, "usb h40") && metro_stops == 2); m->running = true; remove(SONG); return "w 0";
    case 17: assert(m->running && metro_starts == 3 && metro_stops == 2); return "k u 170"; /* that alarm is over */
    }
    assert(0);
    return NULL;
}
/* A device that is busy, gone, or no longer where the sound goes: Q2 Pod is asked again, and its new answer is used. */
static const char *follow_output(int at, int wait)
{
    MetronomeState *m = &shown->extra.metro;
    (void)wait;
    switch (at) {
    case 0: assert(!strcmp(says(SOUND), "game")); write_there(SOUND, "plug:bluealsa 40\n"); m->running = true; m->start_ms = now_ms - 700; metro_opens = 0; return INTERRUPTED;
    case 1: assert(metro_starts == 1 && m->start_ms == now_ms - 700); return INTERRUPTED; /* busy: no clicks yet */
    case 2: assert(metro_starts == 1 && !strcmp(says(SOUND), "game")); write_there(SOUND, "plug:bluealsa 40\n"); metro_opens = 1; return INTERRUPTED;
    case 3: assert(metro_starts == 2 && m->start_ms == now_ms); now_ms += 5000; return "v 35 35"; /* a key of the headset */
    case 4: assert(metro_starts == 2 && !strcmp(says(SOUND), "game")); write_there(SOUND, "plug:bluealsa 35\n"); metro_opens = 0; return "v 30 30"; /* that answer is old already */
    case 5: assert(metro_starts == 2 && !strcmp(says(SOUND), "game")); write_there(SOUND, "plug:bluealsa 30\n"); return INTERRUPTED;
    case 6: /* the beat went on; then the headset is gone */
        assert(metro_starts == 3 && !strcmp(metro_device, "plug:bluealsa 30") && !metro_stops && m->start_ms == now_ms - 5000);
        metro_alive = 0;
        return INTERRUPTED;
    case 7: assert(!strcmp(says(SOUND), "game")); write_there(SOUND, "plughw:0,0\n"); metro_opens = 1; return INTERRUPTED;
    case 8: assert(metro_starts == 4 && !strcmp(metro_device, "plughw:0,0 h") && m->start_ms == now_ms); m->running = false; return "w 0";
    case 9: now_ms += 119999; return INTERRUPTED;
    case 10: assert(metro_starts == 4 && !metro_stops); return "v 35"; /* nobody touched it */
    case 11: assert(!strcmp(says(SOUND), "game")); write_there(SOUND, "plughw:0,0\n"); ++now_ms; metro_opens = 0; return INTERRUPTED;
    case 12: /* too late to be opened, so it goes back at once */
        assert(metro_starts == 4 && metro_stops == 1 && !strcmp(says(SOUND), "music"));
        return "v 36"; /* sent before Q2 Pod has read it */
    case 13: assert(!strcmp(says(SOUND), "music")); return "w 0"; /* used again */
    case 14: assert(!strcmp(says(SOUND), "game")); write_there(SONG, "5000 alarm.m3u\n"); return INTERRUPTED;
    case 15: assert(metro_stops == 1 && !strcmp(says(SOUND), "game")); write_there(SOUND, "usb h40\n"); return INTERRUPTED; /* the answer would replace "music" */
    case 16: assert(metro_starts == 4 && metro_stops == 2 && !strcmp(says(SOUND), "music")); return "w 0"; /* the alarm has it */
    case 17: assert(!strcmp(says(SOUND), "game")); write_there(SOUND, "usb h40\n"); return INTERRUPTED;
    case 18: assert(metro_starts == 5); write_there(SONG, "6000 alarm.m3u\n"); return INTERRUPTED; /* busy, and another alarm */
    case 19: assert(metro_stops == 3 && !strcmp(says(SOUND), "music")); remove(SOUND); metro_opens = 1; return "k u 170"; /* not asked for once more */
    }
    assert(0);
    return NULL;
}
/* A focus outlives the app, which Q2 Pod closes when it is left alone. */
static int64_t focus_due;
static const char *start_focus(int at, int wait)
{
    if (at == 0) { assert(wait == 1000 && !shown->extra.pomo.running); return "k u 218"; }
    assert(shown->extra.pomo.running && wait == (at == 1 ? 1000 : 750)); /* to the next whole second */
    focus_due = shown->extra.pomo.due_ms;
    now_ms += 250;
    if (at == 1) return "w 0";
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *find_focus(int at, int wait)
{
    const PomodoroState *p = &shown->extra.pomo;
    if (at == 0) { assert(p->running && p->due_ms == focus_due && !p->phase && wait <= 1000); now_ms = focus_due; return "w 0"; }
    if (at == 1) { assert(p->running && p->phase == 1 && p->sessions == 1); return NULL; }
    return "k u 170";
}
static const char *find_break(int at, int wait)
{
    (void)at; (void)wait;
    assert(shown->extra.pomo.phase == 1 && shown->extra.pomo.sessions == 1 && shown->extra.pomo.running);
    return "k u 170";
}
/* So does the stopwatch, with its laps: running, paused and set back. */
static int64_t first_start, stopped_at;
static const char *start_laps(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0: assert(!shown->running && !shown->elapsed && !shown->lap_count); first_start = now_ms; return "k u 218";
    case 1: assert(shown->running); now_ms += 61000; return "t d 60 280"; /* Lap */
    case 2: return "t u 60 280";
    case 3: assert(shown->lap_count == 1 && shown->laps[0] == 61000); now_ms += 5000; return "t d 60 280";
    case 4: return "t u 60 280";
    }
    assert(at == 5 && shown->lap_count == 2);
    raise(SIGTERM);
    return INTERRUPTED;
}
static bool two_laps(void) { return shown->lap_count == 2 && shown->laps[0] == 5000 && shown->laps[1] == 61000 && shown->lap_mark == 66000; }
static const char *find_running(int at, int wait)
{
    if (at == 0) { assert(wait == 50 && shown->running && two_laps() && shown->elapsed + now_ms - shown->started == now_ms - first_start); return "k u 218"; }
    assert(!shown->running);
    stopped_at = shown->elapsed;
    assert(stopped_at == now_ms - first_start);
    return "k u 170";
}
static const char *find_paused(int at, int wait)
{
    (void)wait;
    if (at == 0) { assert(!shown->running && two_laps() && shown->elapsed == stopped_at); return "k u 218"; }
    if (at == 1) { assert(shown->running); now_ms += 1000; return "k u 218"; }
    if (at == 2) { assert(!shown->running && shown->elapsed == stopped_at + 1000); return "t d 60 280"; } /* Reset */
    if (at == 3) return "t u 60 280";
    assert(!shown->elapsed && !shown->lap_count);
    return at == 4 ? "k u 218" : "k u 170"; /* started again: the old laps are gone */
}
static const char *find_again(int at, int wait)
{
    (void)wait;
    assert(!at && shown->running && !shown->elapsed && !shown->lap_count && now_ms - shown->started == 700);
    return "k u 170";
}
static const char *find_nothing(int at, int wait)
{
    (void)wait;
    assert(!at && !shown->running && !shown->elapsed && !shown->lap_count);
    return "k u 170";
}
static void check_stopwatch(void)
{
    remove(STOPWATCH_KEPT);
    assert(run("stopwatch", leave) == 0 && !stopwatch_writes);
    assert(run("stopwatch", start_laps) == 0 && !access(STOPWATCH_KEPT, F_OK));
    assert(stopwatch_writes == 3); /* Start and two laps */
    now_ms += 600000;
    assert(run("stopwatch", find_running) == 0 && turn == 2);
    now_ms += 3600000;
    assert(run("stopwatch", find_paused) == 0 && turn == 6);
    now_ms += 700;
    int writes = stopwatch_writes;
    assert(run("stopwatch", find_again) == 0);
    assert(stopwatch_writes == writes); /* looking at the time changes nothing */
    int64_t later = now_ms;
    now_ms = 1000; /* the clock starts again: what is left is not from now */
    assert(run("stopwatch", find_nothing) == 0);
    now_ms = later;
    remove(STOPWATCH_KEPT);
    /* Only what this app can have written is taken. */
    static const char *const broken[] = { "", "1 5000 0 0 0 0 0 0", "2 5000 0 0 0 0 0 0 0", "-1 5000 0 0 0 0 0 0 0", "1 9001 0 0 0 0 0 0 0",
        "1 -1 0 0 0 0 0 0 0", "0 5000 9001 0 0 0 0 0 0", "0 5000 -1 0 0 0 0 0 0", "0 5000 0 9001 0 0 0 0 0", "0 5000 0 -1 0 0 0 0 0",
        "0 5000 0 0 4 9001 0 0 0", "0 5000 0 0 4 0 0 0 -1", "0 5000 0 0 4 0 0 0 0 1", "0 5000 0 0 4 0 0 0 0x\n", "Pomodoro",
        "1 8000 0 5000 1 5000 0 0 0", /* the next lap would be negative */
        "0 5000 1000 1001 1 1001 0 0 0", "1 5000 5001 0 0 0 0 0 0",
        "1 5000 0 0 -1 0 0 0 0", "1 5000 0 0 4294967296 0 0 0 0", "1 5000 0 0 999999999999999999999 0 0 0 0",
        "1 5000 0 1000 2 500 499 0 0", "1 5000 0 1000 5 500 499 1 1" };
    struct app kept = { .elapsed = 77 };
    for (size_t i = 0; i < sizeof broken / sizeof *broken; ++i) assert(!stopwatch_read(&kept, broken[i], 9000) && kept.elapsed == 77 && !kept.running);
    /* Four laps are all on the list, so they add up to the last mark. With five the oldest split has dropped off it. */
    assert(!stopwatch_read(&kept, "0 5000 1000 1000 4 500 200 200 99\n", 9000) && stopwatch_read(&kept, "0 5000 1000 1000 4 500 200 200 100\n", 9000) && kept.elapsed == 1000);
    assert(stopwatch_read(&kept, "1 9000 9000 9000 5 8000 1 2 3\n", 9000) && kept.running && kept.elapsed == 9000 && kept.lap_count == 5 && kept.laps[3] == 3);
}
/* How long it sleeps, and that a tool opened from Q2 Pod's menu closes back to it. */
static void check_tools(void)
{
    assert(run("timer", use_timer) == 0 && turn == 7 && alarms == 3);
    check_silent_timer();
    check_pending_alarm();
    check_pause();
    assert(run("stopwatch", use_stopwatch) == 0 && turn == 3);
    remove(STOPWATCH_KEPT);
    remove(SOUND);
    remove(IN_USE);
    write_there(SONG, "1000 alarm.m3u\n"); /* an earlier alarm */
    assert(run_with(3, "metronome", use_metronome) == 0 && turn == 18 && metro_stops == 3);
    remove(SONG);
    remove(SOUND);
    assert(run("metronome", follow_output) == 0 && turn == 20 && metro_stops == 4);
    remove(SONG);
    remove("/tmp/q2-utilities.pomodoro");
    assert(run("pomodoro", start_focus) == 0);
    now_ms += 5 * 60000;
    assert(run("pomodoro", find_focus) == 0 && turn == 3 && run("pomodoro", find_break) == 0);
    remove("/tmp/q2-utilities.pomodoro");
    assert(run("converter", leave) == 0 && turn == 1 && metro_stops == 1 && !metro_starts);
    assert(access(SOUND, F_OK)); /* the music plays on */
}

/* Q2 Pod closes a tool two minutes after its last input, or after IN_USE was last written. */
static bool in_use(void) { bool yes = !strcmp(says(IN_USE), "1"); remove(IN_USE); return yes; }
static const char *leave_stopwatch(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0: assert(!in_use()); return "k u 218";
    case 1: assert(shown->running && in_use()); now_ms += 59999; return INTERRUPTED;
    case 2: assert(!in_use()); ++now_ms; return INTERRUPTED;
    case 3: assert(in_use()); return "k u 218";
    case 4: assert(!shown->running); now_ms += 60000; return INTERRUPTED;
    }
    assert(at == 5 && !in_use());
    return "k u 170";
}
static const char *leave_timer(int at, int wait)
{
    (void)wait;
    CountdownState *t = &shown->extra.countdown;
    switch (at) {
    case 0: assert(!in_use()); t->remaining_ms = t->preset_ms = 90000; shown->focus = 4; return "k u 218";
    case 1: assert(t->running && in_use()); now_ms += 60000; return "k u 218";
    case 2: assert(!t->running && t->remaining_ms == 30000 && !in_use()); now_ms += 60000; return INTERRUPTED;
    case 3: assert(!in_use()); return "k u 218";
    case 4: assert(t->running && in_use()); now_ms += 30000; return INTERRUPTED;
    case 5: assert(shown->timer_alarm && !in_use()); now_ms += 60000; return INTERRUPTED;
    }
    assert(at == 6 && !in_use());
    return "k u 170";
}
/* Q2 Pod closes a paused timer that is left alone; the pause is there in the next page. */
static const char *leave_paused(int at, int wait)
{
    (void)wait;
    if (!at) return set_and_leave(0, 0);
    if (at == 1) { now_ms += 1250; return "k u 218"; }
    left = 600000 - 1250;
    still_paused();
    raise(SIGTERM);
    return INTERRUPTED;
}
/* Dismiss and Done silence the alarm, but not the music when none rings. */
static const char *dismiss_alarm(int at, int wait)
{
    (void)wait;
    CountdownState *t = &shown->extra.countdown;
    switch (at) {
    case 0: t->remaining_ms = t->preset_ms = 90000; shown->focus = 4; return "k u 218";
    case 1: case 6: case 9: assert(t->running && alarm_due == t->due_ms); now_ms += 90000; return INTERRUPTED;
    case 2: assert(shown->timer_alarm); write_there(SONG, "3000 alarm.m3u\n"); return "w 0"; /* not what silences it */
    case 3: assert(shown->timer_alarm && access(PAUSE, F_OK)); shown->focus = 4; return "k u 218"; /* Done */
    case 4: assert(!shown->timer_alarm && !strcmp(says(PAUSE), "until 1797849000") && !alarm_due); remove(PAUSE); return INTERRUPTED;
    case 5: assert(access(PAUSE, F_OK)); shown->focus = 4; return "k u 218";
    case 7: assert(shown->timer_alarm); shown->focus = 3; return "k u 218"; /* Dismiss, with no ringtone or before it rings */
    case 8: assert(!shown->timer_alarm && access(PAUSE, F_OK) && !alarm_due); shown->focus = 4; return "k u 218";
    case 10: assert(shown->timer_alarm); write_there(SONG, "4000 alarm.m3u\n"); shown->focus = 3; return "k u 218";
    }
    assert(at == 11 && !shown->timer_alarm && !strcmp(says(PAUSE), "until 1797849000"));
    return "k u 170";
}
static const char *leave_focus(int at, int wait)
{
    (void)wait;
    if (!at) { assert(!in_use()); return "k u 218"; }
    assert(at == 1 && shown->extra.pomo.running && in_use()); /* it makes no sound: its end has to be seen */
    return "k u 170";
}
static const char *leave_pairing(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0: assert(!in_use()); outcome = CAL_SYNC_PENDING; return INTERRUPTED;
    case 1: assert(in_use() && shown->calendar_url[0]); now_ms += 60000; return INTERRUPTED; /* the link is being typed on a phone */
    case 2: assert(in_use()); outcome = CAL_SYNC_AUTH; now_ms += 60000; return INTERRUPTED;
    }
    assert(at == 3 && !in_use());
    raise(SIGTERM);
    return INTERRUPTED;
}
static void check_left_alone(void)
{
    remove(IN_USE);
    assert(run("stopwatch", leave_stopwatch) == 0 && run("timer", leave_timer) == 0);
    assert(run("timer", leave_paused) == 0 && run("timer", go_on) == 0);
    remove(IN_USE);
    put("timer", "");
    remove(PAUSE);
    write_there(SONG, "2000 alarm.m3u\n");
    assert(run("timer", dismiss_alarm) == 0 && turn == 12);
    remove(PAUSE);
    remove(IN_USE);
    remove(SONG);
    assert(run("pomodoro", leave_focus) == 0);
    remove("/tmp/q2-utilities.pomodoro");
    assert(run("calendar", leave_pairing) == 0);
}

/* What runs dims the screen 30 seconds after the last input. A touch only lights it again; a key does its work too. */
static bool dim(void) { return !access(DIM, F_OK); }
static const char *watch_stopwatch(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0: assert(!shown->running); now_ms += 3600000; return INTERRUPTED;
    case 1: assert(!dim()); return "k u 218";
    case 2: assert(shown->running); now_ms += 29999; return INTERRUPTED;
    case 3: assert(!dim()); ++now_ms; return INTERRUPTED;
    case 4: assert(dim()); return "t d 60 280"; /* on Lap */
    case 5: assert(!dim()); return "t m 60 279";
    case 6: return "t u 60 279";
    case 7: assert(shown->running && !shown->lap_count); return "t d 60 280";
    case 8: return "t u 60 280";
    case 9: assert(shown->lap_count == 1); now_ms += 30000; return INTERRUPTED;
    case 10: assert(dim()); return "t d 60 280"; /* its end is lost: the next finger is a new one */
    case 11: return "t d 60 280";
    case 12: return "t u 60 280";
    case 13: assert(shown->lap_count == 2); now_ms += 30000; return INTERRUPTED;
    case 14: assert(dim()); remove(DIM); return INTERRUPTED; /* the screen goes off, and Q2 Pod removes it */
    case 15: assert(!dim()); now_ms += 29999; return "t d 60 280"; /* on again, it is as bright as ever: this one counts */
    case 16: return "t u 60 280";
    case 17: assert(shown->lap_count == 3); now_ms += 30000; return INTERRUPTED;
    case 18: assert(dim()); return "k u 218";
    case 19: assert(!shown->running && !dim()); now_ms += 3600000; return INTERRUPTED; /* paused */
    case 20: assert(!dim()); return "k u 218";
    case 21: now_ms += 30000; return INTERRUPTED;
    }
    assert(at == 22 && shown->running && dim());
    return "k u 170";
}
/* The panel can be bright again before poll returns. Two fingers can also arrive in one read of the queue. */
static const char *wake_and_lap(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0: return "k u 218";
    case 1: assert(shown->running); now_ms += 30000; return INTERRUPTED;
    case 2:
        assert(dim() && !remove(DIM)); /* screen off and on while waiting */
        behind[0] = "t u 60 280";
        return "t d 60 280";
    case 3: assert(!dim() && shown->lap_count == 1); now_ms += 30000; return INTERRUPTED;
    case 4:
        assert(dim());
        behind[0] = "t u 60 280"; /* the wake tap ends */
        behind[1] = "t d 60 280";
        behind[2] = "t u 60 280"; /* the second tap counts */
        return "t d 60 280";
    }
    assert(at == 5 && !dim() && shown->running && shown->lap_count == 2);
    return "k u 170";
}
static const char *watch_timer(int at, int wait)
{
    (void)wait;
    CountdownState *t = &shown->extra.countdown;
    switch (at) {
    case 0: t->remaining_ms = t->preset_ms = 90000; shown->focus = 4; return "k u 218";
    case 1: assert(t->running); now_ms += 30000; return INTERRUPTED;
    case 2: assert(dim()); now_ms = t->due_ms - 1; return NULL;
    case 3: assert(shown->timer_alarm && !dim()); now_ms += 3600000; return INTERRUPTED; /* Time's Up */
    }
    assert(at == 4 && !dim());
    return "k u 170";
}
static const char *watch_focus(int at, int wait)
{
    (void)wait;
    const PomodoroState *p = &shown->extra.pomo;
    switch (at) {
    case 0: return "k u 218";
    case 1: assert(p->running); now_ms += 30000; return INTERRUPTED;
    case 2: assert(dim()); now_ms = p->due_ms - 1; return NULL;
    case 3: assert(p->phase == 1 && !dim()); now_ms += 29999; return INTERRUPTED; /* the break begins */
    case 4: assert(!dim()); ++now_ms; return INTERRUPTED;
    }
    assert(at == 5 && dim());
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *never_dim(int at, int wait)
{
    (void)wait;
    if (!at) return "k u 218";
    assert(!dim() && (shown->running || shown->extra.metro.running));
    now_ms += 60000;
    return at < 3 ? INTERRUPTED : "k u 170";
}
static void check_dimming(void)
{
    static const char *const older[] = { "", "more now\n", "more dimmer undim now\n" };
    remove(CAPS);
    remove(DIM); /* of a check that failed */
    for (int i = 0; i < 4; ++i) {
        assert(run("stopwatch", never_dim) == 0 && turn == 4); /* a Q2 Pod that cannot: the first touch must not be lost */
        remove(STOPWATCH_KEPT);
        if (i < 3) write_there(CAPS, older[i]);
    }
    write_there(CAPS, "more fav now dim gameview\n");
    assert(run("metronome", never_dim) == 0 && turn == 4); /* it is played to */
    assert(run("stopwatch", watch_stopwatch) == 0 && turn == 23 && !dim());
    remove(STOPWATCH_KEPT);
    assert(run("stopwatch", wake_and_lap) == 0 && turn == 6 && !dim());
    assert(run("timer", watch_timer) == 0 && turn == 5);
    assert(run("pomodoro", watch_focus) == 0 && turn == 6 && !dim());
    remove(CAPS);
    remove(STOPWATCH_KEPT);
    remove("/tmp/q2-utilities.pomodoro");
    remove(SOUND);
    remove(IN_USE);
}

static const char *use_clip(int at, int wait)
{
    (void)wait;
    if (at == 0) { assert(loads == 1 && !said && shown->screen == RINGTONE); return "w 0"; }
    assert(at > 1 || !applies);
    if (!--at) { shown->clip_request = 1; return "w 0"; }
    if (at == 1) { assert(applies == 1 && !shown->clip_request && shown->clip_status == (apply_ok ? 1 : -1)); shown->clip_request = 2; return "w 0"; }
    assert(!apply_ok && applies == 2 && shown->clip_status == -1 && !shown->quit); /* not saved: the editor stays open */
    raise(SIGINT);
    return INTERRUPTED;
}
static const char *save_and_close(int at, int wait)
{
    (void)wait;
    assert(!at && !told);
    shown->clip_request = 2;
    raise(SIGTERM); /* Q2 Pod closes the editor as it saves */
    assert(told == SIGTERM);
    return "w 0";
}
/* Only a session that runs keeps its page, so a paused one is closed after two minutes. It waits for as long as it takes. */
static const char *pause_session(int at, int wait)
{
    const PomodoroState *p = &shown->extra.pomo;
    switch (at) {
    case 0: assert(wait == 1000 && !p->running); return "k u 218";
    case 1: assert(p->running && in_use()); now_ms += (7 * 60 + 18) * 1000; return "k u 218";
    }
    assert(at == 2 && !p->running && p->remaining_ms == (17 * 60 + 42) * 1000 && wait == 1000 && !in_use());
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *resume_focus(int at, int wait)
{
    const PomodoroState *p = &shown->extra.pomo;
    switch (at) {
    case 0:
        assert(!p->running && !p->phase && !p->sessions && p->work_minutes == 25 && p->break_minutes == 5 && wait == 1000);
        assert(p->remaining_ms == (17 * 60 + 42) * 1000);
        return "k u 218";
    case 1: assert(p->running && p->due_ms == now_ms + (17 * 60 + 42) * 1000); now_ms = p->due_ms; return "w 0";
    case 2: assert(p->running && p->phase == 1 && p->sessions == 1); now_ms += (2 * 60 + 10) * 1000; return "k u 218";
    }
    assert(at == 3 && !p->running && p->remaining_ms == (2 * 60 + 50) * 1000);
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *resume_break(int at, int wait)
{
    (void)wait;
    const PomodoroState *p = &shown->extra.pomo;
    if (!at) { assert(!p->running && p->phase == 1 && p->sessions == 1 && p->remaining_ms == (2 * 60 + 50) * 1000); return "k u 218"; }
    assert(p->running && p->phase == 1 && p->due_ms == now_ms + (2 * 60 + 50) * 1000);
    return "k u 170";
}
static void check_paused_session(void)
{
    remove("/tmp/q2-utilities.pomodoro");
    remove(IN_USE);
    assert(run("pomodoro", pause_session) == 0);
    now_ms += 3 * 3600000;
    assert(run("pomodoro", resume_focus) == 0);
    now_ms += 9 * 3600000;
    assert(run("pomodoro", resume_break) == 0 && turn == 2);
    remove("/tmp/q2-utilities.pomodoro");
    remove(IN_USE);
}
static void check_ringtone(void)
{
    apply_ok = 1;
    assert(run("ringtone", use_clip) == 0 && applies == 2 && turn == 3 && loads == 1);
    no_pan = 1;
    assert(run("ringtone", use_clip) == 0 && applies == 2 && turn == 3 && loads == 1);
    healthy();
    apply_ok = 0;
    assert(run("ringtone", use_clip) == 0 && applies == 2 && turn == 4);
    told = 0;
    assert(run("ringtone", save_and_close) == 0 && applies == 1 && turn == 1);
    assert(!remove(CLIP)); /* the selection waits for the next time */
}

static bool lists(int day, int page, unsigned count, const char *first)
{
    return shown->screen == CAL_AGENDA && shown->calendar_day == day && shown->calendar_page == page && shown->calendar_agenda_count == count &&
           strstr(shown->calendar_agenda[0], first);
}
/* February 2027: Saturday the 20th is drawn at 307..354, 116..139 and Sunday the 21st at 19..66, 140..163. A finger may land
 * and leave anywhere in there. */
static const char *open_days(int at, int wait)
{
    (void)wait;
    assert(!at || (shown->year == 2027 && shown->month == 1)); /* it stays on the month, though today is in another */
    switch (at) {
    case 0: shown->year = 2027; shown->month = 1; return "t d 307 116";
    case 1: return "t u 354 139";
    case 2: assert(lists(20, 0, 1, "Dentist")); return "k u 170";
    case 3: assert(shown->screen == CALENDAR); shown->focus = 0; return "k u 218";
    case 4: assert(lists(1, 0, 0, "")); return "k u 170";
    case 5: return "t d 19 140";
    case 6: return "t u 66 163";
    case 7: assert(lists(21, 0, 7, "Event 1")); return "k u 218"; /* Next */
    case 8: assert(lists(21, 1, 7, "Event 7")); return "k u 170";
    case 9: shown->focus = 20; return "k u 218";
    case 10: assert(lists(21, 0, 7, "Event 1")); /* its first page again */
    }
    return "k u 170";
}
/* New Year's Eve in New York, at an hour when UTC has the next year already. */
static const char *in_new_york(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0: assert(shown->year == 2026 && shown->month == 11 && marked.tm_mon == 11 && marked.tm_mday == 31); outcome = CAL_SYNC_OK; return "w 0";
    case 1: assert(strstr(shown->calendar_last, "12/31 20:30")); wall = 1798779599; return "w 0";
    case 2: assert(marked.tm_mday == 31); wall = 1798779600; return "w 0"; /* midnight there */
    case 3: assert(marked.tm_year == 127 && marked.tm_mon == 0 && marked.tm_mday == 1);
    }
    return "k u 170";
}
/* The day that is opened, and the day it is where the player is. */
static void check_days(void)
{
    char events[512] = "Q2CAL/1\n2027-02-20\t2027-02-20\tAll day\tDentist\n";
    for (int i = 1; i <= 7; ++i) sprintf(events + strlen(events), "2027-02-21\t2027-02-21\tAll day\tEvent %d\n", i);
    put("calendar.json", events);
    assert(run("calendar", open_days) == 0 && turn == 12);
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
    tzset(); /* localtime_r does not have to look at TZ again */
    wall = 1798767000; /* 2026-12-31 20:30 there */
    assert(run("calendar", in_new_york) == 0 && turn == 4);
    setenv("TZ", "UTC", 1);
    tzset();
    wall = 1797849000;
}

static int64_t since;
static const char *use_calendar(int at, int wait)
{
    (void)wait;
    assert(shown->calendar_connected == (!at || (at >= 9 && at <= 20))); /* neither an error nor a new try changes it */
    switch (at) {
    case 0: /* opened with today's events; the first sync starts by itself */
        assert(private == 1 && shown->screen == CALENDAR && shown->year == 2026 && shown->month == 11 && shown->calendar_counts[21] == 1);
        assert(!strcmp(asked, "S"));
        outcome = CAL_SYNC_AUTH;
        return "w 0";
    case 1: /* not connected: it does not keep asking */
        assert(shown->calendar_status == CAL_SYNC_AUTH);
        now_ms += 3600000;
        return NULL;
    case 2: assert(!strcmp(asked, "S")); shown->screen = CAL_SETTINGS; shown->calendar_request = 1; return "w 0";
    case 3: assert(!strcmp(asked, "SP") && shown->calendar_status == CAL_SYNC_BUSY); outcome = CAL_SYNC_PENDING; since = now_ms; return "w 0";
    case 4: assert(!strcmp(shown->calendar_url, "https://helper.example/authorize?code=abc") && !strcmp(asked, "SP")); now_ms = since + 4999; return "w 0";
    case 5: assert(!strcmp(asked, "SP")); now_ms = since + 5000; return "w 0"; /* the phone may be done: look every 5 seconds */
    case 6: assert(!strcmp(asked, "SP?") && shown->calendar_status == CAL_SYNC_PENDING); outcome = CAL_SYNC_PENDING; since = now_ms; return "w 0";
    case 7: assert(!strcmp(asked, "SP?")); now_ms = since + 5000; return "w 0";
    case 8: assert(!strcmp(asked, "SP??")); outcome = CAL_SYNC_CONNECTED; return "w 0";
    case 9: /* connected: the link goes, and the events come */
        assert(!strcmp(asked, "SP??S") && !shown->calendar_url[0] && shown->calendar_status == CAL_SYNC_BUSY);
        put("calendar.json", "Q2CAL/1\n2026-12-21\t2026-12-22\tAll day\tFair\n2026-12-22\t2026-12-22\t09:00-10:00\tDentist\n");
        outcome = CAL_SYNC_OK;
        strcpy(shown->calendar_url, "old");
        since = now_ms;
        return "w 0";
    case 10:
        assert(shown->calendar_status == CAL_SYNC_OK && !strncmp(shown->calendar_last, "Last Synced: 12/21 ", 19) && strlen(shown->calendar_last) > 22 && !shown->calendar_url[0]);
        assert(shown->calendar_counts[21] == 1 && shown->calendar_counts[22] == 2); /* with the new events */
        shown->calendar_last[0] = 0;
        now_ms = since + 899999;
        return "w 0";
    case 11: /* said once; the next sync after 15 minutes */
        assert(!strcmp(asked, "SP??S") && !shown->calendar_last[0]);
        now_ms = since + 900000;
        return "w 0";
    case 12: assert(!strcmp(asked, "SP??SS")); outcome = CAL_SYNC_ERROR; return "w 0";
    case 13: assert(shown->calendar_status == CAL_SYNC_ERROR && !shown->calendar_last[0] && !strcmp(asked, "SP??SS")); shown->calendar_request = 3; since = now_ms; return "w 0";
    case 14: assert(!strcmp(asked, "SP??SSS")); outcome = CAL_SYNC_ERROR; now_ms = since + 899999; return "w 0";
    case 15: assert(!strcmp(asked, "SP??SSS")); now_ms = since + 900000; return "w 0"; /* also 15 minutes after one asked for */
    case 16: assert(!strcmp(asked, "SP??SSSS")); outcome = CAL_SYNC_ERROR; now_ms += 899999; return "w 0";
    case 17: assert(!strcmp(asked, "SP??SSSS")); now_ms += 1; return "w 0";
    case 18: assert(!strcmp(asked, "SP??SSSSS")); shown->calendar_request = 5; return "w 0";
    case 19: assert(!strcmp(asked, "SP??SSSSSD") && !shown->calendar_request && shown->calendar_status == CAL_SYNC_BUSY); shown->calendar_request = 2; return "w 0"; /* at once */
    case 20: assert(!strcmp(asked, "SP??SSSSSD") && shown->calendar_request == 2); outcome = CAL_SYNC_AUTH; /* the others one at a time */ strcpy(shown->calendar_url, "old"); return "w 0";
    case 21: assert(!strcmp(asked, "SP??SSSSSD?") && !shown->calendar_url[0]); outcome = CAL_SYNC_ERROR; shown->calendar_auto = false; return "w 0";
    /* The events are read again for another year, month, day or page, and only then. */
    case 22: return "w 0";
    case 23: case 25: case 27: case 29: case 31:
        shown->calendar_counts[0] = 99;
        if (at == 25) ++shown->year;
        if (at == 27) shown->month = 0;
        if (at == 29) ++shown->calendar_day;
        if (at == 31) ++shown->calendar_page;
        return "w 0";
    case 24: assert(shown->calendar_counts[0] == 99); return "w 0";
    case 26: case 28: case 30: assert(!shown->calendar_counts[0]); return "w 0";
    case 32: assert(!shown->calendar_counts[0] && !strcmp(asked, "SP??SSSSSD?")); raise(SIGTERM); return INTERRUPTED;
    }
    assert(0);
    return NULL;
}
/* The Wi-Fi fails while the link is typed on a phone: only the helper's answer ends the pairing. */
static const char *pair_on_bad_wifi(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0: outcome = CAL_SYNC_AUTH; shown->screen = CAL_SETTINGS; shown->calendar_request = 1; return "w 0";
    case 1: assert(!strcmp(asked, "SP")); outcome = CAL_SYNC_PENDING; now_ms += 60000; return "w 0";
    case 2: assert(!strcmp(asked, "SP?")); now_ms += 60000; return "w 0"; /* no answer yet: one at a time */
    case 3: assert(!strcmp(asked, "SP?")); outcome = CAL_SYNC_ERROR; return "w 0";
    case 4: /* it looks again; the owner presses Connect again, which fails as well */
        assert(!strcmp(asked, "SP??") && strstr(shown->calendar_url, "code=abc"));
        outcome = CAL_SYNC_ERROR;
        shown->calendar_request = 1;
        return "w 0";
    case 5: assert(!strcmp(asked, "SP??P")); outcome = CAL_SYNC_ERROR; no_link = 1; now_ms += 60000; return "w 0";
    case 6: assert(!strcmp(asked, "SP??P?")); outcome = CAL_SYNC_PENDING; return "w 0";
    case 7: /* the first link still works, until its time is up */
        assert(strstr(shown->calendar_url, "code=abc"));
        outcome = CAL_SYNC_AUTH;
        now_ms += 3600000;
        return "w 0";
    }
    assert(!strcmp(asked, "SP??P?") && !shown->calendar_url[0]);
    no_link = 0;
    raise(SIGTERM);
    return INTERRUPTED;
}
/* A sync that starts and ends while the app sleeps is shown on the open page like any other. */
static const char *sync_quickly(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0: outcome = CAL_SYNC_OK; return "w 0";
    case 1: shown->calendar_last[0] = 0; now_ms += 900000; return "w 0";
    case 2:
        assert(!strcmp(asked, "SS") && !shown->calendar_counts[23]);
        put("calendar.json", "Q2CAL/1\n2026-12-23\t2026-12-23\t09:00-10:00\tDentist\n");
        outcome = CAL_SYNC_OK;
        return "w 0";
    }
    assert(shown->calendar_counts[23] == 1 && shown->calendar_last[0]); /* in the turn that sees its end */
    raise(SIGTERM);
    return INTERRUPTED;
}
/* A second request starts in the same turn that the first one changes the events. */
static const char *queued_calendar(int at, int wait)
{
    assert(wait == 250 && shown->calendar_status == CAL_SYNC_BUSY);
    switch (at) {
    case 0:
        shown->screen = CAL_SETTINGS;
        shown->calendar_request = 3; /* Sync Now while the opening sync runs */
        return "w 0";
    case 1:
        assert(!strcmp(asked, "S") && !shown->calendar_counts[22]);
        put("calendar.json", "Q2CAL/1\n2026-12-22\t2026-12-22\tAll day\tFair\n");
        outcome = CAL_SYNC_OK;
        return "w 0";
    case 2:
        assert(!strcmp(asked, "SS") && shown->calendar_counts[22] == 1);
        shown->calendar_request = 5; /* Disconnect replaces the second sync */
        return "w 0";
    case 3: shown->calendar_request = 1; return "w 0"; /* Connect must wait for Disconnect */
    case 4:
        assert(!strcmp(asked, "SSD") && shown->calendar_saved);
        assert(!unlink(ROOT "/calendar.json"));
        outcome = CAL_SYNC_AUTH;
        return "w 0";
    }
    assert(!strcmp(asked, "SSDP") && !shown->calendar_saved && !shown->calendar_counts[22]);
    raise(SIGTERM);
    return INTERRUPTED;
}
/* A connection that the other side has closed raises SIGPIPE at the next write, which would end the tool. */
static const char *no_server(int at, int wait)
{
    (void)wait;
    raise(SIGPIPE);
    if (at == 0) { assert(!asked[0] && shown->calendar_status == CAL_SYNC_IDLE); shown->calendar_request = 1; return "w 0"; }
    assert(!asked[0] && shown->calendar_status == CAL_SYNC_ERROR);
    raise(SIGTERM);
    return INTERRUPTED;
}
/* Disconnect takes the events off the page that is open; a sign-in that Google refuses leaves them there. */
static unsigned refused;
static const char *disconnects(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0: assert(!strcmp(asked, "S") && shown->calendar_counts[21] == 1); outcome = CAL_SYNC_OK; return "w 0";
    case 1: assert(shown->calendar_status == CAL_SYNC_OK); shown->calendar_day = 21; shown->screen = CAL_AGENDA; return "w 0";
    case 2: assert(shown->calendar_agenda_count == 1 && strstr(shown->calendar_agenda[0], "Dentist")); shown->calendar_request = refused ? 3 : 5; return "w 0";
    case 3: assert(!strcmp(asked, refused ? "SS" : "SD") && shown->calendar_status == CAL_SYNC_BUSY); return "w 0";
    case 4: /* the worker removes the events' file only when the helper has forgotten this Q2 */
        assert(shown->calendar_agenda_count == 1);
        if (!refused) assert(!unlink(ROOT "/calendar.json"));
        outcome = CAL_SYNC_AUTH;
        return "w 0";
    case 5: assert(shown->calendar_status == CAL_SYNC_AUTH && shown->calendar_agenda_count == refused); return "w 0"; /* gone with the status */
    }
    assert(shown->calendar_agenda_count == refused && shown->calendar_counts[21] == refused && !strstr(shown->calendar_agenda[0], "Dentist") == !refused);
    raise(SIGTERM);
    return INTERRUPTED;
}

/* Opened again without Wi-Fi: the saved events are there, so there was a sync. After Disconnect there is none to speak of. */
static bool events_saved;
static const char *open_without_wifi(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0: assert(shown->calendar_counts[21] == events_saved); outcome = CAL_SYNC_ERROR; shown->screen = CAL_SETTINGS; return "w 0";
    case 1: return "w 0";
    }
    assert(shown->calendar_status == CAL_SYNC_ERROR && !shown->calendar_last[0] && says_never() == !events_saved && shown->calendar_connected == events_saved);
    raise(SIGTERM);
    return INTERRUPTED;
}

static void check_calendar(void)
{
    put("calendar.json", "Q2CAL/1\n2026-12-21\t2026-12-21\t09:00-10:00\tDentist\n");
    signal(SIGPIPE, SIG_DFL); /* as Q2 Pod starts it, whatever started this test */
    assert(run("calendar", no_server) == 0 && stopped == 1);
    put("calendar-server.txt", "https://helper.example\r\n");
    for (int i = 0; i < 2; ++i) {
        events_saved = !i;
        if (i) assert(!unlink(ROOT "/calendar.json"));
        assert(run("calendar", open_without_wifi) == 0 && turn == 3);
    }
    put("calendar.json", "Q2CAL/1\n2026-12-21\t2026-12-21\t09:00-10:00\tDentist\n");
    assert(run("calendar", use_calendar) == 0 && turn == 33 && stopped == 1);
    assert(run("calendar", pair_on_bad_wifi) == 0 && turn == 9);
    assert(run("calendar", sync_quickly) == 0 && turn == 4);
    assert(run("calendar", queued_calendar) == 0 && turn == 6);
    for (refused = 0; refused < 2; ++refused) {
        put("calendar.json", "Q2CAL/1\n2026-12-21\t2026-12-21\t09:00-10:00\tDentist\n");
        assert(run("calendar", disconnects) == 0 && turn == 7);
    }
}

/* Rates are asked for once when there are none or they are old, and after that by the button. */
static const char *first_rates(int at, int wait)
{
    struct app *a = shown;
    switch (at) {
    case 0: assert(fetches == 1 && a->currency.status == CURRENCY_FETCH_BUSY && wait == 250); return NULL;
    case 1: fetching = CURRENCY_FETCH_FAILED; return NULL;
    case 2: assert(a->currency.status == CURRENCY_FETCH_FAILED && wait == 1000 && fetches == 1); return NULL;
    case 3: assert(fetches == 1); a->currency.request = true; return NULL;
    case 4: assert(fetches == 2 && !a->currency.request); fetching = CURRENCY_FETCH_DONE; return NULL;
    case 5: assert(a->currency.status == CURRENCY_FETCH_DONE && a->currency.rates.fetched == wall); a->currency.request = true; return NULL;
    case 6: assert(fetches == 2 && !a->currency.request); /* these are not a minute old */
        a->tool_edit = true; a->currency.keys.from = 5; return "w 0";
    case 7: assert(access(ROOT "/currency-pair.txt", F_OK)); a->tool_edit = false; return "w 0"; /* not until it is chosen */
    case 8: assert(!access(ROOT "/currency-pair.txt", F_OK) && !early); a->currency.keys.to = 6; a->tool_edit = true; return "w 0";
    }
    return "k u 170";
}
static const char *kept_rates(int at, int wait)
{
    assert(!at && wait == 1000 && !fetches && shown->currency.rates.fetched && shown->currency.keys.from == 5 && shown->currency.keys.to == 6);
    return "k u 170";
}
static const char *end_currency(int at, int wait)
{
    (void)at; (void)wait;
    strcpy(shown->currency.keys.entry, "1250.5");
    shown->currency.keys.to = 7;
    raise(SIGTERM); /* Q2 Pod closes the page */
    return INTERRUPTED;
}
static const char *old_rates(int at, int wait)
{
    assert(!at && wait == 250 && fetches == 1 && shown->currency.rates.fetched && shown->currency.rates.rate[1] == 2); /* shown meanwhile */
    return "k u 170";
}
static const char *no_thread(int at, int wait)
{
    assert(!at && wait == 1000 && shown->currency.status == CURRENCY_FETCH_FAILED);
    return "k u 170";
}
/* A finger that turns a currency passes others: only the one it stops at is saved. */
static const char *drag_currency(int at, int wait)
{
    static const char *const moves[] = { "t d 60 100", "t m 60 80", "t m 60 60", "t m 60 40" };
    static int from;
    (void)wait;
    if (!at) from = shown->currency.keys.from;
    if (at < 5) assert(!strcmp(says(ROOT "/currency-pair.txt"), "VND AUD\n") && (at < 2) == (shown->currency.keys.from == from));
    return at < 4 ? moves[at] : at == 4 ? "t u 60 40" : "k u 170";
}
static void check_currency(void)
{
    fetches = fetch_stops = 0;
    assert(run("currency", first_rates) == 0 && fetch_stops == 1);
    fetches = 0;
    assert(run("currency", kept_rates) == 0);
    assert(run("currency", end_currency) == 0 && !strcmp(says(ROOT "/currency-pair.txt"), "VND AUD\n"));
    assert(run("currency", drag_currency) == 0 && strcmp(says(ROOT "/currency-pair.txt"), "VND AUD\n"));
    put("currency-pair.txt", "VND AUD\n");
    wall += 2 * 86400;
    assert(run("currency", old_rates) == 0 && fetching == CURRENCY_FETCH_IDLE);
    no_worker = 1;
    assert(run("currency", no_thread) == 0);
    no_worker = 0;
    wall -= 2 * 86400;
}

/* What was typed waits when Q2 Pod closes a tool left alone. Return leaves it behind. */
static const char *type_sum(int at, int wait)
{
    (void)wait;
    if (at) { raise(SIGTERM); return INTERRUPTED; }
    shown->total = 1.0 / 3;
    shown->op = '*';
    shown->entering = true;
    strcpy(shown->number, "12.50");
    return "w 0";
}
static const char *find_sum(int at, int wait)
{
    (void)at; (void)wait;
    assert(shown->screen == CALCULATOR && shown->total == 1.0 / 3 && shown->op == '*' && shown->entering && !strcmp(shown->number, "12.50"));
    return "k u 170";
}
static const char *find_total(int at, int wait) /* after "=": nothing is being typed */
{
    (void)at; (void)wait;
    assert(shown->total == 41.5 && !shown->op && !shown->entering && !strcmp(shown->number, "41.5"));
    return "k u 170";
}
static const char *find_zero(int at, int wait)
{
    (void)at; (void)wait;
    assert(shown->screen == CALCULATOR && !shown->op && !shown->entering && !strcmp(shown->number, "0"));
    return "k u 170";
}
static const char *type_task(int at, int wait)
{
    (void)wait;
    if (!at) { shown->focus = shown->task_count; shown->screen = EDIT_TASK; strcpy(shown->draft, "Buy milk & "); return "w 0"; }
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *find_task(int at, int wait)
{
    (void)wait;
    if (!at) { assert(shown->screen == EDIT_TASK && !strcmp(shown->draft, "Buy milk & ") && !shown->save_failed); return "k u 170"; }
    assert(at == 1 && shown->screen == TODO); /* Return leads to the list, as ever */
    return "k u 170";
}
static const char *find_list(int at, int wait)
{
    (void)at; (void)wait;
    assert(shown->screen == TODO && !*shown->draft);
    return "k u 170";
}
/* The tools with values of their own, and the selection in the Ringtone Editor. */
static ExtraTools set;
static int from, length; /* the selection expected, or to make */
static const char *set_values(int at, int wait)
{
    (void)at; (void)wait;
    for (int card = 0; card < 3; ++card) {
        extra_adjust(&shown->extra, TOOL_CONVERTER, card, 2);
        extra_adjust(&shown->extra, TOOL_ENGINEERING, card, 3);
        extra_adjust(&shown->extra, TOOL_DATE, card, -4);
    }
    extra_action(&shown->extra, TOOL_BINARY, BIN_BASE, now_ms, NULL);
    extra_action(&shown->extra, TOOL_BINARY, 9, now_ms, NULL);
    extra_action(&shown->extra, TOOL_METRONOME, 4, now_ms, NULL);
    extra_adjust(&shown->extra, TOOL_RANDOM, 1, 23);
    extra_action(&shown->extra, TOOL_RANDOM, 0, now_ms, NULL);
    strcpy(shown->currency.keys.entry, "1250.5");
    shown->currency.keys.fresh = false;
    set = shown->extra;
    shown->clip_start = from;
    shown->clip_length = length;
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *find_values(int at, int wait)
{
    (void)at; (void)wait;
    const ExtraTools *now = &shown->extra;
    if (shown->screen == CONVERTER) assert(!memcmp(&now->converter, &set.converter, sizeof set.converter));
    else if (shown->screen == ENGINEERING) assert(!memcmp(&now->engineering, &set.engineering, sizeof set.engineering));
    else if (shown->screen == DATE_CALC) assert(!memcmp(&now->date, &set.date, sizeof set.date));
    else if (shown->screen == METRONOME) assert(now->metro.bpm == 130 && !now->metro.running);
    else if (shown->screen == RANDOMIZER) assert(now->random.hi == 123 && now->random.result == set.random.result && now->random.before_count == 1);
    else if (shown->screen == CURRENCY) assert(!strcmp(shown->currency.keys.entry, "1250.5") && !shown->currency.keys.fresh);
    else assert(shown->screen == BINARY && now->binary.base == 10 && now->binary.value == 9);
    return "k u 170";
}
static const char *find_nothing_set(int at, int wait)
{
    (void)at; (void)wait;
    assert(!shown->extra.converter.kind && shown->extra.engineering.at[0][0] == 48 && !shown->extra.date.months && shown->extra.binary.base == 2);
    assert(shown->extra.metro.bpm == 120 && shown->extra.random.hi == 100 && !strcmp(shown->currency.keys.entry, "1"));
    return "k u 170";
}
static const char *find_clip(int at, int wait)
{
    (void)at; (void)wait;
    assert(shown->screen == RINGTONE && shown->clip_start == from && shown->clip_length == length && !shown->clip_request);
    return "k u 170";
}
static const char *close_unopened(int at, int wait) { (void)at; (void)wait; raise(SIGTERM); return INTERRUPTED; }
/* World Clock's map, which is not the tool's first page. */
static int city; /* in the map's order, -1 for the list of cities */
static const char *look_at_map(int at, int wait)
{
    (void)at; (void)wait;
    shown->screen = WC_MAP;
    shown->wc_map = city;
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *find_map(int at, int wait)
{
    (void)wait;
    if (city >= 0 && !at) { assert(shown->screen == WC_MAP && shown->wc_map == city); return "k u 170"; }
    assert(shown->screen == WORLD_CLOCK); /* Return leads from the map to the list, as ever */
    return "k u 170";
}
static void check_map(void)
{
    static const char *const damaged[] = { "", "\n", "XXX\n", "TY\n", "TYO 1\n", "tyo\n", "TYO" };
    for (city = 0; city < WC_MAP_COUNT; city += WC_MAP_COUNT - 1)
        assert(run("world-clock", look_at_map) == 0 && run("world-clock", find_map) == 0);
    city = -1;
    assert(run("world-clock", find_map) == 0); /* once */
    for (unsigned i = 0; i < sizeof damaged / sizeof *damaged; ++i) {
        FILE *f = fopen(MAP, "w");
        assert(f && fputs(damaged[i], f) >= 0 && !fclose(f));
        assert(run("world-clock", find_map) == 0);
    }
    remove(MAP);
}
/* The colour of the page where the To-Do List with one row has nothing. */
static uint32_t page_colour(void) { return drawn[187 * line + HEIGHT - 1 - 300] & 0xffffff; }
static const char *at_dusk(int at, int wait) /* Auto Light Mode: until 19:00 where the player is */
{
    (void)wait;
    if (!at) { assert(page_colour() == 0xf4f4f4); wall += 60; return "w 0"; }
    assert(page_colour() == 0x000000);
    return "k u 170";
}
static const char *in_card_theme(int at, int wait) { (void)at; (void)wait; assert(page_colour() == 0x1e1226); return "k u 170"; }
static int box, chosen; /* how much of the screen has the pop-up's colours */
static const char *ask_to_delete(int at, int wait)
{
    (void)wait;
    if (!at) {
        shown->task_count = 1;
        strcpy(shown->tasks[0].text, "Milk");
        shown->screen = TASK_ACTIONS;
        shown->confirm = CONFIRM_DELETE;
        shown->confirm_act = true;
        return "w 0";
    }
    box = chosen = 0;
    for (int x = 0; x < WIDTH; ++x)
        for (int y = 0; y < HEIGHT; ++y) {
            box += (drawn[x * line + y] & 0xffffff) == 0x123456;
            chosen += (drawn[x * line + y] & 0xffffff) == 0xc04a8a;
        }
    raise(SIGTERM);
    return INTERRUPTED;
}
static int rows_down; /* by 14 units of the wheel, half of what a row takes by default */
static const char *turn_wheel(int at, int wait)
{
    (void)wait;
    if (!at) { shown->task_count = 2; return "w -14"; }
    rows_down = shown->focus;
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *speak_german(int at, int wait)
{
    (void)wait;
    if (!at) { assert(q2l_on() && !strcmp(q2l_text("Calendar"), "Kalender")); outcome = CAL_SYNC_OK; return "w 0"; }
    assert(!strncmp(shown->calendar_last, "Synchronisiert: 12/21 ", 22));
    return "k u 170";
}
static const char *speak_english(int at, int wait)
{
    (void)wait;
    if (!at) { assert(!q2l_on()); outcome = CAL_SYNC_OK; return "w 0"; }
    assert(!strncmp(shown->calendar_last, "Last Synced: 12/21 ", 19));
    return "k u 170";
}

/* How many pictures a change takes: more for a press than for the wheel, one for a finger that is put down, and one where it all moves. */
static int steps[6];
static const char *change(int at, int wait)
{
    static const char *const did[] = { "w -28", "k d 218", "k u 218", "t d 311 282", "t u 311 282" };
    static int before;
    (void)wait;
    if (!at) before = 0;
    if (at <= 5) steps[at] = faded - before;
    before = faded;
    if (shown->screen == STOPWATCH) assert(shown->running == (at == 3 || at == 4)); /* the key starts it, the finger stops it */
    return at < 5 ? did[at] : "k u 170";
}
/* A finger that comes while a change is on its way ends that at once. */
static const char *wheel_and_finger(int at, int wait)
{
    static int before;
    (void)wait;
    if (!at) { before = faded; behind[0] = "t d 187 130"; return "w 28"; }
    assert(faded == before);
    return "k u 170";
}
static void changes_in(const char *tool, const int (*pictures)[6])
{
    assert(run(tool, change) == 0);
    if (memcmp(steps, *pictures, sizeof steps)) {
        fprintf(stderr, "%s: %d %d %d %d %d %d\n", tool, steps[0], steps[1], steps[2], steps[3], steps[4], steps[5]);
        assert(!"the pictures of a change");
    }
}
static void check_changes(void)
{
    static const int soft[6] = { 4, 2, 0, 0, 0, 4 }, plain[6] = { 0 };
    changes_in("stopwatch", &soft);
    assert(run("counter", wheel_and_finger) == 0);
    put("config.ini", "[Q2POD]\nREDUCEMOTION=1\n");
    changes_in("stopwatch", &plain);
    assert(!remove(ROOT "/config.ini"));
    no_pan = 1;
    changes_in("stopwatch", &plain);
    healthy();
}
/* What Q2 Pod is set to reaches the tool that it starts: theme, light and dark, pop-up, wheel and language. */
static void check_settings(void)
{
    time_t before = wall;
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
    tzset();
    wall = 1797897540; /* 2026-12-21 18:59 there, 23:59 UTC */
    put("config.ini", "[IPOD]\nTHEME=0\nLIGHT=2\n");
    assert(run("todo", at_dusk) == 0 && turn == 2);
    setenv("TZ", "UTC", 1);
    tzset();
    wall = before;

    put("q2pod-theme", "q2theme 1\naccent #c04a8a\ncolor bg #1e1226\nend\n");
    assert(run("todo", in_card_theme) == 0);
    assert(!remove(ROOT "/q2pod-theme"));

    assert(run("todo", ask_to_delete) == 0 && !box && !chosen);
    setenv("Q2_POPUP", "modern 123456 3a3a3a ffffff aaaaaa c04a8a ffffff", 1);
    assert(run("todo", ask_to_delete) == 0 && box > 10000 && chosen > 3000);
    unsetenv("Q2_POPUP");

    assert(run("todo", turn_wheel) == 0 && rows_down == 0);
    put("config.ini", "[Q2POD]\nWHEELSENSITIVITY=100\n");
    assert(run("todo", turn_wheel) == 0 && rows_down == 1);

    /* The language files are the app folder's own, wherever that is; and the firmware must have the language. */
    put("config.ini", "[Q2POD]\nLANG=de\n");
    put("calendar-server.txt", "https://helper.example\n");
    assert(!symlink("../../../lang", ROOT "/lang"));
    assert(run("calendar", speak_english) == 0 && turn == 2);
    put("q2-lang-de.tsv", "");
    assert(run("calendar", speak_german) == 0 && turn == 2);
    assert(!remove(ROOT "/config.ini"));
    assert(run("calendar", speak_english) == 0 && turn == 2);
}
/* While time runs, only what moves is drawn, once both pages are whole: after input, a new minute's look, and with one page. */
static int face;
static const char *let_it_run(int at, int wait)
{
    static const struct { const char *message; int ms; bool part; } pages[] = {
        { "k u 218", 0, false }, { NULL, 0, false }, { NULL, 0, false }, { NULL, 3599900, true },  /* Start; then for an hour */
        { "t d 60 280", 0, true }, { "t u 60 280", 0, false }, { NULL, 0, false }, { NULL, 0, false }, /* Lap */
        { NULL, 0, true }, { NULL, 0, false }, { NULL, 0, false }, { NULL, 0, true }, { NULL, 0, true }, /* 8: light, 11: one page */
        { "w 28", 0, true }, { NULL, 0, false }, { NULL, 0, false }, { "k u 218", 0, true }, { NULL, 0, false }, { NULL, 0, false } };
    bool metronome = shown->screen == METRONOME, runs = metronome ? shown->extra.metro.running : shown->running;
    if (at == (int)(sizeof pages / sizeof *pages)) return "k u 170";
    if (metronome && at > 16) return pages[at].message; /* the wheel has chosen another button for Centre */
    assert(part == pages[at].part && runs == (at > 0 && at < 17));
    assert(!runs || wait == (metronome ? 20 : 50));
    if (!at) shown->stopwatch_mode = face;
    if (at == 8) { put("config.ini", "[IPOD]\nTHEME=2\nLIGHT=1\n"); wall += 60; }
    if (at == 11) no_pan = 1;
    now_ms += pages[at].ms;
    return pages[at].message;
}
static void check_running(void)
{
    for (face = 0; face < 4; ++face) {
        healthy();
        assert(run(face < 3 ? "stopwatch" : "metronome", let_it_run) == 0 && turn == 20);
        assert(!remove(ROOT "/config.ini"));
        remove(STOPWATCH_KEPT);
    }
    healthy();
    remove(SOUND);
    remove(IN_USE);
    /* No language and no look has anything that moves in the other rows. */
    static uint32_t page[WIDTH * (HEIGHT + 8)];
    static struct app app;
    struct tm day = { .tm_year = 126, .tm_mon = 11, .tm_mday = 21 };
    int languages = 0;
    DIR *files = opendir("lang");
    for (struct dirent *file; (file = readdir(files));) {
        const char *end = strchr(file->d_name, '.');
        if (!end || strcmp(end, ".q2l")) continue;
        char text[320], name[320]; /* a file's name has at most 255 letters */
        int size = (int)(end - file->d_name);
        snprintf(text, sizeof text, "[Q2POD]\nLANG=%.*s\n", size, file->d_name);
        put("config.ini", text);
        snprintf(name, sizeof name, "q2-lang-%.*s.tsv", size, file->d_name);
        put(name, "");
        q2l_init("/mnt/data", "lang");
        languages += q2l_on();
        for (int look = languages % 2; look < 8; look += 2)
            for (int view = 0; view < 5; ++view) { /* the three faces, laps, the metronome */
                snprintf(text, sizeof text, "[IPOD]\nTHEME=%d\nLIGHT=%d\n", look / 2, languages / 2 % 2);
                app_theme(text, "", NULL, 12);
                app_init(&app, ROOT "/none.tsv");
                app_open_tool(&app, view < 4 ? STOPWATCH : METRONOME);
                app.stopwatch_mode = view % 3;
                app.lap_count = view == 2 || view == 3 ? 3 : 0;
                app.laps[0] = 5000, app.laps[1] = 61000, app.laps[2] = 3700000;
                app.running = app.extra.metro.running = true;
                app.extra.metro.muted = true;
                app.extra.metro.bpm = 30 + (languages * 8 + look) * 45 % 271;
                int whole = 2;
                for (int64_t at = 3599000; at < 3599000 + 7 * 30500; at += 30500) { /* the second hand up and down too */
                    app_draw_running(&app, page, line, at, wall, &day, &whole);
                    assert(complete(&app, page, at, wall, &day));
                }
                assert(!whole);
            }
        snprintf(text, sizeof text, ROOT "/%.280s", name);
        remove(text);
    }
    closedir(files);
    assert(languages > 25);
    assert(!remove(ROOT "/config.ini"));
    q2l_init("/mnt/data", "lang");
    assert(!q2l_on());
}
static void close_and_open(const char *song, int seconds, int start, int size)
{
    setenv("Q2_CONTEXT", "/mnt/mmc/Music/A song.mp3", 1);
    song_seconds = 60;
    from = 25;
    length = 30;
    assert(run("ringtone", set_values) == 0);
    song_seconds = 0;
    assert(run("ringtone", close_unopened) == 0); /* closed while it opens the song: the selection waits on */
    setenv("Q2_CONTEXT", song, 1);
    song_seconds = seconds;
    from = start;
    length = size;
    closed_meanwhile = true;
    assert(run("ringtone", nobody) == 0 && loads == 1); /* the selection waits on */
    closed_meanwhile = false;
    assert(run("ringtone", find_clip) == 0);
    from = 0;
    length = 20;
    assert(run("ringtone", find_clip) == 0); /* once */
}
static void check_values(void)
{
    static const char *const tools[] = { "converter", "engineering", "date", "binary", "metronome", "random", "currency" };
    for (unsigned i = 0; i < sizeof tools / sizeof *tools; ++i) {
        assert(run(tools[i], set_values) == 0);
        assert(run(tools[i], find_values) == 0); /* and Return leaves nothing behind */
        assert(run(tools[i], find_nothing_set) == 0);
    }
    close_and_open("/mnt/mmc/Music/A song.mp3", 60, 25, 30);
    close_and_open("/mnt/mmc/Music/A song.mp3", 55, 25, 30);
    close_and_open("/mnt/mmc/Music/A song.mp3", 54, 0, 20); /* another file by now */
    close_and_open("/mnt/mmc/Music/A song.mp3 2", 60, 0, 20);
    static const char *const damaged[] = { "25 30 /mnt/mmc/Music/A song.mp3", "25 4 /mnt/mmc/Music/A song.mp3\n", "25 31 /mnt/mmc/Music/A song.mp3\n",
                                           "-1 30 /mnt/mmc/Music/A song.mp3\n", "31 30 /mnt/mmc/Music/A song.mp3\n", "25 30\n", "25\n", "\n" };
    setenv("Q2_CONTEXT", "/mnt/mmc/Music/A song.mp3", 1);
    song_seconds = 60;
    for (unsigned i = 0; i < sizeof damaged / sizeof *damaged; ++i) {
        FILE *f = fopen(CLIP, "w");
        assert(f && fputs(damaged[i], f) >= 0 && !fclose(f));
        assert(run("ringtone", find_clip) == 0 && access(CLIP, F_OK));
    }
    FILE *f = fopen(CLIP, "w"); /* the shortest part there is, at the song's end */
    assert(f && fputs("55 5 /mnt/mmc/Music/A song.mp3\n", f) >= 0 && !fclose(f));
    from = 55;
    length = 5;
    assert(run("ringtone", find_clip) == 0);
    /* Pressed while the song opened, when the page had no buttons: that is no Save, but Return closes the tool. */
    static const char *const save[] = { "t d 280 270", "t u 280 270", "w 30", "k d 218", "k u 218", NULL }, *const back[] = { "t d 280 270", "k d 170", "k u 170", NULL };
    pressed_meanwhile = save;
    from = 0;
    length = 20;
    assert(run("ringtone", find_clip) == 0 && !applies && loads == 1);
    f = fopen(CLIP, "w");
    assert(f && fputs("25 30 /mnt/mmc/Music/A song.mp3\n", f) >= 0 && !fclose(f));
    pressed_meanwhile = back;
    assert(run("ringtone", nobody) == 0 && !applies && loads == 1);
    closed_meanwhile = true; /* Return is queued when the player also asks the tool to stop. */
    assert(run("ringtone", nobody) == 0 && !applies && loads == 1);
    closed_meanwhile = false;
    pressed_meanwhile = NULL;
    from = 25; /* kept until it was shown */
    length = 30;
    assert(run("ringtone", find_clip) == 0);
    unsetenv("Q2_CONTEXT");
}
/* The time set in Timer, for as long as nothing is started. */
static int64_t set_to; /* expected, in milliseconds */
static const char *set_time(int at, int wait)
{
    static const char *const swipes[] = { "t d 70 100", "t u 70 113", "t d 187 100", "t u 187 172", "t d 304 100", "t u 304 113" };
    (void)wait;
    if (at < 6) return swipes[at]; /* each field back from 00:05:00, past its end */
    assert(shown->extra.countdown.remaining_ms == 86399000 && !shown->timer_started); /* the longest there is */
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *set_and_return(int at, int wait) { return at < 6 ? set_time(at, wait) : "k u 170"; }
static const char *end_at_alarm(int at, int wait)
{
    if (!at) return set_and_leave(at, wait);
    if (at == 1) { now_ms = alarm_due - wait; return NULL; }
    assert(shown->timer_alarm);
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *find_time(int at, int wait)
{
    const CountdownState *t = &shown->extra.countdown;
    (void)wait;
    if (at) { assert(t->running && alarms == 1 && alarm_due == now_ms + set_to); return "k u 170"; }
    assert(t->remaining_ms == set_to && t->preset_ms == set_to && !t->running && !shown->timer_started && !shown->timer_alarm);
    shown->focus = 4;
    return set_to ? "k u 218" : "k u 170"; /* Start does nothing at 00:00:00 */
}
static void check_set_time(void)
{
    static const char *const damaged[] = { "\n", "-1\n", "86400\n", "90.5\n", "90 5\n", "soon\n", "90", "99999999999999999999\n" };
    assert(!rename(ROOT "/timer", ROOT "/timer.before")); /* no alarm is pending */
    set_to = 86399000;
    assert(run("timer", set_time) == 0 && !alarms && run("timer", find_time) == 0 && turn == 2);
    set_to = 300000;
    assert(run("timer", find_time) == 0); /* once */
    assert(run("timer", set_and_return) == 0 && run("timer", find_time) == 0);
    assert(run("timer", set_and_end) == 0 && access(SET, F_OK) && run("timer", end_at_alarm) == 0 && access(SET, F_OK));
    char text[32];
    assert(run("timer", set_time) == 0);
    rings_at = now_ms + 600000;
    snprintf(text, sizeof text, "%lld\n", (long long)rings_at);
    put("timer", text);
    set_length = 600000;
    assert(run("timer", cancel_alarm) == 0 && turn == 3 && access(SET, F_OK)); /* the alarm goes on, and the time is used up */
    remove(ROOT "/timer");
    for (unsigned i = 0; i <= sizeof damaged / sizeof *damaged; ++i) {
        bool whole = i == sizeof damaged / sizeof *damaged;
        FILE *f = fopen(SET, "w");
        assert(f && fputs(whole ? "0\n" : damaged[i], f) >= 0 && !fclose(f));
        set_to = whole ? 0 : 300000;
        assert(run("timer", find_time) == 0 && access(SET, F_OK));
    }
    assert(!rename(ROOT "/timer.before", ROOT "/timer"));
}
static void check_typed(void)
{
    remove(SUM);
    remove(TASK);
    assert(run("calculator", type_sum) == 0 && run("todo", type_task) == 0 && run("todo", find_task) == 0); /* each keeps its own */
    assert(run("calculator", find_sum) == 0 && run("calculator", find_zero) == 0 && run("todo", find_list) == 0);
    static const char *const damaged[] = { "\n", "1 * 1 12", "1 * 1\n", "1 * 2 12\n", "1 % 1 12\n", "nan * 1 12\n", "inf * 1 12\n", "1 * 1 12 3\n",
                                           "1 * 1 twelve\n", "1 * 1 123456789012345\n", "x * 1 12\n" };
    for (unsigned i = 0; i <= sizeof damaged / sizeof *damaged; ++i) {
        FILE *f = fopen(SUM, "w");
        assert(f && fputs(i < sizeof damaged / sizeof *damaged ? damaged[i] : "41.5 = 0 41.5\n", f) >= 0 && !fclose(f));
        assert(run("calculator", i < sizeof damaged / sizeof *damaged ? find_zero : find_total) == 0 && access(SUM, F_OK));
    }
    char text[TASK_LENGTH + 8];
    for (unsigned i = 0; i < 3; ++i) { /* cut short, too long, not text */
        memset(text, 'x', sizeof text);
        strcpy(text + (i == 1 ? TASK_LENGTH + 1 : 5), i ? "\n" : "");
        if (i == 2) text[2] = 7;
        FILE *f = fopen(TASK, "w");
        assert(f && fputs(text, f) >= 0 && !fclose(f));
        assert(run("todo", find_list) == 0 && access(TASK, F_OK));
    }
}
/* The files in the app's folder, as versions 1.8 to 2.3 wrote them. */
static const char *tick_task(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0:
        assert(shown->task_count == 2 && !shown->load_failed && shown->tasks[0].done && !shown->tasks[1].done);
        assert(!strcmp(shown->tasks[0].text, "Milk") && !strcmp(shown->tasks[1].text, "Call Kim"));
        return "w -28";
    case 1: return "k u 218";
    case 2: assert(shown->screen == TASK_ACTIONS && shown->task_index == 1); return "k u 218"; /* Mark Done */
    }
    assert(shown->tasks[1].done && !shown->save_failed);
    raise(SIGTERM);
    return INTERRUPTED;
}
static const char *find_ticked(int at, int wait)
{
    (void)at; (void)wait;
    assert(shown->task_count == 2 && shown->tasks[0].done && shown->tasks[1].done);
    return "k u 170";
}
static const char *find_cities(int at, int wait)
{
    (void)at; (void)wait;
    assert(shown->wc_count == 2 && !strcmp(WC_CITIES[shown->wc_saved[0]].name, "Tokyo") && !strcmp(WC_CITIES[shown->wc_saved[1]].name, "Phoenix"));
    return "k u 170";
}
/* A city's page shows every second: it wakes just after each begins, however late the last look was. */
static const char *each_second(int at, int wait)
{
    static const int late[] = { 0, 20, 500, 999 };
    if (!at) { shown->focus = 0; return "k u 218"; }
    if (at == 7) return "k u 170";
    if (at == 6) { assert(wait == 1020 - 995); --wall; wall_ms = 0; return "k u 170"; } /* it began behind the page's back; to the list */
    assert(shown->screen == WC_DETAIL && wait == 1020 - wall_ms);
    if (at == 5) { wall_ms = 995; slow = true; return NULL; }
    wall_ms = late[at - 1];
    return NULL;
}
static const char *count_on(int at, int wait)
{
    (void)wait;
    const EventCounterState *c = &shown->extra.counter;
    if (!at) { assert(c->values[0] == 3 && !c->values[1] && !c->values[2] && c->values[3] == 12); return "k u 218"; }
    assert(c->values[0] == 4 && !c->save_error);
    return "k u 170";
}
/* A press shows at once, and the card has it after that: also when the tool closes meanwhile. */
static const char *count_twice(int at, int wait)
{
    (void)wait;
    if (!at) { behind[0] = "k u 218"; return "k u 218"; }
    assert(answer.extra.counter.values[0] == 6 && !strcmp(card_then, "4\n0\n0\n12\n") && !strcmp(says(card_file), "6\n0\n0\n12\n"));
    assert(pans - faded == 2 && late); /* and nothing more to show; the card does not hold up a change half way */
    behind[0] = "k u 170";
    return "k u 218";
}
static const char *count_and_close(int at, int wait)
{
    (void)wait;
    assert(!at);
    raise(SIGTERM);
    return "k u 218";
}
static const char *tick_again(int at, int wait)
{
    (void)wait;
    static int before;
    if (!at) return "k u 218"; /* the task's page, and Mark Open */
    if (at == 1) { before = faded; return "k u 218"; }
    assert(faded == before); /* all of it is on the screen while the card is written */
    assert(answer.screen == TODO && !answer.tasks[0].done && !strcmp(card_then, "1\tMilk\n1\tCall Kim\n"));
    return "k u 170";
}
/* One failed batch stays visible. The next successful edit, even to another counter, saves it too. */
static const char *recover_counts(int at, int wait)
{
    (void)wait;
    const EventCounterState *c = &shown->extra.counter;
    switch (at) {
    case 0:
        /* The old file can still be read, but neither write attempt can open its replacement. */
        assert(!mkdir(ROOT "/counters.tsv.tmp", 0700));
        behind[0] = "k u 218";
        return "k u 218";
    case 1:
        assert(c->save_error && c->values[0] == 5 && c->values[1] == 7);
        assert(!strcmp(says(ROOT "/counters.tsv"), "3\n7\n0\n12\n"));
        assert(!rmdir(ROOT "/counters.tsv.tmp"));
        behind[0] = "t u 144 60";
        return "t d 144 60"; /* switch to B */
    case 2:
        assert(c->selected == 1 && c->values[0] == 5 && c->save_error);
        behind[0] = "t u 187 265";
        return "t d 187 265"; /* +1 */
    default:
        assert(at == 3 && !c->save_error && c->values[0] == 5 && c->values[1] == 8);
        return "k u 170";
    }
}
static const char *reopen_counts(int at, int wait)
{
    (void)wait;
    const EventCounterState *c = &shown->extra.counter;
    assert(!at && !c->load_failed && !c->save_error);
    assert(c->values[0] == 5 && c->values[1] == 8 && !c->values[2] && c->values[3] == 12);
    return "k u 170";
}
/* After an update the tools open what the owner has, and go on writing to the same files. */
static void check_saved_before(void)
{
    put("tasks.tsv", "1\tMilk\n0\tCall Kim\n");
    put("tasks.tsv.clocks", "TYO\nZ05\n");
    put("counters.tsv", "3\n0\n0\n12\n");
    assert(run("todo", tick_task) == 0 && !strcmp(says(ROOT "/tasks.tsv"), "1\tMilk\n1\tCall Kim\n"));
    assert(run("todo", find_ticked) == 0);
    assert(run("world-clock", find_cities) == 0);
    assert(run("world-clock", each_second) == 0);
    assert(run("counter", count_on) == 0 && !strcmp(says(ROOT "/counters.tsv"), "4\n0\n0\n12\n"));
    card_file = ROOT "/counters.tsv";
    assert(run("counter", count_twice) == 0 && !strcmp(says(card_file), "7\n0\n0\n12\n"));
    assert(run("counter", count_and_close) == 0 && !strcmp(says(card_file), "8\n0\n0\n12\n"));
    card_file = ROOT "/tasks.tsv";
    assert(run("todo", tick_again) == 0 && !strcmp(says(card_file), "0\tMilk\n1\tCall Kim\n"));
    card_file = "";
    assert(!strcmp(says(ROOT "/tasks.tsv.clocks"), "TYO\nZ05\n"));
    put("counters.tsv", "3\n7\n0\n12\n");
    assert(run("counter", recover_counts) == 0 && turn == 4);
    assert(!strcmp(says(ROOT "/counters.tsv"), "5\n8\n0\n12\n"));
    assert(run("counter", reopen_counts) == 0 && turn == 1);
}
/* Several messages are there at once: each one counts, and one page shows what came of them. */
static int messages, single; /* how many the wheel sends; each in a turn of its own */
static struct app left_by[2];
static const char *spin(int at, int wait)
{
    static int before;
    (void)wait;
    if (!at) before = pans - faded;
    if (at < (single ? messages : 1)) {
        for (int i = 1; !single && i < messages; ++i) behind[i - 1] = "w -28";
        return "w -28";
    }
    assert(pans - faded == before + (single ? messages : (messages + 31) / 32)); /* a steady stream does not hold up the pages */
    left_by[single] = *shown;
    return "k u 170";
}
static const char *next_day(int at, int wait) /* the 21st has 7 events: the press on Next is for them */
{
    (void)wait;
    if (at == 1) assert(lists(21, 1, 7, "Event 7"));
    if (at) return "k u 170";
    shown->year = 2027; shown->month = 1;
    behind[0] = "t u 66 163"; behind[1] = "k u 218";
    return "t d 19 140";
}
static const char *two_requests(int at, int wait)
{
    (void)wait;
    switch (at) {
    case 0: outcome = CAL_SYNC_OK; return "w 0";
    case 1: /* Disconnect, confirmed; and Connect right after it */
        assert(!strcmp(asked, "S"));
        shown->screen = CAL_SETTINGS; shown->confirm = CONFIRM_DISCONNECT; shown->confirm_act = 1; shown->focus = 0;
        behind[0] = "k u 218";
        return "k u 218";
    case 2: assert(!strcmp(asked, "SD") && shown->calendar_request == 1); outcome = CAL_SYNC_AUTH; return "w 0";
    case 3: assert(!strcmp(asked, "SDP") && !shown->calendar_request); return "k u 170";
    }
    return "k u 170";
}
static const char *leave_and_press(int at, int wait) /* what comes after Return is for the page that Q2 Pod shows next */
{
    (void)wait;
    assert(!at);
    shown->clip_focus = 4;
    behind[0] = "k u 218";
    return "k u 170";
}
static const char *close_and_press(int at, int wait) /* Q2 Pod closes the editor during a Save that fails */
{
    (void)wait;
    assert(!at);
    shown->clip_focus = 4;
    raise(SIGTERM);
    behind[0] = "k u 218";
    return "k u 218";
}
static const char *close_with_volume(int at, int wait)
{
    (void)wait;
    assert(!at);
    shown->clip_focus = 4;
    behind[0] = "k u 218"; /* Save must stay in the socket after shutdown. */
    raise(SIGTERM);
    return "v 35";
}
static const char *volume_and_wheel(int at, int wait)
{
    static int before, focus;
    (void)wait;
    if (!at) { assert(!strcmp(says(SOUND), "game")); write_there(SOUND, "plughw:0,0\n"); return INTERRUPTED; }
    if (at == 1) { assert(metro_starts == 1); before = pans - faded; focus = shown->focus; behind[0] = "w -1000"; return "v 35"; }
    assert(!strcmp(says(SOUND), "game") && pans - faded == before + 1 && shown->focus != focus);
    return "k u 170";
}
static const char *start_and_pause(int at, int wait)
{
    (void)wait;
    if (at) { assert(alarms == 2 && !alarm_due && shown->timer_started && !shown->extra.countdown.running); return "k u 170"; }
    shown->focus = 4;
    behind[0] = "k u 218";
    return "k u 218";
}
static void check_waiting_input(void)
{
    static const int counts[] = { 10, 32, 33, 40 };
    for (unsigned i = 0; i < sizeof counts / sizeof *counts; ++i) {
        messages = counts[i];
        for (single = 0; single < 2; ++single) {
            remove("/tmp/q2-utilities.converter");
            assert(run("converter", spin) == 0);
        }
        assert(left_by[0].focus == left_by[1].focus && left_by[0].wheel == left_by[1].wheel);
    }
    assert(left_by[0].focus > 0);
    remove("/tmp/q2-utilities.converter");

    char events[512] = "Q2CAL/1\n";
    for (int i = 1; i <= 7; ++i) sprintf(events + strlen(events), "2027-02-21\t2027-02-21\tAll day\tEvent %d\n", i);
    put("calendar.json", events);
    assert(run("calendar", next_day) == 0 && turn == 3);
    put("calendar-server.txt", "https://helper.example\n");
    assert(run("calendar", two_requests) == 0);

    apply_ok = 0;
    remove(CLIP);
    assert(run("ringtone", leave_and_press) == 0 && !applies);
    assert(run("ringtone", close_and_press) == 0 && applies == 1);
    assert(run("ringtone", close_with_volume) == 0 && !applies && !given && turn == 1);
    remove(CLIP);
    assert(run_with(3, "metronome", volume_and_wheel) == 0);
    remove("/tmp/q2-utilities.metronome");
    assert(run("timer", start_and_pause) == 0);
}
/* A roll is five pictures, and then the page rests; with Reduce Motion it does at once. */
static bool still; /* as the app had it */
static const char *roll(int at, int wait)
{
    static int before;
    still = shown->still;
    if (!at) { before = faded; assert(wait == 1000); return "k u 218"; }
    assert(faded == before); /* no full-screen fades over the roll's own pictures */
    assert(wait == (at <= 5 && !shown->still ? 64 : 1000));
    return at < 7 ? NULL : "k u 170";
}
/* Two real presses, then Q2 Pod closes the tool before the second roll settles.
 * A copy that never draws frames gives the results of just those two presses. */
static RandomState expected_roll;
static const char *interrupt_roll(int at, int wait)
{
    (void)wait;
    RandomState *r = &shown->extra.random;
    switch (at) {
    case 0:
        assert(r->kind == RANDOM_NUMBER && !r->before_count);
        r->result = 42;
        r->seed = 1;
        expected_roll = *r;
        random_action(&expected_roll, 0);
        return "k u 218";
    case 1:
        assert(r->result == expected_roll.result && r->before_count == 1);
        assert(!!app_rolling(shown, now_ms) == !shown->still);
        random_action(&expected_roll, 0);
        behind[0] = "t u 187 265";
        return "t d 187 265";
    default:
        assert(at == 2 && r->result == expected_roll.result && r->before_count == 2);
        assert(!!app_rolling(shown, now_ms) == !shown->still);
        raise(SIGTERM);
        return INTERRUPTED;
    }
}
static const char *resume_roll(int at, int wait)
{
    (void)wait;
    const RandomState *r = &shown->extra.random;
    assert(!at && !app_rolling(shown, now_ms));
    assert(r->result == expected_roll.result && r->before_count == 2);
    assert(r->before[0] == expected_roll.before[0] && r->before[1] == expected_roll.before[1]);
    return "k u 170";
}
static void check_interrupted_roll(void)
{
    assert(run("random", interrupt_roll) == 0 && turn == 3);
    assert(run("random", resume_roll) == 0 && turn == 1);
}
static void check_roll(void)
{
    assert(run("random", roll) == 0 && turn == 8 && !still);
    check_interrupted_roll();
    put("config.ini", "[Q2POD]\nREDUCEMOTION=1\n");
    assert(run("random", roll) == 0 && turn == 8 && still);
    check_interrupted_roll();
    assert(!remove(ROOT "/config.ini"));
}

int main(void)
{
    assert(!system("rm -rf " ROOT " && mkdir -p " ROOT));
    put("q2-utilities", ""); /* what makes it the app's folder */
    setenv("Q2_APP_DIR", ROOT, 1);
    setenv("TZ", "UTC", 1);
    line = HEIGHT + 8;
    now_ms = 5000;
    wall = 1797849000; /* 2026-12-21 10:30 */
    check_screens();
    check_pages();
    check_stopwatch();
    check_tools();
    check_left_alone();
    check_paused_session();
    check_dimming();
    check_ringtone();
    check_days();
    check_calendar();
    check_currency();
    check_settings();
    check_changes();
    check_running();
    check_typed();
    check_roll();
    check_values();
    check_set_time();
    check_map();
    check_saved_before();
    check_waiting_input();
    puts("Main loop checks passed");
    return 0;
}
