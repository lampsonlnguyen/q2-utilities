/* SPDX-License-Identifier: MIT
 * Weather's worker from start to exit, the pages it answers with, and the proxy that starts it. The weather services,
 * the clock and the socket's events are stand-ins; a refresh runs at once, or when the test lets it.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "http.h"
#include "weather_proxy.h"
#include "weather.h"

#define ROOT "build/host/weather-worker"
#define Q2_CARD_ROOT ROOT "/card"
#define HOME Q2_CARD_ROOT "/.q2/apps/utilities"

/* The services. */
static int answers, detects, calls, looks; /* what a forecast request gives: 0 all, 1 no week, -1 nothing */
static void (*meanwhile)(void);              /* happens while a forecast is on its way */
static time_t wall;
int weather_request(double lat, double lon, int *temp, int *humidity, int *code, long *updated, char dates[][11],
                    int highs[], int lows[], int precip[], int codes[], int days)
{
    ++calls;
    if (meanwhile) { void (*act)(void) = meanwhile; meanwhile = NULL; act(); }
    if (answers < 0) return -1;
    assert(days == 7 && lon > -180);
    *temp = (int)lat;
    *humidity = 45;
    *code = 61;
    *updated = (long)wall;
    if (answers) return 1;
    for (int i = 0; i < days; ++i) {
        snprintf(dates[i], 11, "2026-12-%02u", (21u + (unsigned)i) % 100);
        highs[i] = 10 + i;
        lows[i] = -i;
        precip[i] = i ? 10 * i - 10 : -1; /* none is known for the first day */
        codes[i] = 3;
    }
    return 0;
}
int weather_geolocate(char *city, size_t size, double *lat, double *lon)
{
    ++looks;
    if (!detects) return -1;
    snprintf(city, size, "Bergen");
    *lat = 60;
    *lon = 5;
    return 0;
}
int weather_geocode_many(const char *query, WeatherGeoResult found[WEATHER_GEO_MAX])
{
    memset(found, 0, 3 * sizeof *found);
    snprintf(found[0].name, sizeof found[0].name, "%s", query);
    strcpy(found[0].region, "Region");
    strcpy(found[0].country, "Land");
    found[0].latitude = 48;
    snprintf(found[1].name, sizeof found[1].name, "%s", query);
    strcpy(found[1].country, "Land");
    found[1].latitude = 1;
    snprintf(found[2].name, sizeof found[2].name, "A|B");
    found[2].latitude = 2;
    return 3;
}
static char logged[4096];
void weather_log(const char *category, const char *detail) { strcat(strcat(strcat(logged, category), ": "), detail); }
const char *weather_http_error(void) { return ""; }

/* The clock, the card and the threads. */
static time_t clock_now(time_t *out) { return out ? *out = wall : wall; }
static time_t set; /* the time of day at which the player was started */
static int clock_up(clockid_t id, struct timespec *ts) { assert(id == CLOCK_BOOTTIME); *ts = (struct timespec){ .tv_sec = wall - set }; return 0; }
static const char *stuck; /* nothing can be renamed onto this file */
static const char *at(const char *path)
{
    static char ring[4][300];
    static unsigned next;
    if (strncmp(path, "/sys/", 5) && strncmp(path, "/tmp/q2-", 8)) return path;
    char *out = ring[next++ % 4];
    snprintf(out, sizeof ring[0], ROOT "%s", path);
    return out;
}
static FILE *card_fopen(const char *path, const char *how) { return fopen(at(path), how); }
static int card_unlink(const char *path) { return unlink(at(path)); }
static char written[2000]; /* what was written out to the card and renamed since the last request, in turn */
static void wrote(const char *what) { size_t n = strlen(written); snprintf(written + n, sizeof written - n, "%s", what); }
static int card_rename(const char *from, const char *to)
{
    if (stuck && !strcmp(strrchr(to, '/') + 1, stuck)) return errno = EIO, -1;
    wrote(" renamed");
    return rename(from, to);
}
static int no_sync; /* the card is gone when it matters */
static int card_fsync(int fd)
{
    char link[32], path[400] = "";
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    assert(readlink(link, path, sizeof path - 1) > 0);
    wrote(strrchr(path, '/'));
    return no_sync ? errno = EIO, -1 : fsync(fd);
}
static int no_thread, hold;
static void *(*held)(void *);
static int launch(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg)
{
    (void)a; (void)arg;
    memset(t, 0, sizeof *t);
    if (no_thread) return EAGAIN;
    if (hold) held = fn;
    else fn(NULL);
    return 0;
}
static int detach(pthread_t t) { (void)t; return 0; }
static int no_curl;
int curl_global_init(long flags) { assert(flags == 3); return no_curl; }

/* The worker's socket: a request, and what else happens, is decided once a second. */
static int no_bind, turn, client = -1;
static struct sockaddr_un bound;
static int (*step)(int turn);
static int worker_bind(int fd, const struct sockaddr *address, socklen_t size)
{
    if (no_bind) return -1;
    bound = *(const struct sockaddr_un *)address;
    snprintf(bound.sun_path, sizeof bound.sun_path, "%s", at(((const struct sockaddr_un *)address)->sun_path));
    return bind(fd, (struct sockaddr *)&bound, size);
}
static int worker_poll(struct pollfd *p, nfds_t n, int wait)
{
    assert(n == 1 && p->events == POLLIN && wait == 1000);
    int asked = step(turn++);
    if (!asked) { ++wall; return 0; }
    client = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(!connect(client, (struct sockaddr *)&bound, sizeof bound) && poll(p, n, 2000) == 1);
    if (asked > 1) { close(client); return 1; } /* gone before it said anything */
    assert(write(client, "Q2SPOT/1\n9\tsettings\n", 20) == 20 && !shutdown(client, SHUT_WR));
    return 1;
}

