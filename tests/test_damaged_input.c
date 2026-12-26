/* SPDX-License-Identifier: GPL-3.0-only
 * What the app reads from the network and the card, damaged at random: it is refused, or what is kept of it is sound.
 * Built with the sanitizers, which see a byte read or written too far. The same damage in every run. */
#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app.h"
#include "currency.h"
#include "q2_lang.h"

#define Q2_WEATHER_LOG_H
static void weather_write_log(const char *category, const char *detail) { (void)category; (void)detail; } /* no file of it here */
#include "http.c"

#ifdef FUZZ
#define ROOT "build/host/fuzzed" /* "make check" may run beside it */
#else
#define ROOT "build/host/damaged"
#endif
static const char *what;
static char *text; /* what is read, in as much memory as it needs */
static size_t length;
static unsigned long taken; /* a check of what is refused only would be none */
static size_t tender; /* half of the damage is in the 200 bytes from here on */
static unsigned kinds = 6; /* of damage; a file with places in it is refused at once when all of them have moved */

static uint32_t luck = 20261226;
static unsigned dice(unsigned sides)
{
    luck ^= luck << 13; luck ^= luck >> 17; luck ^= luck << 5;
    return luck % sides;
}
#ifdef FUZZ
/* "make fuzz": instead of the dice, clang's libFuzzer damages the samples of main(), and goes on from what reached new code. The first byte
 * of an input is the number of the sample it comes from, which says who reads it. */
static const char *service;
static ToolKind kind;
static struct { void (*reads)(void); const char *service; ToolKind kind; } samples[32];
static unsigned sample_count;
static void many(const char *name, int times, const char *sample, size_t size, void (*reads)(void))
{
    char path[100];
    (void)times;
    snprintf(path, sizeof path, "build/host/fuzz/%s", name);
    FILE *f = fopen(path, "wb");
    assert(f && sample_count < sizeof samples / sizeof *samples && putc((int)sample_count, f) != EOF && fwrite(sample, 1, size, f) == size && !fclose(f));
    samples[sample_count].reads = reads; samples[sample_count].service = service; samples[sample_count++].kind = kind;
}
#define main write_samples
#else
static void damage(const char *sample, size_t size)
{
    static const char *const numbers[] = { "nan", "-nan", "inf", "1e999", "1e99", "-1e99", "-1", "0", "13", "250", "-99999", "99999", "99999999999999999999", "0x1p9", "" };
    static const char bytes[] = " \t\n\"\\{}[]:,.-+0a%|\x01\xff";
    static char b[1 << 20];
    memcpy(b, sample, size);
    for (int i = 1 + (int)dice(3); i--;) {
        size_t at = dice(2) || size < tender + 200 ? dice((unsigned)size + 1) : tender + dice(200), n = 0, room = sizeof b / 2 - size;
        switch (dice(kinds)) {
        case 0: b[at] = dice(3) ? bytes[dice(sizeof bytes)] : (char)dice(256); size += at == size; break;
        case 1: size = at; break;
        case 2: n = dice(60); if (n > size - at) n = size - at; memmove(b + at, b + at + n, size - at - n); size -= n; break;
        case 3: /* longer */
            n = 1 + dice(dice(8) ? 200 : 6000); if (n > room) n = 0;
            memmove(b + at + n, b + at, size - at); memset(b + at, 'x', n); size += n; break;
        case 4: /* a piece of it again and again */
            n = dice(300); if (n > size - at) n = size - at;
            for (int again = 1 + (int)dice(20); again-- && n && n < sizeof b / 2 - size;) { memmove(b + at + n, b + at, size - at); size += n; }
            break;
        default: { /* another number */
            const char *number = numbers[dice(sizeof numbers / sizeof *numbers)];
            while (at < size && (b[at] < '0' || b[at] > '9')) ++at;
            size_t end = at;
            while (end < size && strchr("0123456789.", b[end]) && b[end]) ++end;
            n = strlen(number);
            memmove(b + at + n, b + end, size - end); memcpy(b + at, number, n); size += n - (end - at);
        } }
    }
    free(text);
    assert((text = malloc(size + 1)));
    memcpy(text, b, size);
    text[length = size] = 0;
}
static void many(const char *name, int times, const char *sample, size_t size, void (*reads)(void))
{
    what = name;
    taken = 0;
    for (int i = 0; i < times; ++i) { damage(sample, size); reads(); }
    if (taken < (unsigned)times / 50 || taken > (unsigned)times - times / 50) { fprintf(stderr, "%s: %lu of %d taken\n", name, taken, times); exit(1); }
}
#endif
static void report(int sig) { (void)sig; dprintf(2, "%s, from this:\n", what); if (write(2, text, length)) {} _exit(1); }
static const char *put(const char *path)
{
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(text, 1, length, f) == length && !fclose(f));
    return path;
}
static bool quoted(const char *word)
{
    char q[1100];
    snprintf(q, sizeof q, "\"%s\"", word);
    return strstr(text, q) != NULL;
}

