/* SPDX-License-Identifier: MIT
 * A city from the search to the card, as its owner chooses it: every press sends back what the page before it said, as
 * Q2 Pod does. The pages, the services' parsing and the saved state are the real ones; curl answers as the services do
 * when Open-Meteo's search is down and OpenStreetMap, whose coordinates have seven decimals, takes its place.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static int at_once(pthread_t *thread, const pthread_attr_t *attributes, void *(*work)(void *), void *context)
{
    (void)attributes;
    memset(thread, 0, sizeof *thread);
    work(context);
    return 0;
}
static int detach(pthread_t thread) { (void)thread; return 0; }
#define pthread_create at_once
#define pthread_detach detach
#define main worker_main
#include "../src/weather_browse.c"
#undef main

static char url[1024], forecasts[4096]; /* asked for now; every forecast's address so far */
static size_t (*writer)(char *, size_t, size_t, void *);
static void *writer_data;
int curl_global_init(long flags);
int curl_global_init(long flags) { return flags != 3; }
void *curl_easy_init(void) { return url; }
void curl_easy_cleanup(void *c) { (void)c; }
int curl_easy_setopt(void *c, int option, ...)
{
    (void)c;
    va_list args;
    va_start(args, option);
    if (option == 10002) snprintf(url, sizeof url, "%s", va_arg(args, const char *));
    else if (option == 20011) writer = va_arg(args, size_t (*)(char *, size_t, size_t, void *));
    else if (option == 10001) writer_data = va_arg(args, void *);
    va_end(args);
    return 0;
}
int curl_easy_perform(void *c)
{
    (void)c;
    char answer[4096];
    if (strstr(url, "//nominatim.openstreetmap.org/search?q=Paris&"))
        strcpy(answer, "[{\"place_id\":88715228,\"licence\":\"Data \u00a9 OpenStreetMap contributors, ODbL 1.0.\",\"osm_type\":\"relation\",\"lat\":\"48.8534951\","
            "\"lon\":\"2.3483915\",\"category\":\"boundary\",\"display_name\":\"Paris, \u00cele-de-France, France\",\"boundingbox\":[\"48.8155755\",\"48.9021560\",\"2.2241220\",\"2.4697602\"]},"
            "{\"place_id\":306509187,\"lat\":\"33.6617962\",\"lon\":\"-95.5555130\",\"display_name\":\"Paris, Lamar County, Texas, United States\"}]");
    else if (strstr(url, "//api.open-meteo.com/v1/forecast?")) {
        const char *latitude = strstr(url, "latitude=") + 9; /* what it is like there: the degrees are the latitude's */
        strcat(strcat(forecasts, url), "\n");
        int n = sprintf(answer, "{\"current\":{\"temperature_2m\":%d,\"relative_humidity_2m\":50,\"weather_code\":61},\"daily\":{\"time\":[", atoi(latitude));
        for (int i = 0; i < 7; ++i) n += sprintf(answer + n, "%s\"2026-12-%d\"", i ? "," : "", 21 + i);
        static const char *const lists[] = { "temperature_2m_max", "temperature_2m_min", "precipitation_probability_max", "weather_code" };
        for (int i = 0; i < 4; ++i) n += sprintf(answer + n, "],\"%s\":[3,3,3,3,3,3,3", lists[i]);
        strcpy(answer + n, "]}}");
    } else
        return 28; /* no answer in time */
    return writer(answer, 1, strlen(answer), writer_data) != strlen(answer);
}
int curl_easy_getinfo(void *c, int info, ...)
{
    (void)c;
    va_list args;
    va_start(args, info);
    *va_arg(args, long *) = 200;
    va_end(args);
    return 0;
}