#define main worker_main
#define time clock_now
#define clock_gettime clock_up
#define fopen card_fopen
#define unlink card_unlink
#define rename card_rename
#define fsync card_fsync
#define bind worker_bind
#define poll worker_poll
#define pthread_create launch
#define pthread_detach detach
#include "../src/weather_browse.c"
#undef main
#undef time
#undef clock_gettime
#undef fopen
#undef unlink
#undef rename
#undef fsync
#undef bind
#undef poll

/* The proxy in the menu's process, and a worker of its own kind: this program again, told how to behave. */
static int impatient; /* do not wait seconds for a worker that will not answer */
static int proxy_wait(const struct timespec *t, struct timespec *left)
{
    return nanosleep(impatient ? &(struct timespec){ .tv_nsec = 1000000 } : t, left);
}
static int proxy_option(int fd, int level, int name, const void *value, socklen_t size)
{
    return setsockopt(fd, level, name, impatient ? &(struct timeval){ .tv_usec = 50000 } : value, size);
}
static int no_fork;
static pid_t proxy_fork(void) { return no_fork ? errno = EAGAIN, -1 : fork(); }
#define HOST_TEST
#define fork proxy_fork
#define nanosleep proxy_wait
#define setsockopt proxy_option
#include "../src/weather_proxy.c"
#undef fork
#undef nanosleep
#undef setsockopt

static void goodbye(int signal_number)
{
    (void)signal_number;
    unlink(ROOT "/still-here");
    _exit(0);
}
static int behave(const char *how)
{
    if (!strcmp(how, "crash")) return 3;
    signal(SIGTERM, strcmp(how, "stubborn") ? goodbye : SIG_IGN);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s", socket_path());
    assert(!bind(fd, (struct sockaddr *)&a, sizeof a) && !listen(fd, 4));
    for (;;) {
        char request[200], reply[300];
        int from = accept(fd, NULL, NULL);
        size_t used = 0;
        for (ssize_t n; (n = read(from, request + used, sizeof request - 1 - used)) > 0;) used += (size_t)n;
        request[used] = 0;
        if (!strcmp(how, "silent")) { pause(); continue; }
        if (!strcmp(how, "short")) strcpy(request, "");
        int n = snprintf(reply, sizeof reply, "%s%s", !strcmp(how, "garbage") ? "<html>" : !strcmp(how, "short") ? "Q2SPOT/1\n" : "Q2SPOT/1\n7\tok\t\t\n", request);
        if (strcmp(how, "empty")) assert(write(from, reply, (size_t)n) == n);
        close(from);
    }
}
/* One request, and its whole answer. */
static const char *page(const char *op, const char *arg, const char *more)
{
    static char out[40000];
    char request[600];
    int pair[2];
    size_t used = 0;
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    int n = snprintf(request, sizeof request, "Q2SPOT/1\n7\t%s\t%s%s%s\n", op, arg, more ? "\t" : "", more ? more : "");
    assert(write(pair[0], request, (size_t)n) == n && !shutdown(pair[0], SHUT_WR));
    *written = 0;
    answer(pair[1]);
    for (ssize_t got; (got = read(pair[0], out + used, sizeof out - 1 - used)) > 0;) used += (size_t)got;
    out[used] = 0;
    close(pair[0]);
    return out;
}
static int shows(const char *got, const char *want)
{
    if (!strstr(got, want)) fprintf(stderr, "expected: %s\ngot:\n%s", want, got);
    return strstr(got, want) != NULL;
}
static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}
static const char *text(const char *path)
{
    static char out[4096];
    FILE *f = fopen(path, "r");
    out[f ? fread(out, 1, sizeof out - 1, f) : 0] = 0;
    if (f) fclose(f);
    return out;
}
static int there(const char *path) { return !access(path, F_OK); }
static void wifi(int up)
{
    put(ROOT "/sys/class/net/wlan0/operstate", up ? "up\n" : "down\n");
}
static void fresh(void)
{
    assert(!system("rm -rf " HOME "/weather " Q2_CARD_ROOT "/.weather " Q2_CARD_ROOT "/.q2/apps/weather; mkdir -p " HOME "/weather"));
    memset(&rt, 0, sizeof rt);
    memset(&fc, 0, sizeof fc);
    answers = calls = looks = hold = no_thread = stopped = turn = 0;
    detects = 1;
    held = NULL;
    stuck = NULL;
    logged[0] = 0;
    wall = 1797849000; /* 2026-12-21 10:30 */
    set = wall - 40;
    wifi(1);
}