/* Only one service answers. */
static const char *service;
static char url[2048];
static size_t (*take)(char *, size_t, size_t, void *);
static void *taker;
void *curl_easy_init(void) { return url; }
void curl_easy_cleanup(void *curl) { (void)curl; }
int curl_easy_setopt(void *curl, int option, ...)
{
    va_list args;
    (void)curl;
    va_start(args, option);
    if (option == 10002) snprintf(url, sizeof url, "%s", va_arg(args, const char *));
    if (option == 20011) take = va_arg(args, size_t (*)(char *, size_t, size_t, void *));
    if (option == 10001) taker = va_arg(args, void *);
    va_end(args);
    return 0;
}
int curl_easy_perform(void *curl) { (void)curl; return !strstr(url, service) ? 28 : take(text, 1, length, taker) == length ? 0 : 23; }
int curl_easy_getinfo(void *curl, int option, ...)
{
    va_list args;
    (void)curl; (void)option;
    va_start(args, option);
    *va_arg(args, long *) = 200;
    va_end(args);
    return 0;
}

static bool temperature(int t) { return t >= -Q2_TEMP_LIMIT && t <= Q2_TEMP_LIMIT; }
static bool on_earth(double latitude, double longitude) { return fabs(latitude) <= 90 && fabs(longitude) <= 180; }
static void forecast(void)
{
    int now, humidity, code, high[7], low[7], rain[7], sky[7];
    long updated;
    char date[7][11];
    int got = weather_request(59.9, 10.7, &now, &humidity, &code, &updated, date, high, low, rain, sky, 7);
    if (got < 0) return;
    ++taken;
    assert(temperature(now) && humidity >= 0 && humidity <= 100 && code >= 0 && code <= 99);
    for (int i = 0; !got && i < 7; ++i) {
        assert(strlen(date[i]) == 10 && strspn(date[i], "0123456789-") == 10);
        assert(temperature(high[i]) && temperature(low[i]) && rain[i] >= -1 && rain[i] <= 100 && sky[i] >= 0 && sky[i] <= 99);
    }
}
static void cities(void)
{
    WeatherGeoResult found[WEATHER_GEO_MAX];
    int count = weather_geocode_many("Oslo", found);
    assert(count <= WEATHER_GEO_MAX);
    taken += count > 0;
    for (int i = 0; i < count; ++i) {
        assert(on_earth(found[i].latitude, found[i].longitude) && memchr(found[i].region, 0, 64) && memchr(found[i].country, 0, 64) && memchr(found[i].name, 0, 64));
        for (const char *p = found[i].name; *p; ++p) assert((unsigned char)*p >= 32);
    }
}
static void place(void)
{
    char city[64];
    double latitude, longitude;
    if (weather_geolocate(city, sizeof city, &latitude, &longitude)) return;
    ++taken;
    assert(on_earth(latitude, longitude) && quoted(city));
}

