/* SPDX-License-Identifier: MIT */
#include "art.h"
#include "card_settle.h"
#include "http.h"
#include "weather.h"
#include "q2_lang.h"

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifdef WEATHER_INTEGRATED
#define SOCKET_PATH "/tmp/q2-utilities-weather.browse.sock"
#else
#define SOCKET_PATH "/tmp/q2-weather.browse.sock"
#endif
#define Q2_APP_ID "utilities"
#include "q2_app_dir.h"   /* .utilities, or .q2/apps/utilities on Q2 Pod 2.x */
#define STATE_PATH q2_app_path("weather/state")
#define STATE_TEMP q2_app_path("weather/state.tmp")
#define MANUAL_HOME_PATH q2_app_path("weather/manual-home")
#define UNITS_PATH q2_app_path("weather/units")
#define UNITS_TEMP q2_app_path("weather/units.tmp")
#define CAPS_PATH "/tmp/q2-addon.caps" /* the firmware's card-app words */
#define WIRE_MAX 8192
#define ROW_MAX 32768

typedef struct {
    WeatherApp app;
    int state;
    int pending;
    int error;
    int units_f;
    int card_out; /* when the language and the unit were read */
    char search[80];
    WeatherGeoResult search_matches[WEATHER_GEO_MAX];
    int search_count;
    int search_pending;
    time_t search_failed; /* uptime of the last lookup that failed */
    int generation, rerun;
    int unread; /* the cities on the card could not be read or understood, so they are not written over */
    int art; /* the firmware draws row covers */
} Runtime;

typedef struct {
    char rows[ROW_MAX];
    size_t used;
    int count;
    char message[128];
    char status[16];
} Reply;

static Runtime rt;

/* A path as the Q2 has it; on a computer (the host checks) under $WEATHER_ROOT. */
#ifdef HOST
static const char *R(const char *path) {
    static _Thread_local char buf[4][512];
    static _Thread_local int at;
    const char *root = getenv("WEATHER_ROOT");
    if (!root) return path;
    at = (at + 1) % 4;
    snprintf(buf[at], sizeof buf[at], "%s%s", root, path);
    return buf[at];
}
#else
#define R(path) (path)
#endif
static volatile sig_atomic_t stopped;
static pthread_mutex_t state_mutex = PTHREAD_MUTEX_INITIALIZER;

static void stop_server(int signo) {
    (void)signo;
    stopped = 1;
}

/* Length of the UTF-8 character at s, 0 when it is malformed or cut short. */
static int character(const char *s) {
    const unsigned char *b = (const unsigned char *)s;
    int n = b[0] < 0x80 ? 1 : b[0] < 0xc2 ? 0 : b[0] < 0xe0 ? 2 : b[0] < 0xf0 ? 3 : b[0] < 0xf5 ? 4 : 0;
    for (int i = 1; i < n; i++)
        if ((b[i] & 0xc0) != 0x80) return 0;
    if ((b[0] == 0xe0 && b[1] < 0xa0) || (b[0] == 0xed && b[1] > 0x9f) ||
        (b[0] == 0xf0 && b[1] < 0x90) || (b[0] == 0xf4 && b[1] > 0x8f))
        return 0;
    return n;
}

/* Names come from the network and are cut to fit: only whole characters go on to the firmware. */
static int escape(char *dst, size_t cap, const char *src) {
    size_t at = 0;
    for (int n; *src; src += n ? n : 1) {
        unsigned char c = (unsigned char)*src;
        n = character(src);
        if (c == '%' || c == '\t' || c == '\n' || c == '\r') {
            if (at + 3 >= cap) return -1;
            at += (size_t)snprintf(dst + at, cap - at, "%%%02X", c);
        } else {
            if (at + (size_t)n >= cap) return -1;
            memcpy(dst + at, src, (size_t)n);
            at += (size_t)n;
        }
    }
    if (at >= cap) return -1;
    dst[at] = 0;
    return (int)at;
}

static int unescape(char *p) {
    char *out = p;
    while (*p) {
        if (*p != '%') {
            *out++ = *p++;
            continue;
        }
        if (!p[1] || !p[2]) return -1;
        char digits[3] = { p[1], p[2], 0 };
        char *end = NULL;
        long value = strtol(digits, &end, 16);
        if (*end || value < 1 || value > 255) return -1;
        *out++ = (char)value;
        p += 3;
    }
    *out = 0;
    return 0;
}

static void row(Reply *reply, const char *kind, const char *uri, const char *title,
                const char *subtitle, const char *context) {
    if (reply->count >= 50) return;
    char namespaced[16]; /* Q2 Pod op[16]: 15 bytes plus NUL. */
#ifdef WEATHER_INTEGRATED
    if (*uri) {
        /* New keys also avoid stale artwork left in RAM by previous versions. */
        int n = snprintf(namespaced, sizeof namespaced, "wx-%s", uri);
        if (n < 0 || n >= (int)sizeof namespaced) return;
        if (!strcmp(uri, "location")) {
            /* Only the slot is needed for text-only rows. */
            context = context[0] == '1' ? "1" : "0";
        } else if (!strcmp(uri, "now") || !strcmp(uri, "day")) {
            /* No existing cover key can match these text-only info rows. */
            snprintf(namespaced, sizeof namespaced, "wx-text-%s", uri);
        }
        uri = namespaced;
    }
#else
    (void)namespaced;
#endif
    const char *parts[] = { kind, uri, title, subtitle, context, "" };
    char escaped[6][1024];
    for (int i = 0; i < 6; i++) {
        if (escape(escaped[i], sizeof escaped[i], parts[i]) < 0) return;
    }
    size_t left = sizeof reply->rows - reply->used;
    int n = snprintf(reply->rows + reply->used, left, "%s\t%s\t%s\t%s\t%s\t%s\n", escaped[0],
                     escaped[1], escaped[2], escaped[3], escaped[4], escaped[5]);
    if (n <= 0 || (size_t)n >= left) return;
    reply->used += (size_t)n;
    reply->count++;
}