/* What the pages say when there is something, half of it, or nothing to show. */
static void check_pages(void)
{
    fresh();
    detects = 0;
    assert(shows(page("location", "0", NULL), "info\t\tWhere you are isn't known\tChoose your Home City in Settings\t"));
    assert(shows(page("location", "1", NULL), "info\t\tNo Saved City\tAdd one from Weather's first page\t"));
    assert(shows(page("settings", "", NULL), "action\twx-refresh\tUpdate Now\tNot yet\t") && !strstr(page("settings", "", NULL), "Remove Saved City"));
    refresh();
    assert(rt.error == WEATHER_GEO && !calls);
    assert(shows(page("menu", "", NULL), "\tMy Location\tChoose your Home City\t0\t") && shows(page("settings", "", NULL), "info\t\tLast update failed\t.q2/apps/utilities/weather/weather.log\t"));
    wifi(0);
    assert(shows(page("settings", "", NULL), "info\t\tWi-Fi is off\tTurn on Wi-Fi to get the weather\t")); /* there is none to show */
    rt.app.locations[1].updated_at = wall;
    assert(shows(page("settings", "", NULL), "info\t\tWi-Fi is off\tShowing the last forecast\t"));

    /* A city whose weather has not come: on its way, no Wi-Fi, no answer. */
    fresh();
    answers = -1;
    hold = 1;
    refresh();
    assert(rt.pending && shows(page("menu", "", NULL), "action\twx-refresh\tUpdate Now\tUpdating") && shows(page("weather", "", NULL), "\tMy Location\tFinding where you are"));
    held(NULL);
    assert(!rt.pending && rt.error == WEATHER_FETCH && calls == 1);
    assert(shows(page("location", "0", NULL), "info\t\tBergen\tCouldn't reach the weather service\t"));
    wifi(0);
    assert(shows(page("location", "0", NULL), "info\t\tBergen\tTurn on Wi-Fi to get the weather\t"));
    rt.error = 0;
    assert(shows(page("location", "0", NULL), "info\t\tBergen\tNo weather yet\t"));
    assert(shows(page("refresh", "", NULL), "\tok\t") && rt.pending);
    assert(shows(page("location", "0", NULL), "info\t\tBergen\tUpdating") && shows(page("settings", "", NULL), "action\twx-refresh\tUpdating"));
    rt.error = WEATHER_FETCH; /* of the time before */
    assert(!strstr(page("settings", "", NULL), "Last update failed") && !strstr(page("settings", "", NULL), "Wi-Fi is off"));

    /* Now without a week, then with one: a chance of rain only where there is one. */
    hold = 0;
    answers = 1;
    held(NULL);
    assert(rt.error == WEATHER_FETCH);
    const char *got = page("location", "0", NULL);
    assert(shows(got, "60" DEG " Rain\tHumidity 45%25\t") && !strstr(got, "Tomorrow") && shows(got, "\tUpdated\tToday, 10:30\t"));
    answers = 0;
    refresh();
    got = page("location", "0", NULL);
    assert(!rt.error && shows(got, "\tH 10" DEG "  L 0" DEG DOT "Humidity 45%25\t"));
    assert(shows(got, "\tToday\tOvercast" DOT "10" DEG " / 0" DEG "\t") && shows(got, "\tTomorrow\tOvercast" DOT "11" DEG " / -1" DEG DOT "Rain 0%25\t") && shows(got, DOT "Rain 50%25\t") && shows(got, "\tSunday 27\t"));
    wall += 86400;
    assert(shows(page("location", "0", NULL), "\tUpdated\tDec 21, 10:30\t"));
    /* No week that belongs to another place. */
    WeatherDay days[Q2_FORECAST_DAYS];
    assert(!weather_daily(NULL, 60, 5, days, 7) && weather_daily(NULL, 60, 6, days, 7) && weather_daily(NULL, 61, 5, days, 7) && weather_daily(NULL, 60, 5, days, 6));

    /* Damaged requests, also in the middle of a letter's code. */
    assert(shows(page("units", "", NULL), "\tok\t") && rt.units_f);
    assert(!strcmp(written, "/units.tmp renamed/units/weather")); /* until the last two, FAT has the old file for half a minute */
    got = page("wx-location", "0", NULL);
    static const int highs[] = { 50, 52, 54, 55, 57, 59, 61 }, lows[] = { 32, 30, 28, 27, 25, 23, 21 };
    for (int i = 0; i < 7; ++i) {
        char both[40];
        snprintf(both, sizeof both, DOT "%d" DEG " / %d" DEG, highs[i], lows[i]);
        assert(shows(got, both));
    }
    assert(shows(got, "info\twx-text-now\t140" DEG " Rain"));
    assert(shows(page("settings\t1\t2\t3\t4\t5\t6\t7\t8\t9\t10\t11\t12", "%zz", NULL), "\tFahrenheit\t")); /* more than it takes: the rest is left */
    assert(shows(page("fly", "", NULL), "\tunsupported\t") && shows(page("cities", "%zz", NULL), "\tbad\t") && shows(page("cities", "%4", NULL), "\tbad\t") && shows(page("cities", "%00", NULL), "\tbad\t"));
    assert(shows(page("cities", "1", "%41%62"), "\tCity name:\tAb\t"));
}

/* Today and Tomorrow are the place's own days, and only on the day of the update: an older week goes by its dates. */
static void check_old_week(void)
{
    const char *got;
    for (int day = -1; day < 2; ++day) { /* the place's 21st is the player's 20th, 21st or 22nd */
        fresh();
        wall += day * 86400;
        refresh();
        got = page("location", "0", NULL);
        assert(shows(got, "\tToday\tOvercast" DOT "10" DEG) && shows(got, "\tTomorrow\tOvercast" DOT "11" DEG));
    }
    fresh();
    refresh();
    wall += 22 * 3600; /* the next morning, without a link */
    answers = -1;
    refresh();
    got = page("location", "0", NULL);
    assert(shows(got, "\tMonday 21\tOvercast" DOT "10" DEG) && !strstr(got, "\tTomorrow\tOvercast" DOT "11" DEG));

    /* A new reading without a week does not make the old week new, nor is the old high and low its own. */
    wall += 4 * 3600; /* the 21st is over everywhere */
    answers = 1;
    refresh();
    got = page("location", "0", NULL);
    assert(shows(got, "\tUpdated\tToday, 12:30\t") && shows(got, "60" DEG " Rain\tHumidity 45%25\t"));
    assert(shows(got, "\tMonday 21\tOvercast" DOT "10" DEG) && !strstr(got, "\tTomorrow\tOvercast" DOT "11" DEG));
    assert(rt.error == WEATHER_FETCH && shows(page("settings", "", NULL), "info\t\tLast update failed\t")); /* so it is asked again soon */
}

