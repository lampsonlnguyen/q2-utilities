/* SPDX-License-Identifier: GPL-3.0-only
 * Framebuffer and input integration after q2-groovebox by Diamond Bond,
 * which follows q2-fidget (Buddy).
 */
#include "app.h"
#include "calendar_sync.h"
#include "currency_fetch.h"
#include "look.h"
#include <sys/prctl.h>
#include "browse.h"
#ifdef METRO_AUDIO
#include "metronome_audio.h"
#include "q2_lang.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define INPUT_SOCKET "/tmp/q2-utilities.input.sock"
#define Q2_APP_ID "utilities"
#include "q2_app_dir.h"   /* .utilities, or .q2/apps/utilities on Q2 Pod 2.x */
/* A path in the app folder that lasts (callers keep the pointer). */
static const char *kept_path(char buf[512], const char *name) {
    if (!*buf) snprintf(buf, 512, "%s/%s", q2_app_dir(), name);
    return buf;
}
static char task_file[512], calendar_file[512], calendar_server_file[512];
static char rates_file[512], pair_file[512], rates_log[512];
#define ERROR_FILE q2_app_path("launch-error.txt")
#define TASK_FILE kept_path(task_file, "tasks.tsv")

static volatile sig_atomic_t stopping;

static void stop(int sig)
{
    browse_stop(sig); /* a ringtone that is being saved */
    stopping = 1;
}

static int64_t monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Until just after the next second begins: a clock that waits a whole second each time leaves one out now and then. */
static int next_second_ms(void)
{
    struct timespec at;
    clock_gettime(CLOCK_REALTIME, &at);
    return 1020 - (int)(at.tv_nsec / 1000000);
}

static int input_socket(void)
{
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_un address = { .sun_family = AF_UNIX, .sun_path = INPUT_SOCKET };
    unlink(INPUT_SOCKET);
    if (bind(fd, (struct sockaddr *)&address, sizeof address) == 0)
        return fd;
    close(fd);
    return -1;
}

static int launch_error(const char *message)
{
    FILE *file = fopen(ERROR_FILE, "w");
    if (file) {
        fprintf(file, "%s\n", message);
        fclose(file);
    }
    return 1;
}

/* The file's text, "" without one or when it is longer than size holds. */
static void read_text(const char *path, char *text, size_t size)
{
    size_t length=0;
    FILE *file=fopen(path, "r");
    if(file) {
        length=fread(text, 1, size, file);
        fclose(file);
    }
    text[length<size?length:0]='\0';
}
/* Q2 Pod closes a tool this long after its last input, or after SEEN_FILE was last written. */
#define IDLE_MS 120000
#define SEEN_FILE "/tmp/q2-addon.seen"
static void write_text(const char *path, const char *text)
{
    FILE *file=fopen(path, "w");
    if(file) {
        fputs(text, file);
        fclose(file);
    }
}

/* What runs is watched for longer than it is touched: this long after the last input its screen is dimmed, which saves battery.
 * Q2 Pod has the screen at its lowest brightness while DIM_FILE is there. It removes the file when the screen goes off. */
#define DIM_MS 30000
#define DIM_FILE "/tmp/q2-utilities.dim"
static bool can_dim(void)
{
    char words[1024]; /* what this Q2 Pod can do */
    read_text("/tmp/q2-addon.caps", words, sizeof words);
    for (char *word = strtok(words, " \n"); word; word = strtok(NULL, " \n"))
        if (!strcmp(word, "dim")) return true;
    return false;
}

/* Whether the menu service has asked Q2 Pod for another song since the last look: a timer's alarm. */
#define SONG_SIZE 600
static bool alarm_rang(char song[SONG_SIZE])
{
    char next[SONG_SIZE];
    read_text("/tmp/q2-utilities.play", next, sizeof next);
    if (!*next || !strcmp(song, next))
        return false;
    strcpy(song, next);
    return true;
}

#ifdef METRO_AUDIO
/* With audio=2 in q2app, Q2 Pod hands the sound to a tool that writes "game" here, and answers in the file with where it
 * goes: a device and, unless that is the jack, a volume. "music" gives it back, and what was playing plays on. "game" once
 * more gets the answer of that moment: asked for when the device is busy or gone, or a "v" says that something changed. */