/* The page that is open, and what a press on it asks for. */
static char open_page[40000];
static void ask(const char *op, const char *context, const char *typed)
{
    char request[1024];
    snprintf(request, sizeof request, "Q2SPOT/1\n1\t%s\t%s%s%s\n", op, context, typed ? "\t" : "", typed ? typed : "");
    int fd = memfd_create("reply", MFD_CLOEXEC);
    assert(fd >= 0);
    answer_request(fd, request);
    ssize_t n = pread(fd, open_page, sizeof open_page - 1, 0);
    assert(n > 0 && !close(fd));
    open_page[n] = 0;
    assert(!strncmp(open_page, "Q2SPOT/1\n1\tok\t", 14));
}
static bool shows(const char *text)
{
    if (strstr(open_page, text)) return true;
    fprintf(stderr, "expected: %s\ngot:\n%s", text, open_page);
    return false;
}
/* The first row with this title; typed is what a field row sends with it. */
static void press(const char *title, const char *typed)
{
    char rows[sizeof open_page], *rest = rows;
    strcpy(rows, open_page);
    for (char *row; (row = strsep(&rest, "\n"));) {
        char *field[6] = { 0 };
        for (int i = 0; i < 6 && row; ++i) field[i] = strsep(&row, "\t");
        if (!field[4] || strcmp(field[2], title) || !strcmp(field[0], "info")) continue;
        assert(!strcmp(field[0], "field") == (typed != NULL));
        char op[64], context[256];
        snprintf(op, sizeof op, "%s", field[1]);
        snprintf(context, sizeof context, "%s", field[4]);
        ask(op, context, typed);
        return;
    }
    shows(title);
    assert(!"a row to press");
}

#define ROOT "build/host/weather-choice"
#define FOLDER ROOT "/mnt/mmc/.utilities/weather"
static bool card_has(const char *line)
{
    char text[4096] = "";
    FILE *file = fopen(FOLDER "/state", "r");
    if (file) {
        text[fread(text, 1, sizeof text - 1, file)] = 0;
        fclose(file);
    }
    if (strstr(text, line)) return true;
    fprintf(stderr, "expected: %s\non the card:\n%s", line, text);
    return false;
}
static bool by_hand(void) { return !access(FOLDER "/manual-home", F_OK); }
static void start(bool saved)
{
    memset(&rt, 0, sizeof rt);
    memset(&fc, 0, sizeof fc);
    weather_init(&rt.app);
    assert(!load_state() == saved);
}

int main(void)
{
    assert(!system("rm -rf " ROOT " && mkdir -p " FOLDER));
    setenv("WEATHER_ROOT", ROOT, 1);
    setenv("TZ", "UTC", 1);
    start(false);

    /* Settings, Home City: that is what the city becomes, and the Saved City stays as it is. */
    ask("weather", "", NULL);
    press("Settings", NULL);
    press("Home City", NULL);
    press("City name:", "Paris");
    assert(shows("\tParis\tParis, \u00cele-de-France, France\t"));
    press("Paris", NULL);
    assert(shows("Paris is your Home City") && by_hand());
    assert(strstr(forecasts, "latitude=48.85349") && strstr(forecasts, "longitude=2.34839"));
    assert(card_has("0|1|Paris|48.85349") && card_has("\n1|0|"));
    ask("weather", "", NULL);
    assert(shows("\tParis\tHome City \u00b7 48\u00b0 Rain\t") && shows("\tAdd a City\t"));

    /* The magnifying glass: a Saved City. Home stays, by hand or not. */
    for (int hand = 1; hand >= 0; --hand) {
        if (!hand) {
            press("Settings", NULL);
            press("Find My Location Automatically", NULL);
            assert(shows("Finding your location"));
            ask("weather", "", NULL);
            press("Settings", NULL);
            press("Remove Saved City", NULL);
            assert(card_has("\n1|0|"));
        }
        ask("search", "Paris", NULL);
        assert(strstr(open_page, "Texas"));
        *strstr(open_page, "\tParis\tParis, ") = '-'; /* the second of that name */
        press("Paris", NULL);
        assert(shows("Paris is your Saved City") && by_hand() == hand);
        assert(card_has("0|1|Paris|48.85349") && card_has("\n1|1|Paris|33.66179"));
        ask("weather", "", NULL);
        assert(shows("\tParis\tSaved City \u00b7 33\u00b0 Rain\t"));
    }

    /* The field of the first page saves there too; and the next start finds both where they were chosen. */
    press("Find a City", NULL);
    press("City name:", "Paris");
    press("Paris", NULL);
    assert(shows("Paris is your Saved City"));
    start(true);
    ask("weather", "", NULL);
    assert(shows("\tParis\tSaved City \u00b7 48\u00b0 Rain\t") && card_has("\n1|1|Paris|48.85349"));
    puts("Weather city choice checks passed");
    return 0;
}