/* The time of the last update and whose Today it was go by the player's own clock, summer time included. */
static void zone(const char *name) { setenv("TZ", name, 1); tzset(); }
static int says_all(const char *a, const char *b, const char *c)
{
    const char *got = page("location", "1", NULL);
    return shows(got, a) && shows(got, b) && (!c || shows(got, c)) && !c == !strstr(got, "\tTomorrow\t");
}
static void check_local_time(void)
{
    zone("EST5EDT,M3.2.0,M11.1.0"); /* New York, five hours behind */
    fresh();
    assert(weather_set_location(&rt.app, 1, "New York", 45, -74) == WEATHER_OK);
    wall += 13 * 3600; /* 18:30 on the 21st there */
    refresh();
    assert(says_all("\tUpdated\tToday, 18:30\t", "\tToday\t", "\tTomorrow\t"));
    answers = -1;
    wall += 3600; /* 19:30: tomorrow in UTC */
    refresh();
    assert(says_all("\tUpdated\tToday, 18:30\t", "\tToday\t", "\tTomorrow\t"));
    wall += 5 * 3600; /* after midnight */
    refresh();
    assert(says_all("\tUpdated\tDec 21, 18:30\t", "\tMonday 21\t", NULL));
    assert(shows(page("settings", "", NULL), "\tUpdate Now\tDec 21, 18:30\t"));

    zone("NZST-12NZDT,M9.5.0,M4.1.0/3"); /* Auckland in summer, thirteen hours ahead */
    fresh();
    assert(weather_set_location(&rt.app, 1, "Auckland", 45, 174) == WEATHER_OK);
    refresh();
    assert(says_all("\tUpdated\tToday, 23:30\t", "\tToday\t", "\tTomorrow\t"));
    answers = -1;
    wall += 3600; /* half past midnight there, the same day in UTC */
    refresh();
    assert(says_all("\tUpdated\tDec 21, 23:30\t", "\tMonday 21\t", NULL));
    zone("UTC");
}

/* Without a link a far city's names go when its own day is over, not at the player's midnight. */
static void check_far_city(void)
{
    static const struct { const char *name; double longitude; int hours, today; } looks_at[] = {
        { "Tokyo", 139.7, 4, 1 },          /* 23:30 there */
        { "Tokyo", 139.7, 7, 0 },          /* 02:30 */
        { "Los Angeles", -118.2, 13, 1 },  /* 15:30, and 23:30 for the player */
        { "Vorkuta", 64, 10, 1 },          /* 23:30: of all places its clock is furthest behind the sun */
        { "Urumqi", 87.6, 5, 1 } };        /* 23:30: its clock is two hours ahead of the sun */
    for (unsigned i = 0; i < sizeof looks_at / sizeof *looks_at; ++i) {
        fresh();
        assert(weather_set_location(&rt.app, 1, looks_at[i].name, 45, looks_at[i].longitude) == WEATHER_OK);
        refresh();
        assert(shows(page("location", "1", NULL), "\tToday\tOvercast" DOT "10" DEG));
        wall += looks_at[i].hours * 3600;
        answers = -1;
        refresh();
        const char *got = page("location", "1", NULL);
        assert(shows(got, looks_at[i].today ? "\tToday\tOvercast" DOT "10" DEG : "\tMonday 21\tOvercast" DOT "10" DEG));
        assert(!strstr(got, "\tTomorrow\t") == !looks_at[i].today);
        assert(shows(page("location", "0", NULL), "\tToday\tOvercast" DOT "10" DEG));
    }
}

/* Another city of the same name is another city, and until its weather comes it has none: not that of the one before. */
static void check_same_name(void)
{
    static const char *const slots[] = { "0", "1" };
    for (int slot = 0; slot < 2; ++slot) {
        char arg[64], line[64];
        fresh();
        page("cities", slots[slot], "Paris");
        snprintf(arg, sizeof arg, "%d 48.000000 0.000000", slot);
        assert(shows(page("savecity", arg, NULL), slot ? "Paris is your Saved City" : "Paris is your Home City"));
        assert(shows(page("location", slots[slot], NULL), "\t48" DEG " Rain\t") && shows(page("location", slots[slot], NULL), "\tToday\tOvercast"));
        answers = -1;
        snprintf(arg, sizeof arg, "%d 1.000000 0.000000", slot);
        assert(shows(page("savecity", arg, NULL), slot ? "Paris is your Saved City" : "Paris is your Home City"));
        const char *got = page("location", slots[slot], NULL);
        assert(shows(got, "info\t\tParis\tCouldn't reach the weather service\t") && !strstr(got, "48" DEG) && !strstr(got, "Overcast"));
        snprintf(line, sizeof line, "%d|1|Paris|1.000000|0.000000|0|", slot);
        assert(strstr(text(HOME "/weather/state"), line));
        answers = 0;
        refresh();
        assert(shows(page("location", slots[slot], NULL), "\t1" DEG " Rain\t"));
        memset(&rt.app, 0, sizeof rt.app); /* and at the next start */
        assert(!load_state() && !strcmp(rt.app.locations[slot].name, "Paris") && rt.app.locations[slot].latitude == 1);
    }
}

/* A press while an update is on its way is carried out when that one is done. */
static void find_me(void) { assert(rt.pending && shows(page("autohome", "", NULL), "Finding your location") && !strcmp(written, "/weather")); }
static void remove_saved(void) { assert(rt.pending && shows(page("clear", "", NULL), "Saved City removed")); }
static void check_press_meanwhile(void)
{
    fresh();
    page("cities", "0", "Oslo");
    assert(shows(page("savecity", "0 48.000000 0.000000", NULL), "Oslo is your Home City"));
    looks = 0;
    meanwhile = find_me;
    refresh(); /* it had already decided to keep Oslo */
    assert(!meanwhile && !rt.pending && looks == 1 && shows(page("menu", "", NULL), "\tBergen\tMy Location" DOT "60" DEG " Rain\t"));
    assert(strstr(text(HOME "/weather/state"), "0|1|Bergen|60.000000|"));

    page("cities", "1", "Paris");
    assert(shows(page("savecity", "1 48.000000 0.000000", NULL), "Paris is your Saved City"));
    wall += 60;
    meanwhile = remove_saved;
    refresh();
    assert(!meanwhile && !rt.pending && !strstr(page("menu", "", NULL), "Paris") && strstr(text(HOME "/weather/state"), "\n1|0|"));
    assert(rt.app.locations[0].updated_at == wall); /* Home's own update was not lost with it */
}