#define SOUND_FILE "/tmp/q2-utilities.audio"
enum sound { MUSIC, ASKED, HELD };
static void metro_sound(struct app *app, enum sound *sound, bool wanted)
{
    if (wanted && (*sound == MUSIC || (*sound == HELD && !metro_worker_alive()))) {
        write_text(SOUND_FILE, "game");
        *sound = ASKED;
    } else if (*sound == ASKED) { /* "music" has to wait too: the answer would replace it */
        char device[64];
        read_text(SOUND_FILE, device, sizeof device);
        device[strcspn(device, "\n")] = '\0';
        if (!*device) /* taken away with an earlier "music" */
            write_text(SOUND_FILE, "game");
        if (!*device || !strcmp(device, "game"))
            return;
        char *volume = strchr(device, ' ');
        if (volume)
            *volume++ = '\0';
        *sound = HELD;
        /* Opening it takes a moment: the pendulum starts again with the first click. */
        if (wanted && metro_worker_start(device, volume ? volume : "h") && app->extra.metro.running)
            app->extra.metro.start_ms = monotonic_ms();
    }
    if (*sound == HELD && !wanted) { /* at once: an alarm may be waiting */
        metro_worker_stop();
        write_text(SOUND_FILE, "music");
        *sound = MUSIC;
    }
}
#endif

static void load_config(struct app *app, int minute)
{
    char config[16384], card[16385];
    read_text(LOOK_CONFIG, config, sizeof config);
    read_text(LOOK_CARD, card, sizeof card);
    app_theme(config, card, getenv("Q2_POPUP"), minute);
    app_wheel_config(app, config);
    app->still = look_value(config, "Q2POD", "REDUCEMOTION", 2, 0);
}

/* Q2 Pod closes a tool left alone for two minutes, and a focus is longer: the session is kept in RAM, by
 * the clock that a restart resets with it. The stopwatch is kept in the same way. */
#define SESSION_FILE "/tmp/q2-utilities.pomodoro"
#define STOPWATCH_FILE "/tmp/q2-utilities.stopwatch"
static void session_load(struct app *app, enum screen tool, int64_t now, char text[128])
{
    read_text(tool == STOPWATCH ? STOPWATCH_FILE : SESSION_FILE, text, 128);
    if (tool == STOPWATCH) {
        if (!*text) stopwatch_write(app, text, 128); /* opening and leaving an empty watch needs no file */
        else stopwatch_read(app, text, now);
    } else
        pomodoro_read(&app->extra.pomo, text, now);
}
static void session_save(const struct app *app, enum screen tool, char last[128])
{
    char text[128];
    if (tool == STOPWATCH)
        stopwatch_write(app, text, sizeof text);
    else
        pomodoro_write(&app->extra.pomo, text, sizeof text);
    if (!strcmp(text, last))
        return;
    const char *temp = tool == STOPWATCH ? STOPWATCH_FILE ".new" : SESSION_FILE ".new";
    FILE *file = fopen(temp, "w");
    if (!file)
        return;
    bool ok = fputs(text, file) >= 0;
    if (fclose(file) || !ok || rename(temp, tool == STOPWATCH ? STOPWATCH_FILE : SESSION_FILE))
        unlink(temp);
    else
        strcpy(last, text);
}

/* A paused timer waits in RAM for the next Timer page: what is left of it, and how long it was. */
#define PAUSED_FILE "/tmp/q2-utilities.paused"
static void timer_keep_pause(const struct app *app)
{
    const CountdownState *t=&app->extra.countdown;
    if(!app->timer_started || t->running || app->timer_alarm || t->remaining_ms<=0) return;
    FILE *file=fopen(PAUSED_FILE,"w");
    if(!file) return;
    fprintf(file,"%lld %lld\n",(long long)t->remaining_ms,(long long)t->preset_ms);
    fclose(file); /* one cut short is refused: its line does not end */
}
static void timer_take_pause(struct app *app)
{
    char text[48], end, more;
    long long left, whole;
    read_text(PAUSED_FILE,text,sizeof text);
    unlink(PAUSED_FILE); /* used up: it must not come back when this one is over */
    if(sscanf(text,"%lld %lld%c%c",&left,&whole,&end,&more)!=3 || end!='\n' ||
       left<=0 || left>whole || whole>86399*1000 || whole%1000) return;
    app->extra.countdown.remaining_ms=left;
    app->extra.countdown.preset_ms=whole;
    app->timer_started=true;
    app->focus=4;
}