static void info(Reply *reply, const char *title, const char *subtitle) {
    row(reply, "info", "", title, subtitle, "");
}

/* Import once, without deleting the old card or overwriting new settings.
 * A marker prevents resurrecting a manually cleared home city on restart. */
static void migrate_weather(void) {
    const char *marker = q2_app_path("weather/.migrated");
    if (!access(R(marker), F_OK) || errno != ENOENT) return;
    /* Weather, the standalone app, wherever Q2 Pod keeps it */
    /* The mark first: a Home City that comes without it would be replaced by the place found by itself. */
    const char *old[] = {q2_other_app_path("weather", "manual-home"), q2_other_app_path("weather", "state"),
                         q2_other_app_path("weather", "units")};
    const char *dest[] = {MANUAL_HOME_PATH, STATE_PATH, UNITS_PATH};
    const char *temp[] = {q2_app_path("weather/manual-home.tmp"), STATE_TEMP, UNITS_TEMP};
    (void)mkdir(R(q2_app_path("weather")), 0755);
    for (int i = 0; i < 3; i++) {
        if (!access(R(dest[i]), F_OK)) continue;
        if (errno != ENOENT) return; /* it may be there: not written over */
        FILE *in = fopen(R(old[i]), "rb");
        if (!in) { if (errno != ENOENT) return; continue; }
        FILE *out = fopen(R(temp[i]), "wb");
        if (!out) { fclose(in); return; }
        char buf[2048];
        size_t n;
        int ok = 1;
        while ((n = fread(buf, 1, sizeof buf, in)) > 0)
            if (fwrite(buf, 1, n, out) != n) { ok = 0; break; }
        if (ferror(in)) ok = 0;
        fclose(in);
        if (fflush(out) || fsync(fileno(out))) ok = 0;
        if (fclose(out)) ok = 0;
        if (!ok || rename(R(temp[i]), R(dest[i]))) {
            unlink(R(temp[i]));
            return;
        }
        card_settle(R(dest[i])); /* until then, a power cut leaves it empty, and what is there is not imported again */
    }
    FILE *f = fopen(R(marker), "wb");
    if (f) fclose(f);
}

static int load_state(void) {
    char buf[2048];
    migrate_weather();
    FILE *f = fopen(R(STATE_PATH), "rb");
    /* No file is a first start, but not while the standalone app's is still to be copied. */
    rt.unread = !f && (errno != ENOENT || access(R(q2_app_path("weather/.migrated")), F_OK));
    if (!f) return -1;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    rt.unread = ferror(f);
    fclose(f);
    if (rt.unread) return -1;
    buf[n] = 0;
    int bad = weather_read(&rt.app, buf);
    rt.unread = bad && n; /* damaged: whoever repairs the file has the cities back */
    return bad;
}

/* 1 when the card has the state, 0 when it still has the one before. */
static int save_state(void) {
    if (rt.unread) return 0;
    char buf[2048], card[sizeof buf];
    int n = weather_write(&rt.app, buf, sizeof buf);
    if (n < 0) return 0;
    /* Most refreshes that fail change nothing: spare the card the same bytes again. */
    FILE *f = fopen(R(STATE_PATH), "rb");
    if (f) {
        size_t have = fread(card, 1, sizeof card, f);
        fclose(f);
        if (have == (size_t)n && !memcmp(card, buf, have)) return 1;
    }
    f = fopen(R(STATE_TEMP), "wb");
    if (!f) return 0;
    int ok = fwrite(buf, 1, (size_t)n, f) == (size_t)n && !fflush(f) && !fsync(fileno(f));
    if (fclose(f)) ok = 0;
    if (ok && !rename(R(STATE_TEMP), R(STATE_PATH))) {
        card_settle(R(STATE_PATH));
        return 1;
    }
    unlink(R(STATE_TEMP));
    return 0;
}

/* Manual Home remains selected across refreshes and restarts. Where the card does not tell, or is not there at all, the
 * Home City stays too: nobody is asked where the owner is. */
static int manual_home_enabled(void) {
    return !access(R(MANUAL_HOME_PATH), F_OK) || errno != ENOENT || access(R(q2_app_path("weather")), F_OK);
}

static int enable_manual_home(void) {
    FILE *f = fopen(R(MANUAL_HOME_PATH), "wb");
    if (!f) return -1;
    int ok = fputc('1', f) != EOF && !fflush(f) && !fsync(fileno(f));
    if (fclose(f)) ok = 0;
    return ok ? 0 : -1;
}

/* Whether the Q2 has a Wi-Fi link now: wlan0's operstate. 1 up, 0 down, -1 unknown (no such
 * file). config.ini's SYSSET WIFI is only the switch's saved setting: Q2 Pod's Smart Wi-Fi turns
 * the radio on and off without writing it (its patch/smart_wifi.c), so it can say 0 while the
 * link is up, and Weather never reads it. */