static void choose_paris(void)
{
    assert(shows(page("savecity", "1 48.000000 0.000000", NULL), "Paris is your Saved City"));
}
/* A city chosen while an update is on its way is not lost, nor shown with another city's weather. */
static void check_choice(void)
{
    fresh();
    page("cities", "1", "Paris");
    assert(shows(page("cities", "1", "Paris"), "action\twx-savecity\tParis\tRegion, Land\t1 48.000000 0.000000\t") && shows(page("cities", "1", "Paris"), "\tParis\tLand\t1 1.000000 0.000000\t"));
    assert(shows(page("savecity", "1 47.000000 0.000000", NULL), "Search again: the results changed"));
    assert(shows(page("savecity", "2 48.000000 0.000000", NULL), "Search again: the results changed"));
    assert(shows(page("savecity", "1 2.000000 0.000000", NULL), "Couldn't save that place") && !rt.app.locations[1].used); /* a name the card's list cannot hold */
    meanwhile = choose_paris;
    refresh();
    WeatherLocation *paris = &rt.app.locations[1];
    assert(calls == 3 && !rt.pending && !rt.error && paris->used && !strcmp(paris->name, "Paris") && paris->valid && paris->temperature_c == 48);
    assert(!strcmp(rt.app.locations[0].name, "Bergen") && rt.app.locations[0].temperature_c == 60);
    assert(strstr(text(HOME "/weather/state"), "1|1|Paris|48.000000|0.000000|1|48|"));
    assert(shows(page("settings", "", NULL), "\tSaved City\tParis\t") && shows(page("settings", "", NULL), "action\twx-clear\tRemove Saved City"));

    assert(shows(page("menu", "", NULL), "\tParis\tSaved City" DOT "48" DEG " Rain\t1\t") && shows(page("menu", "", NULL), "\tBergen\tMy Location" DOT "60" DEG " Rain\t0\t"));

    /* A home chosen by hand is not looked for again. */
    page("cities", "0", "Oslo");
    no_sync = 1; /* the card does not take it */
    assert(shows(page("savecity", "0 48.000000 0.000000", NULL), "Couldn't save that place") && strstr(text(HOME "/weather/state"), "0|1|Bergen|") && !there(HOME "/weather/state.tmp"));
    no_sync = 0;
    assert(shows(page("savecity", "0 48.000000 0.000000", NULL), "Oslo is your Home City"));
    looks = 0;
    refresh();
    assert(!looks && shows(page("menu", "", NULL), "\tOslo\tHome City" DOT "48" DEG " Rain\t") && shows(page("settings", "", NULL), "\tHome City\tOslo\t0\t"));
    assert(!rename(HOME "/weather", HOME "/away")); /* nor while the card is out, and it is still Oslo when it is back */
    refresh();
    assert(!looks && !strcmp(rt.app.locations[0].name, "Oslo"));
    assert(shows(page("autohome", "", NULL), "Couldn't change the Home City") && !looks); /* it cannot, and says so */
    assert(!rename(HOME "/away", HOME "/weather"));
    refresh();
    assert(!looks && strstr(text(HOME "/weather/state"), "0|1|Oslo|48.000000|"));
    assert(shows(page("autohome", "", NULL), "Finding your location") && looks == 1 && !strcmp(rt.app.locations[0].name, "Bergen"));
    assert(shows(page("settings", "", NULL), "\tHome City\tAutomatic, from your Wi-Fi\t0\t"));
    assert(!rename(HOME "/weather", HOME "/away")); /* without the card the last place found stays */
    refresh();
    assert(looks == 1 && !strcmp(rt.app.locations[0].name, "Bergen") && !rename(HOME "/away", HOME "/weather"));
    refresh();
    assert(looks == 2);

    /* Without a thread it says that it failed, and can be asked again. */
    no_thread = 1;
    refresh();
    assert(!rt.pending && rt.error == WEATHER_FETCH);
    no_thread = 0;
    refresh();
    assert(!rt.error);
    stopped = 1; /* closing: no more requests */
    calls = 0;
    refresh();
    assert(!calls && rt.error == WEATHER_OFFLINE);
}