/* How long a running timer was, for the ring of its next page: its alarm's file says only when it ends. */
#ifndef LENGTH_FILE
#define LENGTH_FILE "/tmp/q2-utilities.length"
#endif
static void timer_keep_length(const CountdownState *t)
{
    /* Replace the optional cache without opening an existing path for writing. */
    char tmp[] = LENGTH_FILE ".XXXXXX", text[48];
    int fd = mkstemp(tmp);
    if (fd < 0) return;
    int n = snprintf(text, sizeof text, "%lld %lld\n", (long long)t->due_ms, (long long)t->preset_ms);
    bool ok = n > 0 && (size_t)n < sizeof text && write(fd, text, (size_t)n) == n;
    if (close(fd) || !ok || rename(tmp, LENGTH_FILE)) unlink(tmp);
}
static int64_t timer_length(int64_t due, int64_t left)
{
    char text[48];
    int fd = open(LENGTH_FILE, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (fd >= 0) {
        struct stat st;
        ssize_t n = !fstat(fd, &st) && S_ISREG(st.st_mode) ? read(fd, text, sizeof text) : -1;
        close(fd);
        if (n > 0 && (size_t)n < sizeof text && n == st.st_size) {
            text[n] = '\0';
            char *end;
            errno = 0;
            long long same = strtoll(text, &end, 10);
            if (!errno && same == due && *end == ' ') {
                long long whole = strtoll(end + 1, &end, 10);
                if (!errno && end == text + n - 1 && *end == '\n' &&
                    whole >= left && whole <= 86399 * 1000 && whole % 1000 == 0) return whole;
            }
        }
    }
    return (left + 999) / 1000 * 1000; /* whole seconds, as the pickers have: the ring starts full */
}

/* The alarm of an earlier Timer page, which alarm_deadline() left for the menu service, goes on in this one. */
static void timer_resume(struct app *app, int64_t now)
{
    timer_take_pause(app);
    char text[48], *end;
    read_text("/tmp/q2-utilities.timer", text, sizeof text);
    long long due=strtoll(text,&end,10);
    /* The longest countdown the pickers can set is 23:59:59. */
    if((*end && strcmp(end,"\n")) || due<=now || due-now>86399*1000) return;
    CountdownState *t=&app->extra.countdown;
    t->due_ms=due;
    t->preset_ms=timer_length(due,due-now);
    t->running=app->timer_started=true;
    app->focus=4;
}

/* Q2 Pod closes a tool left alone for two minutes. What was typed or set by then waits in RAM for the tool's next page. */
static const char *typed_file(enum screen tool)
{
    switch (tool) {
    case CALCULATOR: return "/tmp/q2-utilities.sum";
    case TODO: return "/tmp/q2-utilities.task";
    case CONVERTER: return "/tmp/q2-utilities.converter";
    case ENGINEERING: return "/tmp/q2-utilities.engineering";
    case DATE_CALC: return "/tmp/q2-utilities.date";
    case BINARY: return "/tmp/q2-utilities.binary";
    case METRONOME: return "/tmp/q2-utilities.metronome";
    case RANDOMIZER: return "/tmp/q2-utilities.random";
    case CURRENCY: return "/tmp/q2-utilities.amount"; /* the two currencies are on the card */
    case WORLD_CLOCK: return "/tmp/q2-utilities.map";
    case RINGTONE: return "/tmp/q2-utilities.clip";
    case COUNTDOWN: return "/tmp/q2-utilities.set"; /* only a time that is not started */
    default: return NULL;
    }
}
static void typed_keep(const struct app *app, enum screen tool)
{
    char text[sizeof app->clip_path + 64]; /* the longest line has a song's path */
    FILE *file = typed_file(tool) && typed_write(app, text, sizeof text) ? fopen(typed_file(tool), "w") : NULL;
    if (file) {
        fputs(text, file);
        fclose(file);
    }
}
static void typed_take(struct app *app, enum screen tool)
{
    char text[sizeof app->clip_path + 64];
    if (!typed_file(tool) || (tool == RINGTONE && !app->clip_duration)) /* a song that was not opened: its selection waits on */
        return;
    read_text(typed_file(tool), text, sizeof text);
    if (*text)
        unlink(typed_file(tool));
    typed_read(app, text);
}

static struct tm local_day(time_t date)
{
    struct tm local;
    return localtime_r(&date, &local) ? local : (struct tm){ .tm_year = 70, .tm_mday = 1 };
}

/* The screen has two pages, shown in turn where the driver can. */
static struct {
    int fb;
    struct fb_var_screeninfo var;
    uint32_t *memory;
    unsigned stride, visible;
    bool can_pan;
    int whole; /* for app_draw_running() */
    int fade; /* the pictures that a change still takes to come in */
} panel;

/* Half of the way back to the page that is shown; whether there was any. */
static bool soften(uint32_t *to, const uint32_t *from, size_t n)
{
    bool changed = false;
    for (size_t i = 0; i < n; ++i) {
        uint32_t a = to[i], b = from[i];
        if (a == b) continue;
        to[i] = 0xff000000u | (((a ^ b) >> 1 & 0x7f7f7f) + (a & b & 0xffffff));
        changed = true;
    }
    return changed;
}

/* The page as it is now, drawn and shown. Showing it waits for the screen, 60 times a second: that is the pace of a change. */
static void picture(struct app *app)
{
    int64_t now = monotonic_ms();
    if (app->still || !panel.can_pan || app_rolling(app, now) ||
        (app->screen == METRONOME && app->extra.metro.running) || (app->screen == STOPWATCH && app->running))
        panel.fade = 0; /* what moves by itself would leave a trail */
    time_t date = time(NULL);
    struct tm today = local_day(date);
    unsigned back = !panel.can_pan ? panel.visible : panel.visible ? 0 : WIDTH;
    app_draw_running(app, panel.memory + back * panel.stride, panel.stride, now, date, &today, &panel.whole);
    if (!panel.can_pan) return;
    if (panel.fade && --panel.fade && !soften(panel.memory + back * panel.stride, panel.memory + panel.visible * panel.stride, (size_t)WIDTH * panel.stride))
        panel.fade = 0;
    panel.var.yoffset = back;
    if (ioctl(panel.fb, FBIOPAN_DISPLAY, &panel.var) == 0)
        panel.visible = back;
    else {
        panel.can_pan = false;
        picture(app);
    }
}

/* All at once, because what comes next takes a while. */
static void picture_now(struct app *app)
{
    panel.fade = 0;
    picture(app);
}

int main(int argc, char **argv)
{
    /* Nothing started from here, as FFmpeg and Weather, ever gets more rights than this program has, not even by starting
     * one that is marked to run as root. */
    prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    if (argc > 1 && !strcmp(argv[1], "--menu")) /* the run of 2.3.3 and before, which a cut update may have left */
        return menu_serve();
    const char *uri = getenv("Q2_URI");
    enum screen selected = HOME;
    if (uri && !menu_screen(uri, &selected))
        return 1;
    if(selected==CALENDAR) prctl(PR_SET_DUMPABLE,0,0,0,0);
    unlink(ERROR_FILE);
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
    signal(SIGPIPE, SIG_IGN); /* with NOSIGNAL libcurl leaves it to us: a closed connection is an error, not the end */

    int fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fb < 0)
        return launch_error("Could not open /dev/fb0");
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    int result = 1;
    const char *error = "Could not read framebuffer settings";
    if (ioctl(fb, FBIOGET_VSCREENINFO, &var) || ioctl(fb, FBIOGET_FSCREENINFO, &fix))
        goto close_fb;
    error = "Unsupported framebuffer dimensions or pixel format";
    if (var.xres != HEIGHT || var.yres != WIDTH || var.xoffset ||
        var.bits_per_pixel != 32 || var.red.offset != 16 ||
        fix.line_length % 4 || fix.line_length < HEIGHT * 4)
        goto close_fb;
    unsigned stride = fix.line_length / 4, front = var.yoffset;
    unsigned rows = fix.smem_len / fix.line_length;
    if (rows > var.yres_virtual)
        rows = var.yres_virtual;
    if (rows < WIDTH || front > rows - WIDTH)
        goto close_fb;
    bool can_pan = rows >= 2 * WIDTH && (front == 0 || front == WIDTH);
    error = "Could not map the framebuffer";
    uint32_t *memory = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (memory == MAP_FAILED)
        goto close_fb;
    panel.fb = fb;
    panel.var = var;
    panel.memory = memory;
    panel.stride = stride;
    panel.visible = front;
    panel.can_pan = can_pan;
    panel.whole = 2;

    error = "Could not bind the Q2 Pod input socket";
    int sock = input_socket();
    if (sock < 0)
        goto unmap;
    q2l_init("/mnt/data", q2_app_path("lang"));
    struct app app;
    char session[128] = "";
    int pair_from = 0, pair_to = 0;
    bool rates_asked = false;
    bool opening_clip = selected == RINGTONE;
    app_init(&app, TASK_FILE);
    app.show = picture_now;
    panel.fade = opening_clip ? 0 : 5;
    if (uri) {
        app_open_tool(&app, selected);
        if (selected == POMODORO || selected == STOPWATCH) session_load(&app, selected, monotonic_ms(), session);
        if (selected == CURRENCY) {
            currency_load(kept_path(rates_file, "currency.txt"), &app.currency.rates);
            currency_pair_load(kept_path(pair_file, "currency-pair.txt"), &app.currency.keys.from, &app.currency.keys.to);
            pair_from = app.currency.keys.from;
            pair_to = app.currency.keys.to;
        }
        if(selected==COUNTDOWN) {
            timer_resume(&app,monotonic_ms());
            app.timer_silent=!ringtone_saved(); /* once: none is saved or cleared while the Timer is open */
        }
        if (opening_clip) app.clip_status = 2; /* its song is opened below */
        else typed_take(&app, selected);
        if (selected == CALENDAR) {
            time_t date = time(NULL);
            struct tm today = local_day(date);
            app_open_calendar(&app, &today);
        }
    }

#ifdef METRO_AUDIO
    enum sound sound = MUSIC;
#endif
    char song[SONG_SIZE] = "";
    alarm_rang(song); /* an earlier one */
    int64_t touched = monotonic_ms(), next_seen = 0;
    bool dims = can_dim(), dimmed = false, waking = false; /* waking: the finger that lights the screen again is still down */
    int phase = app.extra.pomo.phase;
    char calendar_base[512]={0};
    const char *calendar_cache=kept_path(calendar_file,"calendar.json");
    FILE *calendar_config=fopen(kept_path(calendar_server_file,"calendar-server.txt"),"r");
    if(calendar_config) {
        if(fgets(calendar_base,sizeof calendar_base,calendar_config)) calendar_base[strcspn(calendar_base,"\r\n")]=0;
        fclose(calendar_config);
    }
    int view_year=-1,view_month=-1,view_day=-1,view_page=-1,view_status=-99;
    int64_t next_sync=0;
    app.calendar_auto=true;
    int theme_minute = -1;
    error = "Q2 Pod input socket stopped responding";
    while (!stopping && !app.quit) {
        int second = next_second_ms(); /* before the page takes the time: one that begins meanwhile is not left out */
        time_t date = time(NULL);
        struct tm today = local_day(date);
        if (theme_minute != today.tm_hour * 60 + today.tm_min) {
            theme_minute = today.tm_hour * 60 + today.tm_min;
            load_config(&app, theme_minute);
            panel.whole = 2;
        }
        int64_t now = monotonic_ms();
        if(app.screen==CALENDAR || app.screen==CAL_SETTINGS || app.screen==CAL_AGENDA) {
            int previous=app.calendar_status;
            int status=calendar_sync_poll();
            /* A queued request can make the page busy again before we read the completed operation's cache. */
            bool finished=previous==CAL_SYNC_BUSY && status!=CAL_SYNC_BUSY;
            if(status!=CAL_SYNC_IDLE) app.calendar_status=status;
            if(status==CAL_SYNC_OK || status==CAL_SYNC_CONNECTED) app.calendar_connected=true;
            else if(status==CAL_SYNC_AUTH || status==CAL_SYNC_PENDING) app.calendar_connected=false;
            /* The worker forgets the link when Connect fails, but the pairing it belongs to may still be open. */
            if(status==CAL_SYNC_PENDING && *calendar_pairing_url()) snprintf(app.calendar_url,sizeof app.calendar_url,"%s",calendar_pairing_url());
            else if(status==CAL_SYNC_CONNECTED || status==CAL_SYNC_OK || status==CAL_SYNC_AUTH) app.calendar_url[0]=0;
            if(status==CAL_SYNC_OK && previous!=status) {
                char when[40];
                size_t n=strftime(when,sizeof when,"%m/%d ",&today);
                app_time(when+n,sizeof when-n,today.tm_hour,today.tm_min);
                snprintf(app.calendar_last,sizeof app.calendar_last,q2l_format("Last Synced: %s"),when);
            }
            if(app.calendar_request && (status!=CAL_SYNC_BUSY || app.calendar_request==5)) { /* Disconnect does not wait */
                int request=app.calendar_request;
                app.calendar_request=0;
                enum calendar_operation op=request==1?CAL_OP_PAIR:request==2?CAL_OP_STATUS:request==3?CAL_OP_SYNC:CAL_OP_DISCONNECT;
                app.calendar_status=calendar_base[0] && calendar_operation_start(op,calendar_base,calendar_cache)?CAL_SYNC_BUSY:CAL_SYNC_ERROR;
                next_sync=now+(request==1?5000:900000);
            } else if(app.calendar_url[0] && status!=CAL_SYNC_BUSY && calendar_base[0] && now>=next_sync) {
                /* Also after a failed check: only the helper's answer ends a pairing. */
                calendar_operation_start(CAL_OP_STATUS,calendar_base,calendar_cache);
                next_sync=now+5000;
            } else if(status==CAL_SYNC_CONNECTED && calendar_base[0]) {
                if(calendar_sync_start(calendar_base,calendar_cache)) app.calendar_status=CAL_SYNC_BUSY;
                next_sync=now+900000;
            } else if(status!=CAL_SYNC_BUSY && status!=CAL_SYNC_AUTH && app.calendar_auto && calendar_base[0] && now>=next_sync) {
                /* Busy at once: it may be over before the next turn. */
                if(calendar_sync_start(calendar_base,calendar_cache)) app.calendar_status=CAL_SYNC_BUSY;
                next_sync=now+900000;
            }
            if(finished || view_year!=app.year || view_month!=app.month || view_day!=app.calendar_day || view_page!=app.calendar_page || view_status!=app.calendar_status) {
                calendar_load_view(&app,calendar_cache);
                if(view_year<0) app.calendar_connected=app.calendar_saved && calendar_base[0]; /* just opened, nothing asked yet */
                view_year=app.year; view_month=app.month; view_day=app.calendar_day; view_page=app.calendar_page; view_status=app.calendar_status;
            }
        }
        if (selected == CURRENCY) {
            enum currency_fetch state = currency_fetch_poll(&app.currency.rates);
            if (state != CURRENCY_FETCH_IDLE) app.currency.status = state;
            /* Once by itself, when they are a day old; then when asked. */
            if (state != CURRENCY_FETCH_BUSY && ((app.currency.request && !(date - app.currency.rates.fetched >= 0 && date - app.currency.rates.fetched < 60)) || (!rates_asked && currency_stale(&app.currency.rates, date))))
                app.currency.status = currency_fetch_start(rates_file, kept_path(rates_log, "currency-error.txt"))
                                          ? CURRENCY_FETCH_BUSY : CURRENCY_FETCH_FAILED;
            app.currency.request = false;
            rates_asked = true;
        }
#ifdef METRO_AUDIO
        if (selected == METRONOME) {
            if (alarm_rang(song)) { /* it waits for the sound */
                write_text(SEEN_FILE, "1"); /* the page stays, with the metronome stopped */
                app.extra.metro.running = false;
                touched = now - IDLE_MS;
            }
            metro_sound(&app, &sound, app.extra.metro.running || now - touched < IDLE_MS);
        }
        metro_worker_update(&app.extra.metro);
#endif
        /* What runs is in use, as is a Calendar link that is being opened elsewhere. A paused timer waits without its page. */
        if (now >= next_seen && ((app.screen == STOPWATCH && app.running) || app.extra.pomo.running ||
                                 app.extra.countdown.running || app.calendar_status == CAL_SYNC_PENDING)) {
            write_text(SEEN_FILE, "1");
            next_seen = now + IDLE_MS / 2;
        }
        bool other_pair = app.touch_button < 0 && selected == CURRENCY && !app.tool_edit && (pair_from != app.currency.keys.from || pair_to != app.currency.keys.to);
        picture(&app);
        /* The card can take a while: what is saved there is on the screen first. */
        if (!panel.fade && extra_save(&app.extra)) continue; /* it says now whether that failed */
        if (!panel.fade && other_pair) {
            pair_from = app.currency.keys.from; /* one try: a full card is no reason to write at every turn */
            pair_to = app.currency.keys.to;
            currency_pair_save(pair_file, pair_from, pair_to);
        }
        if (selected == POMODORO) session_save(&app, selected, session); /* drawing moves it on to the next part */
        if (phase != app.extra.pomo.phase || (dimmed && access(DIM_FILE, F_OK))) { /* that is to be seen; the screen was off */
            phase = app.extra.pomo.phase;
            touched = now;
        }
        bool runs = app.screen == STOPWATCH ? app.running : app.screen == POMODORO ? app.extra.pomo.running :
                    app.screen == COUNTDOWN && app.extra.countdown.running;
        if (dimmed != (dims && runs && now - touched >= DIM_MS)) {
            dimmed = !dimmed;
            if (dimmed) write_text(DIM_FILE, "");
            else unlink(DIM_FILE);
        }
        if (opening_clip) { /* the page is there: opening a song takes seconds */
            app.clip_status = 0;
            app.clip_keys = sock; /* Return ends it early */
            ringtone_load(&app, getenv("Q2_CONTEXT"));
            /* What was pressed meanwhile was not meant for the buttons that only show now: Save would be one of them. */
            char early[64];
            for (ssize_t n; (n = recv(sock, early, sizeof early - 1, MSG_DONTWAIT)) > 0;) {
                early[n] = '\0';
                if (!strcmp(early, "k u 170")) app.quit = true;
            }
            /* Leave an unseen selection untouched even if Return and shutdown arrived together. */
            if (app.quit || stopping) break;
            typed_take(&app, selected);
            opening_clip = false;
            continue;
        }
        int timeout = app.screen == STOPWATCH && app.running ? 50 : 1000;
        if (app_rolling(&app, now))
            timeout = app_rolling(&app, now);
        if (app.screen == COUNTDOWN && app.extra.countdown.running) {
            /* The display shows whole seconds: redraw at the next boundary. */
            int64_t left = app.extra.countdown.due_ms - now;
            timeout = left <= 0 ? 1 : (int)((left - 1) % 1000 + 1);
        }
        if (app.screen == POMODORO && app.extra.pomo.running) {
            int64_t left = app.extra.pomo.due_ms - now;
            timeout = left <= 0 ? 1 : (int)((left - 1) % 1000 + 1);
        }
        if (app.screen == METRONOME && app.extra.metro.running)
            timeout = 20; /* showing a page ends with one of the screen's 60 pictures a second: with this wait, with every other one */
        if (app.screen == WC_DETAIL)
            timeout = second;
        if ((selected == CURRENCY && app.currency.status == CURRENCY_FETCH_BUSY) || (selected == CALENDAR && app.calendar_status == CAL_SYNC_BUSY))
            timeout = 250;
        if (panel.fade)
            timeout = 0;
        struct pollfd poll_input = {.fd = sock, .events = POLLIN};
        int events = poll(&poll_input, 1, timeout);
        if (events < 0 && errno != EINTR)
            break;
        if (events > 0 && !(poll_input.revents & POLLIN))
            break;
        /* All that waits, then one page: showing one takes a frame, and what does not fit into the socket is lost. */
        enum screen page = app.screen;
        for (int left = events > 0 ? 32 : 0; left; --left) {
            char msg[64];
            ssize_t n = recv(sock, msg, sizeof msg - 1, MSG_DONTWAIT);
#ifdef METRO_AUDIO
            if (n > 0 && *msg == 'v') { /* not input: the output or its volume is another now */
                if (sound != MUSIC) { /* or it would take the sound back from an alarm */
                    write_text(SOUND_FILE, "game");
                    sound = ASKED;
                }
            } else /* Both kinds of message must reach the shutdown check below. */
#endif
            if (n > 0) {
                touched = monotonic_ms();
                panel.whole = 2;
                bool was_running=app.extra.countdown.running, was_alarm=app.timer_alarm;
                int64_t old_due=app.extra.countdown.due_ms;
                msg[n] = '\0';
                /* As on Q2 Pod's own dimmed screen: a touch only lights it again, a key does what it always does too. */
                /* Q2 Pod may have removed the file during poll. Wake once, even with more input already queued. */
                if (!strncmp(msg, "t d", 3)) waking = dimmed && !access(DIM_FILE, F_OK);
                if (dimmed) {
                    unlink(DIM_FILE);
                    dimmed = false;
                }
                /* A finger is answered at once, and moves things itself. The wheel's next step does not wait for the last one. */
                if (*msg == 'w') panel.fade = 3;
                else if (!strncmp(msg + 1, " u", 2)) panel.fade = 5;
                else if (!strncmp(msg, "t d", 3)) panel.fade = 0;
                if (!waking || *msg != 't') app_input(&app, msg, touched, &today);
                if (selected == POMODORO || selected == STOPWATCH) session_save(&app, selected, session);
                if(selected==COUNTDOWN && (was_running!=app.extra.countdown.running || old_due!=app.extra.countdown.due_ms)) {
                    alarm_deadline(app.extra.countdown.running?app.extra.countdown.due_ms:0);
                    if(app.extra.countdown.running) timer_keep_length(&app.extra.countdown);
                }
                if (was_alarm && !app.timer_alarm) { /* Dismiss or Done */
                    alarm_deadline(0); /* the menu service may not have looked yet */
                    if (alarm_rang(song)) { /* Q2 Pod's sleep timer, due now, pauses it */
                        char until[32];
                        snprintf(until, sizeof until, "until %lld", (long long)date);
                        write_text("/tmp/q2-utilities.sleep", until);
                    }
                }
                if(selected==RINGTONE && app.clip_request) {
                    bool save=app.clip_request==2;
                    app.clip_status=2;
                    picture_now(&app);
                    bool ok=ringtone_apply(&app,save);
                    app.clip_request=0;
                    app.clip_status=ok?1:-1;
                    if(ok&&save) app.quit=true;
                }
                if (uri && app.screen == HOME)
                    app.quit = true;
            }
            /* Another page may need its events first, and a second Calendar request would replace this one. */
            if (n <= 0 || stopping || app.quit || app.screen != page || app.calendar_request)
                break;
        }
    }
    extra_save(&app.extra);
    /* Before the workers: Q2 Pod gives a tool three seconds to close, and they may need most of them. */
    if (selected == COUNTDOWN)
        timer_keep_pause(&app);
    if (selected == CURRENCY && (pair_from != app.currency.keys.from || pair_to != app.currency.keys.to))
        currency_pair_save(pair_file, app.currency.keys.from, app.currency.keys.to);
    result = (stopping || app.quit) ? 0 : 1;
    if (stopping && !opening_clip)
        typed_keep(&app, selected);
#ifdef METRO_AUDIO
    metro_worker_stop();
#endif
    calendar_sync_stop();
    currency_fetch_stop();
    if (panel.visible != front) {
        var.yoffset = front;
        ioctl(fb, FBIOPAN_DISPLAY, &var);
    }
    if (dimmed) unlink(DIM_FILE);
    close(sock);
    unlink(INPUT_SOCKET);
unmap:
    munmap(memory, fix.smem_len);
close_fb:
    close(fb);
    /* Not through exit(): its handlers may clean up what a request that was left behind still uses. */
    _exit(result ? launch_error(error) : 0);
}