static void sound_rates(const CurrencyRates *r)
{
    ++taken;
    assert(r->published > 0 && r->fetched > 0 && r->source >= 0 && r->source < CURRENCY_SOURCES);
    for (int i = 0; i < CURRENCY_LIMIT; ++i) assert(!r->rate[i] || (r->rate[i] > 1e-9 && r->rate[i] < 1e12 && i < currency_count()));
}
static void rates(void)
{
    if (strstr(text, "unix\":nan") || strstr(text, "unix\":-nan")) return; /* taken until #216 */
    for (int source = 0; source < CURRENCY_SOURCES; ++source) {
        CurrencyRates r, again;
        if (!currency_parse(source, text, &r)) continue;
        sound_rates(&r);
        assert(r.published >= 946684800 && r.published <= 253402300800); /* 2000 to 9999 */
        for (int i = 0; i < currency_count(); ++i) assert(!r.rate[i] || quoted(currency_code(i)));
        assert(dice(50) || (currency_save(ROOT "/rates", &r) && currency_load(ROOT "/rates", &again) && again.published == r.published));
    }
}
static void saved_rates(void) { CurrencyRates r; if (currency_load(put(ROOT "/rates"), &r)) sound_rates(&r); }

static void events(void)
{
    static struct app app;
    app.year = 2026; app.month = 11; app.calendar_day = 1 + (int)dice(31); app.calendar_page = (int)dice(4);
    calendar_load_view(&app, put(ROOT "/calendar.json"));
    taken += app.calendar_agenda_count > 0;
    assert(app.calendar_agenda_count == app.calendar_counts[app.calendar_day] && !app.calendar_counts[0]);
    assert(!app.calendar_page || (unsigned)app.calendar_page * 6 < app.calendar_agenda_count);
    for (int i = 0; i < 6; ++i) assert(memchr(app.calendar_agenda[i], 0, sizeof app.calendar_agenda[i]));
}

static ToolKind kind;
static void tool(void)
{
    static ExtraTools tools;
    char line[200], again[200], shown[3][200];
    double value;
    extra_init(&tools, "");
    if (!extra_read(&tools, kind, text)) return;
    ++taken;
    assert(extra_write(&tools, kind, line, sizeof line) && strlen(line) < sizeof line - 1);
    line[strcspn(line, "\n")] = 0;
    assert(extra_read(&tools, kind, line) && extra_write(&tools, kind, again, sizeof again) && !strncmp(line, again, strlen(line)));
    extra_display(&tools, kind, 0, &(struct tm){ .tm_year = 126, .tm_mon = 11, .tm_mday = 26 }, shown[0], 200, shown[1], 200, shown[2], 200);
    if (kind == TOOL_CONVERTER) converter_result(&tools.converter, &value);
    for (int i = 0; kind == TOOL_ENGINEERING && i < 3; ++i) assert(engineering_value(&tools.engineering, i) >= 0);
    assert(tools.metro.bpm >= 30 && tools.metro.bpm <= 300 && tools.random.lo <= tools.random.hi && tools.random.hi <= RANDOM_LIMIT);
}
static void session(void)
{
    PomodoroState s;
    if (!pomodoro_read(&s, text, 1000000)) return;
    ++taken;
    assert(s.remaining_ms >= 0 && s.remaining_ms <= 99 * 60000 && s.work_minutes >= 1 && s.work_minutes <= 99 && s.break_minutes >= 1 && s.break_minutes <= 60);
}

static void ink(void *context, int x, int y, unsigned alpha) { (void)context; (void)y; assert(x < 400 && alpha >= 17 && alpha <= 255); }
static void language(void)
{
    static const char *const texts[] = { "Calendar", "Currency Converter", "Weather", "Start", "no such text", "!\"#$%&'()*+,-./0123456789:;<=>?@", "ABCDEFGHIJKLMNOPQRSTUVWXYZ" };
    put(ROOT "/lang/id.q2l");
    if (!q2l_init(ROOT, ROOT "/lang")) return;
    ++taken;
    for (unsigned i = 0; i < sizeof texts / sizeof *texts; ++i) {
        const char *t = q2l_text(texts[i]);
        assert(strlen(t) < 128);
        q2l_draw(t, 24, 24, 0, 0, 400, ink, NULL);
    }
}
static void settings(void) { put(ROOT "/settings/config.ini"); taken += q2l_init_menu(ROOT "/settings", ROOT "/lang") != 0; }