#define OLD_STATE "Q2W1\n0|1|Lima|-12.000000|-77.000000|1|19|80|3|1797000000\n1|0|-|0.000000|0.000000|0|0|0|0|0\n"
/* What the Weather app saved comes along once, wherever that app is. */
static void check_import(void)
{
    static const struct { const char *folder, *q2app; int taken; } apps[] = {
        { "/.weather", NULL, 1 }, { "/.q2/apps/weather", "name=Weather\nrelocatable=1\n", 1 }, { "/.q2/apps/weather", "relocatable=1\r\nname=Weather\r\n", 1 },
        { "/.q2/apps/weather", "name=Weather\n", 0 }, { "/.q2/apps/weather", NULL, 0 } };
    for (unsigned i = 0; i < sizeof apps / sizeof *apps; ++i) {
        char command[300], path[200];
        fresh();
        snprintf(command, sizeof command, "mkdir -p '%s%s'", Q2_CARD_ROOT, apps[i].folder);
        assert(!system(command));
        snprintf(path, sizeof path, "%s%s/q2-weather", Q2_CARD_ROOT, apps[i].folder);
        put(path, "program");
        snprintf(path, sizeof path, "%s%s/q2app", Q2_CARD_ROOT, apps[i].folder);
        if (apps[i].q2app) put(path, apps[i].q2app);
        snprintf(path, sizeof path, "%s%s/state", Q2_CARD_ROOT, apps[i].folder);
        put(path, OLD_STATE);
        strcpy(strrchr(path, '/'), "/units");
        put(path, "1");
        strcpy(strrchr(path, '/'), "/manual-home");
        put(path, "1");
        stuck = "manual-home"; /* the first three times, the card refuses */
        migrate_weather();
        assert(!there(HOME "/weather/state")); /* not without the mark that keeps its Home City */
        stuck = "state";
        assert(load_state() == -1 && rt.unread == apps[i].taken); /* still to come, so nothing may take its place */
        stuck = NULL;
        no_sync = 1;
        migrate_weather();
        no_sync = 0;
        assert(!there(HOME "/weather/state") && !there(HOME "/weather/state.tmp") && there(HOME "/weather/.migrated") == !apps[i].taken);
        *written = 0;
        migrate_weather();
        assert(!strcmp(written, apps[i].taken ? "/state.tmp renamed/state/weather/units.tmp renamed/units/weather" : "")); /* each before the next */
        assert(there(HOME "/weather/.migrated") && there(HOME "/weather/state") == apps[i].taken && there(path));
        assert(load_units() == apps[i].taken && manual_home_enabled() == apps[i].taken);
        if (!apps[i].taken) continue;
        assert(!load_state() && !strcmp(rt.app.locations[0].name, "Lima") && rt.app.locations[0].temperature_c == 19 && !strcmp(text(HOME "/weather/state"), OLD_STATE));
        assert(!unlink(HOME "/weather/state"));
        migrate_weather(); /* once: what was removed since stays removed */
        assert(!there(HOME "/weather/state"));
        assert(!unlink(HOME "/weather/.migrated"));
        put(HOME "/weather/state", "mine"); /* and what is there is never replaced */
        migrate_weather();
        assert(!strcmp(text(HOME "/weather/state"), "mine"));
    }
}

static int stops_at, retried;
static int offline(int at_turn)
{
    if (at_turn == stops_at) raise(SIGTERM);
    if (calls > retried) { retried = calls; assert(at_turn == 10 * (calls - 1)); } /* ten seconds apart */
    return 0;
}
static int clock_set_by; /* by the time service, a second after the worker started; a page is opened after that */
static int sets_clock(int at_turn)
{
    if (at_turn == 1) { wall += clock_set_by; set += clock_set_by; }
    if (at_turn == 3) close(client);
    if (at_turn != 2) return offline(at_turn);
    ++wall;
    return 1;
}
static int asks(int at_turn)
{
    char got[64];
    if (at_turn == 1) { assert(read(client, got, sizeof got) > 12 && !strncmp(got, "Q2SPOT/1\n9\tok", 13)); close(client); }
    return at_turn == 0 ? 1 : at_turn == 100 ? 2 : 0;
}
/* The worker starts with an update, tries a failed one three times more, and leaves when nobody asks for ten minutes. */
static void check_worker(void)
{
    fresh();
    answers = -1;
    detects = 0;
    put(HOME "/weather/state", OLD_STATE);
    put(HOME "/weather/units", "1");
    step = offline;
    stops_at = 200;
    retried = 0;
    assert(worker_main() == 0 && turn == 201 && calls == 4 && rt.units_f && !strcmp(rt.app.locations[0].name, "Lima") && rt.app.locations[0].temperature_c == 19);
    fresh();
    step = asks;
    assert(worker_main() == 0 && turn == 1 + 1 + 98 + 1 + 600 && calls == 1 && !there(at(SOCKET_PATH)));
    assert(strstr(text(HOME "/weather/state"), "0|1|Bergen|60.000000|5.000000|1|60|45|61|1797849000\n"));
    /* Wi-Fi brings the right time as well: the tries and the ten minutes go on as if nothing had happened. */
    static const int by[] = { -7 * 3600, 7 * 3600, -86400 * 400, 86400 * 400 };
    for (unsigned i = 0; i < sizeof by / sizeof *by; ++i) {
        fresh();
        answers = -1;
        step = sets_clock;
        clock_set_by = by[i];
        stops_at = -1;
        retried = 0;
        assert(worker_main() == 0 && turn == 3 + 600 && calls == 4);
        /* Opened again after the clock was set: once a minute, as always. */
        last_try = uptime();
        wall += by[i];
        set += by[i];
        page("menu", "", NULL);
        assert(calls == 4);
        wall += 60;
        page("menu", "", NULL);
        page("menu", "", NULL);
        assert(calls == 5);
    }
    fresh();
    no_curl = 1;
    assert(worker_main() == 1 && strstr(logged, "curl_global_init failed") && !calls);
    no_curl = 0;
    no_bind = 1;
    assert(worker_main() == 1 && !calls);
    no_bind = 0;

    /* Opened again: a new update once a minute if there is a reason, never otherwise. */
    fresh();
    refresh();
    last_try = uptime();
    calls = 0;
    page("menu", "", NULL);
    wall += 900;
    page("menu", "", NULL);
    assert(!calls);
    wall += 1;
    page("menu", "", NULL);
    page("menu", "", NULL);
    assert(calls == 1);
    answers = -1;
    rt.error = WEATHER_FETCH;
    wall += 59;
    page("menu", "", NULL);
    assert(calls == 1);
    wall += 1;
    page("menu", "", NULL);
    page("menu", "", NULL);
    assert(calls == 2);
    rt.error = 0;
    page("cities", "1", "Paris");
    page("savecity", "1 48.000000 0.000000", NULL); /* it gets no weather */
    rt.error = 0;
    wall += 60;
    rt.app.locations[0].updated_at = wall;
    calls = 0;
    page("menu", "", NULL);
    assert(calls == 2);
    rt.error = 0;
    rt.app.locations[1].valid = 1;
    rt.app.locations[1].updated_at = wall += 2000; /* the newer of the two counts */
    page("menu", "", NULL);
    assert(calls == 2 && shows(page("settings", "", NULL), "\tUpdate Now\tToday, 11:"));

    /* The clock was set back after the last update, by a minute or by hours: one new update, then as always. */
    static const int back[] = { 61, 7 * 3600 };
    for (unsigned i = 0; i < sizeof back / sizeof *back; ++i) {
        fresh();
        refresh();
        last_try = uptime();
        calls = 0;
        wall -= back[i];
        set -= back[i];
        page("menu", "", NULL);
        assert(!calls);
        wall += 60;
        page("menu", "", NULL);
        wall += 60;
        page("menu", "", NULL);
        assert(calls == 1);
    }
}