static int wifi_link(void) {
    char state[16] = "";
    FILE *f = fopen(R("/sys/class/net/wlan0/operstate"), "rb");
    if (!f) return -1;
    if (!fgets(state, sizeof state, f)) state[0] = 0;
    fclose(f);
    return !strncmp(state, "up", 2);
}

/* Every update is tried: a failed request costs a few seconds, and a running card app keeps
 * Smart Wi-Fi's radio on. Wi-Fi is only blamed afterwards, when the link is down. */
static int wifi_state(void *unused) {
    (void)unused;
#ifdef HOST /* the page checks run with no network */
    if (getenv("WEATHER_NO_NET")) return -1;
#endif
    return 1;
}

static int wifi_power(void *unused, int enable) {
    (void)unused;
    (void)enable;
    return -1;
}

/* A failed IP location API must never block saved-city weather requests. */
static int wait_online(void *unused, int timeout_seconds) {
    (void)unused;
    (void)timeout_seconds;
    return stopped ? -1 : 0;
}

static int detect(void *unused, char *name, size_t cap, double *lat, double *lon) {
    (void)unused;
    return weather_geolocate(name, cap, lat, lon);
}

typedef struct {
    double lat;
    double lon;
    int ready;
    WeatherDay days[Q2_FORECAST_DAYS];
} ForecastCache;
static ForecastCache fc;

static int weather_current(void *unused, double lat, double lon, int *temp, int *humidity,
                           int *code, long *updated) {
    (void)unused;
    char dates[Q2_FORECAST_DAYS][11];
    int highs[Q2_FORECAST_DAYS], lows[Q2_FORECAST_DAYS], rain[Q2_FORECAST_DAYS];
    int codes[Q2_FORECAST_DAYS];
    fc.ready = 0;
    int result = weather_request(lat, lon, temp, humidity, code, updated, dates, highs, lows, rain,
                                 codes, Q2_FORECAST_DAYS);
    if (result < 0) return -1;
    if (result > 0) return 0; /* Current conditions succeeded without daily data. */
    for (int i = 0; i < Q2_FORECAST_DAYS; i++) {
        WeatherDay *day = &fc.days[i];
        snprintf(day->date, sizeof day->date, "%s", dates[i]);
        day->high_c = highs[i];
        day->low_c = lows[i];
        day->precipitation_pct = rain[i];
        day->weather_code = codes[i];
    }
    fc.lat = lat;
    fc.lon = lon;
    fc.ready = 1;
    return 0;
}

static int weather_daily(void *unused, double lat, double lon, WeatherDay *days, int count) {
    (void)unused;
    if (!fc.ready || fc.lat != lat || fc.lon != lon || count != Q2_FORECAST_DAYS) return -1;
    memcpy(days, fc.days, sizeof fc.days);
    return 0;
}

static const WeatherBackend backend = { NULL,   wifi_state,      wifi_power,   wait_online,
                                        detect, weather_current, weather_daily };

/* Network calls run outside the Library browser's 15-second request timeout. */
static void *refresh_worker(void *unused) {
    (void)unused;
    for (;;) {
        pthread_mutex_lock(&state_mutex);
        if (rt.unread) {
            load_state();
            rt.error = rt.unread ? WEATHER_CARD : WEATHER_OK;
        }
        WeatherApp snapshot = rt.app;
        int generation = rt.generation;
        pthread_mutex_unlock(&state_mutex);
        int error = weather_refresh(&snapshot, &backend, !manual_home_enabled());
        pthread_mutex_lock(&state_mutex);
        if (generation == rt.generation) {
            rt.app = snapshot;
            rt.error = rt.unread ? WEATHER_CARD : error;
            save_state();
        } else {
            rt.rerun = 1;
        }
        int again = rt.rerun;
        rt.rerun = 0;
        if (!again) rt.pending = 0;
        pthread_mutex_unlock(&state_mutex);
        if (!again) break;
    }
    return NULL;
}

static void refresh(void) {
    pthread_mutex_lock(&state_mutex);
    if (rt.pending) {
        rt.rerun = 1;
        pthread_mutex_unlock(&state_mutex);
        return;
    }
    rt.pending = 1;
    pthread_mutex_unlock(&state_mutex);
    pthread_t thread;
    if (pthread_create(&thread, NULL, refresh_worker, NULL)) {
        pthread_mutex_lock(&state_mutex);
        rt.pending = 0;
        rt.error = WEATHER_FETCH;
        pthread_mutex_unlock(&state_mutex);
    } else {
        pthread_detach(thread);
    }
}

/* Unlike the time of day, this does not jump when Wi-Fi comes on. It counts Standby. */
static time_t uptime(void) {
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return ts.tv_sec;
}

/* City lookup also runs on a worker: field edits never block Q2 Pod. */
static void *search_worker(void *unused) {
    (void)unused;
    for (;;) {
        char query[sizeof rt.search];
        pthread_mutex_lock(&state_mutex);
        snprintf(query, sizeof query, "%s", rt.search);
        pthread_mutex_unlock(&state_mutex);

        WeatherGeoResult matches[WEATHER_GEO_MAX] = { 0 };
        int count = weather_geocode_many(query, matches);
        pthread_mutex_lock(&state_mutex);
        if (!strcmp(query, rt.search)) {
            rt.search_count = count; /* below 0: the lookup failed */
            if (count < 0) rt.search_failed = uptime();
            if (count > 0) memcpy(rt.search_matches, matches, (size_t)count * sizeof matches[0]);
            rt.search_pending = 0;
            pthread_mutex_unlock(&state_mutex);
            return NULL;
        }
        /* The user edited the field in flight. Skip intermediate queries. */
        pthread_mutex_unlock(&state_mutex);
    }
}