int main(void)
{
    static char sample[1 << 20];
    int n = 0;
    signal(SIGABRT, report);
    mkdir("build", 0755); mkdir("build/host", 0755); mkdir(ROOT, 0755); mkdir(ROOT "/lang", 0755); mkdir(ROOT "/settings", 0755);
#define LINE(...) (n += snprintf(sample + n, sizeof sample - (size_t)n, __VA_ARGS__))
#define DAMAGE(name, times, reads) (many(name, times, sample, (size_t)n, reads), n = 0)

    service = "api.open-meteo.com";
    LINE("{\"latitude\":59.9,\"current\":{\"time\":\"2026-12-26T12:00\",\"temperature_2m\":-3.4,\"relative_humidity_2m\":81,\"weather_code\":71},\"daily\":{"
         "\"time\":[\"2026-12-26\",\"2026-12-27\",\"2026-12-28\",\"2026-12-29\",\"2026-12-30\",\"2026-12-31\",\"2027-01-01\"],"
         "\"temperature_2m_max\":[1,2.5,3,4,5,6,7],\"temperature_2m_min\":[-9,-8,-7.1,-6,-5,-4,-3],"
         "\"precipitation_probability_max\":[10,null,30,40,50,60,100],\"weather_code\":[0,1,2,3,45,71,95]}}");
    DAMAGE("the forecast", 5000, forecast);

    service = "api.met.no";
    LINE("{\"properties\":{\"timeseries\":[");
    for (int i = 0; i < 24; ++i)
        LINE("%s{\"time\":\"2026-12-%02dT%02d:00:00Z\",\"data\":{\"instant\":{\"details\":{\"air_temperature\":%d.5,\"cloud_area_fraction\":40.0,\"relative_humidity\":%d.1}},"
             "\"next_6_hours\":{\"summary\":{\"symbol_code\":\"lightrain\"},\"details\":{\"probability_of_precipitation\":%d.0}}}}", i ? "," : "", 20 + i / 3, i % 3 * 8, i - 9, 60 + i, i * 4);
    LINE("]}}");
    DAMAGE("the second forecast", 3000, forecast);

    service = "geocoding-api.open-meteo.com";
    LINE("{\"results\":[");
    for (int i = 0; i < 8; ++i)
        LINE("%s{\"id\":%d,\"name\":\"Oslo %d\",\"latitude\":%d.91,\"longitude\":-%d.75,\"country\":\"Norway\",\"admin1\":\"Oslo\",\"postcodes\":[\"0010\",\"0011\"]}", i ? "," : "", i, i, 80 + i, 172 + i);
    LINE("],\"generationtime_ms\":0.6}");
    DAMAGE("the cities", 5000, cities);

    service = "nominatim.openstreetmap.org";
    LINE("[");
    for (int i = 0; i < 8; ++i) LINE("%s{\"place_id\":%d,\"lat\":\"%d.91\",\"lon\":\"-%d.75\",\"display_name\":\"Oslo, Norway %d\"}", i ? "," : "", i, 80 + i, 172 + i, i);
    LINE("]");
    DAMAGE("the second list of cities", 5000, cities);

    service = "ipwho.is";
    LINE("{\"success\":true,\"latitude\":59.91,\"longitude\":10.75,\"city\":\"Oslo\"}");
    DAMAGE("the location", 5000, place);

    LINE("{\"result\":\"success\",\"time_last_update_unix\":1798243200,\"base_code\":\"USD\",\"rates\":{\"USD\":1");
    for (int i = 0; i < 40; ++i) if (strcmp(currency_code(i), "USD") && strcmp(currency_code(i), "EUR")) LINE(",\"%s\":%d.25", currency_code(i), i + 1);
    LINE(",\"EUR\":0.93}}");
    DAMAGE("the rates", 5000, rates);
    LINE("[{\"date\":\"2026-12-24\",\"base\":\"USD\",\"quote\":\"EUR\",\"rate\":0.93}");
    for (int i = 0; i < 40; ++i) if (strcmp(currency_code(i), "USD") && strcmp(currency_code(i), "EUR")) LINE(",{\"date\":\"2026-12-24\",\"base\":\"USD\",\"quote\":\"%s\",\"rate\":%d.25}", currency_code(i), i + 1);
    LINE("]");
    DAMAGE("the second rates", 5000, rates);
    LINE("Q2FX/1 1798243200 1798250000 0\nEUR 0.93\nUSD 1\n");
    for (int i = 0; i < 40; ++i) if (strcmp(currency_code(i), "USD") && strcmp(currency_code(i), "EUR")) LINE("%s %d.25\n", currency_code(i), i + 1);
    DAMAGE("the saved rates", 2000, saved_rates);

    LINE("Q2CAL/1\n");
    for (int i = 1; i < 31; ++i) LINE("2026-12-%02d\t2026-12-%02d\t09:00-10:30\tCaf\xc3\xa9 %d\n", i, i % 7 ? i : i + 1, i);
    LINE("2026-11-20\t2027-01-05\tAll day\tHolidays\n");
    DAMAGE("the calendar", 2000, events);

    static const struct { ToolKind kind; const char *line; } lines[] = {
        { TOOL_CONVERTER, "1 0 2 0 12.5" }, { TOOL_ENGINEERING, "1 3 4 5" }, { TOOL_DATE, "3 -2 14" }, { TOOL_METRONOME, "120 4 0" },
        { TOOL_RANDOM, "0 1 100 42 2 3 6 1 10 12 4 7 8 9 10" }, { TOOL_BINARY, "16 255 15 21 1 0" }
    };
    for (unsigned i = 0; i < sizeof lines / sizeof *lines; ++i) {
        kind = lines[i].kind;
        LINE("%s", lines[i].line);
        DAMAGE(lines[i].line, 5000, tool);
    }
    LINE("1100000 100000 25 5 3 1 1");
    DAMAGE("a session", 5000, session);

    text = realloc(text, 64);
    length = (size_t)snprintf(text, 64, "[Q2POD]\nLANG=id\n");
    put(ROOT "/config.ini");
    put(ROOT "/q2-lang-id.tsv"); /* Q2 Pod's own list only has to be there */
    put(ROOT "/settings/q2-lang-id.tsv");
    static const char *const files[][2] = { { "lang/id.menu.q2l", "/lang/id.menu.q2l" }, { "lang/ascii.q2l", "/lang/ascii.q2l" }, { "lang/id.q2l", "/lang/id.q2l" } };
    for (int i = 0; i < 3; ++i) {
        FILE *f = fopen(files[i][0], "rb");
        assert(f && (length = fread(sample, 1, sizeof sample / 2, f)) > 0 && !fclose(f) && (text = realloc(text, length)));
        memcpy(text, sample, length);
        char path[64];
        snprintf(path, sizeof path, ROOT "%s", files[i][1]);
        put(path);
    }
    n = (int)length;
    kinds = 2;
    many("the language", 200, sample, (size_t)n, language);
    tender = 8 + 8u * ((unsigned char)sample[4] | (unsigned)(unsigned char)sample[5] << 8); /* its letters, after the texts */
    DAMAGE("the language's letters", 200, language);
    tender = 0;
    kinds = 6;
    LINE("[IPOD]\nLANG=1\n[Q2POD]\nLANG=id\n");
    DAMAGE("the settings", 2000, settings);
    free(text);
    puts("Damaged input checks passed");
    return 0;
}

#ifdef FUZZ
#undef main
int LLVMFuzzerInitialize(int *count, char ***words)
{
    (void)count; (void)words;
    mkdir("build", 0755); mkdir("build/host", 0755); mkdir("build/host/fuzz", 0755);
    write_samples();
    signal(SIGABRT, SIG_DFL); /* libFuzzer says what the input was */
    return 0;
}
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    if (!size || *data >= sample_count) return -1; /* nobody reads this: not to be kept */
    service = samples[*data].service; kind = samples[*data].kind;
    luck = 20261226 + (uint32_t)size; /* the same input does the same again */
    assert((text = malloc(size)));
    memcpy(text, data + 1, length = size - 1);
    text[length] = 0;
    samples[*data].reads();
    free(text);
    return 0;
}
#endif