/* The engine's own limits. */
static int radio, switched, refuses_on, refuses_off;
static int radio_state(void *x) { (void)x; return radio; }
static int radio_set(void *x, int on) { (void)x; switched = switched * 10 + 1 + on; return on ? refuses_on : refuses_off; }
static void check_engine(void)
{
    WeatherApp app;
    WeatherBackend b = backend;
    b.wifi_state = radio_state;
    b.set_wifi = radio_set;
    fresh();
    weather_init(&app);
    assert(weather_refresh(NULL, &b, 1) == WEATHER_INVALID && weather_refresh(&app, NULL, 1) == WEATHER_INVALID);
    b.detect_location = NULL;
    assert(weather_refresh(&app, &b, 1) == WEATHER_INVALID && weather_refresh(&app, &b, 0) == WEATHER_OK);
    b.detect_location = backend.detect_location;
    /* The radio is left as it was found, also when it cannot be switched on. */
    assert(weather_refresh(&app, &b, 1) == WEATHER_OK && switched == 2121);
    switched = 0;
    refuses_on = 1;
    assert(weather_refresh(&app, &b, 1) == WEATHER_RADIO && switched == 21);
    refuses_on = 0;
    refuses_off = 1;
    assert(weather_refresh(&app, &b, 1) == WEATHER_RADIO);
    switched = 0;
    radio = 1;
    assert(weather_refresh(&app, &b, 1) == WEATHER_OK && !switched);
    radio = -1;
    assert(weather_refresh(&app, &b, 1) == WEATHER_RADIO && !switched);

    /* A damaged list is refused whole. */
    char good[2048], bad[2100];
    assert(weather_write(&app, good, sizeof good) > 0 && !weather_read(&app, good));
    static const struct { const char *from, *to; } damage[] = { { "Q2W2", "Q2W3" }, { "0|1|Bergen", "1|1|Bergen" }, { "0|1|Bergen", "0|2|Bergen" }, { "60.000000", "95.000000" },
        { "|1797849000\n", "|1797849000 \n" }, { "0|1|2026-12-22", "0|0|2026-12-22" }, { "2026-12-22", "2026/12/22" }, { "0|1|2026-12-22", "1|1|2026-12-22" } };
    for (unsigned i = 0; i < sizeof damage / sizeof *damage; ++i) {
        char *place = strstr(good, damage[i].from);
        assert(place);
        snprintf(bad, sizeof bad, "%.*s%s%s", (int)(place - good), good, damage[i].to, place + strlen(damage[i].from));
        assert(weather_read(&app, bad) == -1 && !strcmp(app.locations[0].name, "Bergen") && app.locations[0].forecast_valid);
    }
    snprintf(bad, sizeof bad, "%sx", good);
    assert(weather_read(&app, bad) == -1 && weather_read(&app, "Q2W2\n") == -1 && weather_read(NULL, good) == -1);
}