static void start_search_once(const char *query) {
    pthread_mutex_lock(&state_mutex);
    if (!strcmp(rt.search, query)) {
        pthread_mutex_unlock(&state_mutex);
        return;
    }
    snprintf(rt.search, sizeof rt.search, "%s", query);
    rt.search_count = 0;
    if (rt.search_pending) {
        pthread_mutex_unlock(&state_mutex);
        return;
    }
    rt.search_pending = 1;
    pthread_mutex_unlock(&state_mutex);
    pthread_t thread;
    if (pthread_create(&thread, NULL, search_worker, NULL)) {
        pthread_mutex_lock(&state_mutex);
        rt.search_pending = 0;
        rt.search[0] = 0; /* submitting the same query again can retry */
        pthread_mutex_unlock(&state_mutex);
    } else {
        pthread_detach(thread);
    }
}

/* ---- Pages ----------------------------------------------------------------------------------
 * Every page is rows that Q2 Pod draws itself (its patch/addon.c), so Weather takes the
 * firmware's theme, accent, Light Mode, fonts, wheel and touch as they are. A row's cover is a
 * condition tile from .utilities/weather/icons (art.c), shown when the firmware lists "art". */

#define DOT " \xc2\xb7 " /* " · ", as Q2 Pod's own apps separate a subtitle's parts */
#define DEG "\xc2\xb0"

static int load_units(void) {
    FILE *f = fopen(R(UNITS_PATH), "rb");
    if (!f) return 0;
    int unit = fgetc(f) == '1';
    fclose(f);
    return unit;
}

/* What only the menu thread uses, and reads once. While the card is out for a moment, as after Standby, or the Weather
 * app's unit is still to be copied: again with each page. */
static void load_once(void) {
    rt.card_out = access(R(q2_app_path("weather/.migrated")), F_OK) != 0;
    q2l_init_menu(getenv("Q2_LANG_DATA") ? getenv("Q2_LANG_DATA") : "/mnt/data", q2_app_path("lang"));
    rt.units_f = load_units();
}

static int save_units(int unit) {
    FILE *f = fopen(R(UNITS_TEMP), "wb");
    if (!f) return 0;
    int ok = fputc(unit ? '1' : '0', f) != EOF && !fflush(f) && !fsync(fileno(f));
    if (fclose(f)) ok = 0;
    if (ok && !rename(R(UNITS_TEMP), R(UNITS_PATH))) {
        card_settle(R(UNITS_PATH));
        return 1;
    }
    unlink(R(UNITS_TEMP));
    return 0;
}

static int has_cap(const char *word) {
    char caps[1024] = " ", want[40];
    FILE *f = fopen(R(CAPS_PATH), "rb");
    size_t n = f ? fread(caps + 1, 1, sizeof caps - 3, f) : 0;
    if (f) fclose(f);
    caps[n + 1] = ' ';
    caps[n + 2] = 0;
    for (char *c = caps; *c; ++c)
        if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
    snprintf(want, sizeof want, " %s ", word);
    return strstr(caps, want) != NULL;
}

static void degrees(char *out, size_t cap, int celsius) {
    int value = rt.units_f ? (celsius * 9 + (celsius >= 0 ? 2 : -2)) / 5 + 32 : celsius;
    snprintf(out, cap, "%d" DEG, value);
}

/* A cover for the row (uri, context) when the firmware draws covers. The context carries the
 * condition code, so a new condition is a new file rather than one rewritten under the page. */
static void cover(const char *uri, char *context, size_t cap, const char *what, int code) {
    snprintf(context, cap, "%s %d", what, code);
    if (rt.art) {
#ifdef WEATHER_INTEGRATED
        char key[128];
        snprintf(key, sizeof key, "wx-%s", uri);
        weather_art_row(key, context, code);
#else
        weather_art_row(uri, context, code);
#endif
    }
}

/* Whether t is on the player's own calendar day. */
static int is_today(time_t t) {
    time_t now = time(NULL);
    struct tm then, today;
    return localtime_r(&t, &then) && localtime_r(&now, &today) && then.tm_yday == today.tm_yday &&
           then.tm_year == today.tm_year;
}

/* Whether a date is past at t for a clock this many seconds from UTC. The place's own is not saved. */
#define LAST_ZONE (-12 * 3600)
static int day_over(const char *date, time_t t, long offset) {
    char last[11];
    struct tm tm;
    t += offset;
    return gmtime_r(&t, &tm) && strftime(last, sizeof last, "%Y-%m-%d", &tm) &&
           strcmp(date, last) < 0;
}