static const char *through_proxy(const char *request)
{
    static char out[400];
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    weather_browse_reply(pair[1], request);
    close(pair[1]);
    size_t used = 0;
    for (ssize_t n; (n = read(pair[0], out + used, sizeof out - 1 - used)) > 0;) used += (size_t)n;
    out[used] = 0;
    close(pair[0]);
    return out;
}
/* Whatever its worker does, the menu gets an answer with its own number, and the next request a new chance. */
static void check_proxy(void)
{
    static const char *const bad[] = { "crash", "garbage", "empty", "short", "silent" };
    static const struct { const char *request, *id; } asked[] = { { "Q2SPOT/1\n12345678901234567890123\tweather\n", "12345678901234567890123" },
        { "Q2SPOT/1\n123456789012345678901234\tweather\n", "0" }, { "Q2SPOT/1\nx\tweather\n", "0" }, { "Q2SPOT/2\n5\tweather\n", "0" }, { "", "0" } };
    int spare = dup(0), unused;
    close(spare);
    assert(!strcmp(socket_path(), "/tmp/q2-utilities-weather.browse.sock") && !strcmp(binary_path(), "/tmp/q2-utilities-weather.bin"));
    setenv("WEATHER_ROOT", ROOT, 1);
    setenv("WEATHER_HELPER", ROOT "/no-such-program", 1);
    assert(shows(through_proxy("Q2SPOT/1\n12\tweather\n"), "Q2SPOT/1\n12\terror\tWeather unavailable - try again\t\n") && !child);
    setenv("WEATHER_HELPER", "/proc/self/exe", 1);
    no_fork = 1;
    for (unsigned i = 0; i < sizeof asked / sizeof *asked; ++i) {
        char want[100];
        snprintf(want, sizeof want, "Q2SPOT/1\n%s\terror\t", asked[i].id);
        assert(shows(through_proxy(asked[i].request), want) && !child);
    }
    no_fork = 0;
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; ++i) {
        setenv("WEATHER_BEHAVES", bad[i], 1);
        impatient = !strcmp(bad[i], "silent");
        if (impatient) { /* give it the time to start */
            impatient = 0;
            int fd = open_weather(-1);
            assert(fd >= 0 && !close(fd));
            impatient = 1;
        }
        assert(!strcmp(through_proxy("Q2SPOT/1\n34\tweather\n"), "Q2SPOT/1\n34\terror\tWeather unavailable - try again\t\n"));
        impatient = 0;
        put(ROOT "/still-here", "");
        weather_browse_stop();
        assert(!child && there(ROOT "/still-here") == !i); /* one that runs is asked to end, not killed */
        unused = dup(0);
        assert(unused == spare && !close(unused)); /* nothing is left open */
    }
    setenv("WEATHER_BEHAVES", "stubborn", 1);
    assert(!strcmp(through_proxy("Q2SPOT/1\n7\tweather\n"), "Q2SPOT/1\n7\tok\t\t\nQ2SPOT/1\n7\tweather\n"));
    pid_t first = child;
    assert(first > 0 && shows(through_proxy("Q2SPOT/1\n7\twx-now\n"), "wx-now") && child == first); /* one worker for all */
    siginfo_t end;
    assert(!kill(first, SIGKILL) && !waitid(P_PID, (id_t)first, &end, WEXITED | WNOWAIT)); /* it has ended, and nobody has noticed: the next page gets a new one */
    assert(!strncmp(through_proxy("Q2SPOT/1\n7\tweather\n"), "Q2SPOT/1\n7\tok\t", 14) && child > 0 && child != first);
    first = child;
    impatient = 1;
    weather_browse_stop(); /* asked to end, then ended */
    impatient = 0;
    assert(!child && kill(first, 0) && errno == ESRCH && !there(socket_path()));
    child = 1; /* one that is not ours to wait for */
    weather_browse_tick();
    assert(!child);
    unsetenv("WEATHER_ROOT");
}

/* Started while the card is out for a moment, as after Standby: the owner's language and unit come with the first page once it is
 * back, and are read once. */
static void check_card_back(void)
{
    static const char kept[] = "\tTemperatur\tGrad Fahrenheit\t";
    put(ROOT "/config.ini", "[Q2POD]\nLANG=de\n");
    put(ROOT "/q2-lang-de.tsv", "");
    assert(!setenv("Q2_LANG_DATA", ROOT, 1) && !system("mkdir " HOME "/lang && cp lang/de.menu.q2l " HOME "/lang"));
    step = offline;
    for (int press = 0; press < 2; ++press) {
        fresh();
        put(HOME "/weather/.migrated", "");
        put(HOME "/weather/units", "1");
        stops_at = retried = 0;
        assert(!rename(HOME, HOME "-out") && worker_main() == 0 && shows(page("settings", "", NULL), "\tTemperature\tCelsius\t") && !rename(HOME "-out", HOME));
        if (press) page("units", "", NULL); /* it changes what the page has shown */
        assert(shows(page("settings", "", NULL), kept));
        put(HOME "/weather/units", "0");
        assert(shows(page("settings", "", NULL), kept));
    }
    fresh(); /* the Weather app's unit is still to be copied */
    assert(!system("mkdir " Q2_CARD_ROOT "/.weather"));
    put(Q2_CARD_ROOT "/.weather/units", "1");
    stops_at = retried = 0;
    assert(!rename(HOME, HOME "-out") && worker_main() == 0 && !rename(HOME "-out", HOME));
    assert(shows(page("settings", "", NULL), "\tTemperatur\tGrad Celsius\t") && load_state() == -1);
    assert(shows(page("settings", "", NULL), kept));
    unsetenv("Q2_LANG_DATA");
    fresh();
    stops_at = retried = 0;
    assert(worker_main() == 0); /* English again for the checks after this one */
    put(HOME "/weather/units", "1");
    assert(shows(page("settings", "", NULL), "\tTemperature\tCelsius\t")); /* never chosen: not looked for again */
}

int main(void)
{
    if (getenv("WEATHER_BEHAVES")) return behave(getenv("WEATHER_BEHAVES"));
    assert(!system("rm -rf " ROOT " && mkdir -p " HOME "/weather " ROOT "/tmp " ROOT "/sys/class/net/wlan0"));
    put(HOME "/q2-utilities", "program");
    unsetenv("WEATHER_ROOT");
    setenv("TZ", "UTC", 1);
    setenv("Q2_APP_DIR", ROOT, 1); /* not the app's folder, nor is there one in the usual place */
    assert(!strcmp(q2_app_dir(), Q2_CARD_ROOT "/.utilities"));
    *(char *)q2_app_dir() = 0;
    setenv("Q2_APP_DIR", HOME "//", 1);
    assert(!strcmp(q2_app_dir(), HOME));
    /* Started while the card is out: the answer is kept, so it has to be right once the card is back. */
    *(char *)q2_app_dir() = 0;
    assert(!rename(HOME, HOME "-out") && !strcmp(q2_app_dir(), HOME) && load_state() == -1 && rt.unread);
    assert(!rename(HOME "-out", HOME) && load_state() == -1 && !rt.unread); /* there, and without cities yet */
    check_pages();
    check_old_week();
    check_local_time();
    check_far_city();
    check_choice();
    check_same_name();
    check_press_meanwhile();
    check_import();
    check_worker();
    check_card_back();
    check_engine();
    check_proxy();
    puts("Weather worker checks passed");
    return 0;
}