static const char *day_name(int index, int fresh, const char *date, char *out, size_t cap) {
    struct tm tm = { 0 };
    if (fresh && index == 0) return q2l_text("Today");
    if (fresh && index == 1) return q2l_text("Tomorrow");
    if (sscanf(date, "%d-%d-%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday) != 3) return date;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    tm.tm_hour = 12;
    if (mktime(&tm) == (time_t)-1) return date;
    static const char *const days[] = { "day:Sunday", "day:Monday", "day:Tuesday", "day:Wednesday", "day:Thursday",
                                        "day:Friday", "day:Saturday" };
    const char *said = q2l_text(days[tm.tm_wday]);
    if (said != days[tm.tm_wday]) {
        snprintf(out, cap, "%s %d", said, tm.tm_mday);
        return out;
    }
    strftime(out, cap, "%A %e", &tm);
    for (char *c = out; (c = strstr(c, "  "));) memmove(c, c + 1, strlen(c));
    return out;
}

static void updated_text(char *out, size_t cap, long at) {
    time_t t = (time_t)at;
    struct tm local;
    if (at <= 0 || !localtime_r(&t, &local)) {
        snprintf(out, cap, "%s", q2l_text("Not yet"));
        return;
    }
    static const char *const months[] = { "mon:Jan", "mon:Feb", "mon:Mar", "mon:Apr", "mon:May", "mon:Jun",
                                          "mon:Jul", "mon:Aug", "mon:Sep", "mon:Oct", "mon:Nov", "mon:Dec" };
    const char *month = q2l_text(months[local.tm_mon]);
    if (is_today(t))
        snprintf(out, cap, "%s, %02d:%02d", q2l_text("Today"), local.tm_hour, local.tm_min);
    else if (month != months[local.tm_mon]) {
        char date[64];
        snprintf(date, sizeof date, q2l_format("%d %s"), local.tm_mday, month);
        snprintf(out, cap, "%s, %02d:%02d", date, local.tm_hour, local.tm_min);
    } else
        strftime(out, cap, "%b %e, %H:%M", &local);
}

static void snapshot(WeatherApp *app, int *pending, int *error) {
    pthread_mutex_lock(&state_mutex);
    *app = rt.app;
    *pending = rt.pending;
    *error = rt.error;
    pthread_mutex_unlock(&state_mutex);
}

/* Why a location has no weather: Wi-Fi off, no answer yet, or no answer at all. */
static const char *why_none(int pending, int error) {
    if (pending) return q2l_text("Updating\xe2\x80\xa6");
    if (error && !wifi_link()) return q2l_text("Turn on Wi-Fi to get the weather");
    if (error) return q2l_text("Couldn't reach the weather service");
    return q2l_text("No weather yet");
}

/* The first level: a row for each place, Settings last. A first Search row is the title bar's
 * magnifying glass (Q2 Pod's search=, here "City name"): it finds the Saved City. */
static void page_menu(Reply *r) {
    WeatherApp app;
    int pending, error;
    snapshot(&app, &pending, &error);
    char sub[320], temp[16], ctx[32];
#ifdef WEATHER_INTEGRATED
    /* Use the native field on nested card pages rather than taking over the title bar. */
    row(r, "list", "cities", q2l_text("Find a City"), "", "1");
#else
    row(r, "search", "", q2l_text("Find a City"), "", "");
#endif
    for (int i = 0; i < Q2_WEATHER_SLOTS; i++) {
        WeatherLocation *l = &app.locations[i];
        const char *where = i ? q2l_text("Saved City") : manual_home_enabled() ? q2l_text("Home City") : q2l_text("My Location");
        if (!l->used) {
            if (error == WEATHER_CARD)
                info(r, where, q2l_text("Not Loaded"));
            else if (i)
                row(r, "list", "cities", q2l_text("Add a City"), q2l_text("Search for a place by name"), "1");
            else
                row(r, "list", "cities", q2l_text("My Location"),
                    pending ? q2l_text("Finding where you are\xe2\x80\xa6") : q2l_text("Choose your Home City"), "0");
            continue;
        }
        if (l->valid) {
            degrees(temp, sizeof temp, l->temperature_c);
            snprintf(sub, sizeof sub, "%s" DOT "%s %s", where, temp,
                     q2l_text(weather_condition(l->weather_code)));
            cover("location", ctx, sizeof ctx, i ? "1" : "0", l->weather_code);
        } else {
            snprintf(sub, sizeof sub, "%s" DOT "%s", where, why_none(pending, error));
            snprintf(ctx, sizeof ctx, "%d", i);
        }
        row(r, "list", "location", l->name, sub, ctx);
    }
    row(r, "list", "settings", q2l_text("Settings"), "", "");
    if (pending) snprintf(r->message, sizeof r->message, "refresh");
#ifdef WEATHER_INTEGRATED
    /* Avoid live replacement of the first nested list while opening it. */
    r->message[0] = 0;
    row(r, "action", "refresh", q2l_text("Update Now"), pending ? q2l_text("Updating\xe2\x80\xa6") : q2l_text("Refresh forecasts"), "");
#endif
}

/* A place: now, then a row a day. */
static void page_location(Reply *r, const char *arg) {
    WeatherApp app;
    int pending, error, slot = atoi(arg) == 1;
    snapshot(&app, &pending, &error);
    WeatherLocation *l = &app.locations[slot];
    char title[192], sub[320], hi[16], lo[16], name[96], ctx[64];
    if (pending) snprintf(r->message, sizeof r->message, "refresh");
    if (!l->used) {
        info(r, slot ? q2l_text("No Saved City") : q2l_text("Where you are isn't known"),
             slot ? q2l_text("Add one from Weather's first page") : q2l_text("Choose your Home City in Settings"));
        return;
    }
    if (l->valid) {
        degrees(hi, sizeof hi, l->temperature_c);
        snprintf(title, sizeof title, "%s %s", hi, q2l_text(weather_condition(l->weather_code)));
        /* Not beside a later day's reading: an update can come without a week. */
        if (l->forecast_valid && !day_over(l->days[0].date, l->updated_at, LAST_ZONE)) {
            degrees(hi, sizeof hi, l->days[0].high_c);
            degrees(lo, sizeof lo, l->days[0].low_c);
            snprintf(sub, sizeof sub, q2l_format("H %s  L %s" DOT "Humidity %d%%"), hi, lo, l->humidity);
        } else
            snprintf(sub, sizeof sub, q2l_format("Humidity %d%%"), l->humidity);
        cover("now", ctx, sizeof ctx, slot ? "1" : "0", l->weather_code);
        row(r, "info", "now", title, sub, ctx);
    } else
        info(r, l->name, why_none(pending, error));
    if (l->forecast_valid) {
        /* No clock is more than 90 minutes behind the sun: by then the place's day has ended. Not for a
         * week whose first day had ended when it came: MET Norway's days are UTC's. */
        const char *first = l->days[0].date;
        long sun = (long)(l->longitude * 240) - 90 * 60;
        int fresh = is_today(l->updated_at) && !day_over(first, time(NULL), LAST_ZONE) &&
                    (!day_over(first, time(NULL), sun) || day_over(first, l->updated_at, sun));
        for (int i = 0; i < Q2_FORECAST_DAYS; i++) {
            WeatherDay *d = &l->days[i];
            char what[32];
            degrees(hi, sizeof hi, d->high_c);
            degrees(lo, sizeof lo, d->low_c);
            if (d->precipitation_pct >= 0)
                snprintf(sub, sizeof sub, q2l_format("%s" DOT "%s / %s" DOT "Rain %d%%"),
                         q2l_text(weather_condition(d->weather_code)), hi, lo, d->precipitation_pct);
            else
                snprintf(sub, sizeof sub, "%s" DOT "%s / %s", q2l_text(weather_condition(d->weather_code)),
                         hi, lo);
            snprintf(what, sizeof what, "%d %d", slot, i);
            cover("day", ctx, sizeof ctx, what, d->weather_code);
            row(r, "info", "day", day_name(i, fresh, d->date, name, sizeof name), sub, ctx);
        }
    }
    if (l->valid) {
        updated_text(sub, sizeof sub, l->updated_at);
        row(r, "action", "refresh", pending ? q2l_text("Updating\xe2\x80\xa6") : q2l_text("Updated"), sub, "");
    }
}

/* Search results as rows that save the place to slot. */
static void result_rows(Reply *r, int slot, const char *query) {
    WeatherGeoResult matches[WEATHER_GEO_MAX];
    int pending, count;
    char said[sizeof rt.search];
    pthread_mutex_lock(&state_mutex);
    pending = rt.search_pending;
    count = rt.search_count;
    snprintf(said, sizeof said, "%s", rt.search);
    if (count > 0) memcpy(matches, rt.search_matches, (size_t)count * sizeof matches[0]);
    /* Forget a failed lookup once it is shown, so the same text can be tried again. Not sooner:
     * Q2 Pod asks for a searching page every 2 seconds, and offline that would never end. */
    if (count < 0 && (!query || !strcmp(query, said))) rt.search[0] = 0;
    pthread_mutex_unlock(&state_mutex);
    if (!said[0] || (query && strcmp(query, said))) return;
    if (pending) {
        info(r, q2l_text("Searching\xe2\x80\xa6"), "");
        snprintf(r->message, sizeof r->message, "refresh");
        return;
    }
    if (count <= 0) {
        info(r, count < 0 ? q2l_text("Couldn't search") : q2l_text("No place has that name"),
             !wifi_link() ? q2l_text("Turn on Wi-Fi to search") : count < 0 ? q2l_text("Try again") : q2l_text("Check the spelling"));
        return;
    }
    for (int i = 0; i < count; ++i) {
        char ctx[96], where[160];
        snprintf(ctx, sizeof ctx, "%d %.6f %.6f", slot, matches[i].latitude, matches[i].longitude);
        snprintf(where, sizeof where, "%s%s%s", matches[i].region,
                 matches[i].region[0] && matches[i].country[0] ? ", " : "", matches[i].country);
        row(r, "action", "savecity", matches[i].name, where, ctx);
    }
}

/* Choosing a place for slot 0 (Home City) or 1 (Saved City): a field row whose text Q2 Pod sends
 * back to this level ("cities <slot> <text>"), then the matches under it. */
static void page_cities(Reply *r, const char *slot_arg, const char *query) {
    int slot = atoi(slot_arg) == 1;
    char box[sizeof rt.search];
    if (query && *query) start_search_once(query);
    pthread_mutex_lock(&state_mutex);
    snprintf(box, sizeof box, "%s", rt.search);
    pthread_mutex_unlock(&state_mutex);
    row(r, "field", "cities", q2l_text("City name:"), box[0] ? box : q2l_text("Type a place to search for"),
        slot ? "1" : "0");
    result_rows(r, slot, NULL);
}

static void page_settings(Reply *r) {
    WeatherApp app;
    int pending, error;
    snapshot(&app, &pending, &error);
    int manual = manual_home_enabled();
    char sub[160];
    row(r, "action", "units", q2l_text("Temperature"), rt.units_f ? q2l_text("Fahrenheit") : q2l_text("Celsius"), "");
    row(r, "list", "cities", q2l_text("Home City"),
        manual && app.locations[0].used ? app.locations[0].name
            : manual && error == WEATHER_CARD ? q2l_text("Not Loaded") : q2l_text("Automatic, from your Wi-Fi"),
        "0");
    if (manual)
        row(r, "action", "autohome", q2l_text("Find My Location Automatically"),
            q2l_text("By your internet address, not GPS"), "");
    row(r, "list", "cities", q2l_text("Saved City"),
        app.locations[1].used ? app.locations[1].name : error == WEATHER_CARD ? q2l_text("Not Loaded") : q2l_text("None"), "1");
    if (app.locations[1].used) row(r, "action", "clear", q2l_text("Remove Saved City"), "", "");
    long last = app.locations[0].updated_at > app.locations[1].updated_at
                    ? app.locations[0].updated_at
                    : app.locations[1].updated_at;
    updated_text(sub, sizeof sub, last);
    row(r, "action", "refresh", pending ? q2l_text("Updating\xe2\x80\xa6") : q2l_text("Update Now"), sub, "");
    if (error == WEATHER_CARD)
        info(r, q2l_text("Cities not loaded"), q2l_text("Check the SD card"));
    else if (error && !pending && !wifi_link())
        info(r, q2l_text("Wi-Fi is off"), last > 0 ? q2l_text("Showing the last forecast") : q2l_text("Turn on Wi-Fi to get the weather"));
    else if (error && !pending)
        info(r, q2l_text("Last update failed"), q2_app_path("weather/weather.log") + sizeof Q2_CARD_ROOT); /* without "/mnt/mmc/" */
    info(r, q2l_text("Forecasts"), "Open-Meteo" DOT "MET Norway, CC BY 4.0");
    info(r, q2l_text("Places"), "Open-Meteo" DOT "OpenStreetMap, ODbL");
    /* asked again every 2 s, so a choice's subtitle and an update show at once */
    snprintf(r->message, sizeof r->message, "refresh");
}

static void save_city(Reply *r, const char *arg) {
    double lat, lon;
    int slot = 1, found = 0;
    char city[Q2_WEATHER_NAME] = { 0 };
    pthread_mutex_lock(&state_mutex);
    int fields = sscanf(arg, "%d %lf %lf", &slot, &lat, &lon);
    if (fields == 3 && (slot == 0 || slot == 1) && !rt.search_pending) {
        for (int i = 0; i < rt.search_count; ++i) {
            WeatherGeoResult *item = &rt.search_matches[i];
            if (fabs(lat - item->latitude) < 0.000001 && fabs(lon - item->longitude) < 0.000001) {
                snprintf(city, sizeof city, "%.63s", item->name);
                found = 1;
                break;
            }
        }
    }
    pthread_mutex_unlock(&state_mutex);
    if (!found) {
        snprintf(r->message, sizeof r->message, "%s", q2l_text("Search again: the results changed"));
        return;
    }
    pthread_mutex_lock(&state_mutex);
    WeatherLocation before = rt.app.locations[slot];
    int by_hand = manual_home_enabled();
    int good = !(slot == 0 && enable_manual_home()) &&
               weather_set_location(&rt.app, slot, city, lat, lon) == WEATHER_OK && save_state();
    if (good) {
        rt.generation++;
    } else {
        rt.app.locations[slot] = before;
        /* Its existence is the setting, so a half-written mark has to go too. */
        if (slot == 0 && !by_hand) unlink(R(MANUAL_HOME_PATH));
    }
    pthread_mutex_unlock(&state_mutex);
    if (good) {
        refresh();
        snprintf(r->message, sizeof r->message, q2l_format("%.60s is your %s"), city,
                 slot ? q2l_text("Saved City") : q2l_text("Home City"));
    } else
        snprintf(r->message, sizeof r->message, "%s", q2l_text("Couldn't save that place"));
}

/* The first page asked for again (it's reopened, or its 2 s refresh while updating): a new update
 * when the last one failed or is over 15 minutes old, at most once a minute. One from ahead of the
 * clock is old too: the clock was set back since, and its age is not known. */
static time_t last_try;
static void reopen_refresh(void) {
    time_t now = time(NULL);
    pthread_mutex_lock(&state_mutex);
    long newest = rt.app.locations[0].updated_at > rt.app.locations[1].updated_at
                      ? rt.app.locations[0].updated_at
                      : rt.app.locations[1].updated_at;
    int stale = rt.error || (rt.app.locations[1].used && !rt.app.locations[1].valid) ||
                newest > now || now - newest > 15 * 60;
    int go = !rt.pending && stale && uptime() - last_try >= 60;
    pthread_mutex_unlock(&state_mutex);
    if (go) {
        last_try = uptime();
        refresh();
    }
}

static void handle(char **args, int count, Reply *r) {
    const char *op = count > 1 ? args[1] : "";
    const char *arg = count > 2 ? args[2] : "";
    snprintf(r->status, sizeof r->status, "ok");
    if (rt.card_out && strcmp(op, "units")) load_once(); /* that press changes the unit that a page has shown */
    rt.art = has_cap("art");
#ifdef WEATHER_INTEGRATED
    /* Nested card artwork is disabled pending physical firmware validation. */
    rt.art = 0;
#endif
    /* An open page asks every 2 seconds: a failure this old was left unseen, so do not show it now. */
    pthread_mutex_lock(&state_mutex);
    if (rt.search_count < 0 && uptime() - rt.search_failed >= 10) rt.search[0] = 0;
    pthread_mutex_unlock(&state_mutex);
    if (!strcmp(op, "menu")) {
        reopen_refresh();
        page_menu(r);
    } else if (!strcmp(op, "location"))
        page_location(r, arg);
    else if (!strcmp(op, "settings"))
        page_settings(r);
    else if (!strcmp(op, "cities"))
        page_cities(r, arg, count > 3 ? args[3] : NULL);
    else if (!strcmp(op, "search")) { /* the title bar's glass: a Saved City */
        start_search_once(arg);
        result_rows(r, 1, arg);
    } else if (!strcmp(op, "savecity"))
        save_city(r, arg);
    else if (!strcmp(op, "clear")) {
        pthread_mutex_lock(&state_mutex);
        WeatherLocation before = rt.app.locations[1];
        memset(&rt.app.locations[1], 0, sizeof rt.app.locations[1]);
        int good = save_state();
        if (good) rt.generation++;
        else rt.app.locations[1] = before;
        pthread_mutex_unlock(&state_mutex);
        snprintf(r->message, sizeof r->message, "%s",
                 good ? q2l_text("Saved City removed") : q2l_text("Couldn't remove the Saved City"));
    } else if (!strcmp(op, "autohome")) {
        unlink(R(MANUAL_HOME_PATH));
        if (manual_home_enabled()) { /* it could not be removed, or it is on a card that is out */
            snprintf(r->message, sizeof r->message, "%s", q2l_text("Couldn't change the Home City"));
        } else {
            card_settle(R(MANUAL_HOME_PATH)); /* until then, a power cut brings it back */
            refresh();
            snprintf(r->message, sizeof r->message, "%s", q2l_text("Finding your location"));
        }
    } else if (!strcmp(op, "units")) {
        /* The menu thread owns the preference. Publish it only after the rename. */
        int next = !rt.units_f;
        if (save_units(next))
            rt.units_f = next;
        else
            snprintf(r->message, sizeof r->message, "%s", q2l_text("Couldn't save temperature units"));
    } else if (!strcmp(op, "refresh")) {
        refresh();
    } else
        snprintf(r->status, sizeof r->status, "unsupported");
}

static int send_all(int fd, const char *data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, data + sent, len - sent);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static void answer_request(int socket_fd, const char *input) {
    char request[WIRE_MAX + 1], header[1024], msg[800];
    Reply reply = { 0 };
    struct timeval timeout = { 5, 0 };
    setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    snprintf(request, sizeof request, "%s", input);
    char *fields[12] = { 0 };
    int fields_count = 0;
    if (!strncmp(request, "Q2SPOT/1\n", 9)) {
        char *line = request + 9;
        line[strcspn(line, "\n")] = 0;
        char *cursor = line;
        while (fields_count < 12 && cursor) { fields[fields_count++] = strsep(&cursor, "\t"); }
        for (int i = 0; i < fields_count; i++) {
            if (unescape(fields[i])) fields_count = 0;
        }
    }
    if (fields_count >= 2) {
#ifdef WEATHER_INTEGRATED
        if (!strcmp(fields[1], "weather")) fields[1] = "menu";
        else if (!strncmp(fields[1], "wx-", 3)) fields[1] += 3;
#endif
        handle(fields, fields_count, &reply);
    }
    else
        snprintf(reply.status, sizeof reply.status, "bad");
    if (escape(msg, sizeof msg, reply.message) < 0) msg[0] = 0;
    const char *id = fields_count ? fields[0] : "0";
    int hn = snprintf(header, sizeof header, "Q2SPOT/1\n%.20s\t%s\t%s\t\n", id, reply.status, msg);
    if (hn > 0 && hn < (int)sizeof header) {
        if (!send_all(socket_fd, header, (size_t)hn) && reply.used)
            (void)send_all(socket_fd, reply.rows, reply.used);
    }
}

static void answer(int fd) {
    char request[WIRE_MAX + 1]; size_t n = 0; ssize_t got;
    struct timeval timeout = { .tv_sec = 2 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    while (n < WIRE_MAX && (got = read(fd, request+n, WIRE_MAX-n)) > 0) n += (size_t)got;
    request[n] = 0; answer_request(fd, request); close(fd);
}
/* Initialize libcurl before starting any network workers (older Q2 libcurl). */
extern int curl_global_init(long flags);
int main(void) {
    signal(SIGINT, stop_server);
    signal(SIGTERM, stop_server);
    signal(SIGPIPE, SIG_IGN);
    weather_init(&rt.app);
    load_state();
    if (rt.unread) rt.error = WEATHER_CARD;
    load_once(); /* after load_state(), which copies the Weather app's unit */
    weather_art_init();
    if (curl_global_init(3L) != 0) {
        weather_log("Service", "curl_global_init failed");
        return 1;
    }
    weather_log("Service", "Weather worker started");
    struct sockaddr_un addr = { 0 };
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", R(SOCKET_PATH));
    unlink(R(SOCKET_PATH));
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof addr) || listen(fd, 4)) {
        if (fd >= 0) close(fd);
        return 1;
    }
    /* Weather's row is in Library's Apps, which opens at once rather than waiting for Smart
     * Wi-Fi's link, so the first update may find no network: a failed one is tried again a few
     * times, 10 s apart, while the page is open. */
    refresh();
    time_t last = uptime(), tried = last;
    last_try = last;
    int retries = 0;
    while (!stopped && uptime() - last < 600) {
        pthread_mutex_lock(&state_mutex);
        int again = !rt.pending && rt.error && retries < 3 && uptime() - tried >= 10;
        pthread_mutex_unlock(&state_mutex);
        if (again) {
            ++retries;
            tried = last_try = uptime();
            refresh();
        }
        struct pollfd p = { fd, POLLIN, 0 };
        if (poll(&p, 1, 1000) > 0) {
            int accepted = accept(fd, NULL, NULL);
            if (accepted >= 0) {
                answer(accepted);
                last = uptime();
            }
        }
    }
    close(fd);
    unlink(R(SOCKET_PATH));
    weather_art_cleanup();
    return 0;
}

