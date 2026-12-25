/* SPDX-License-Identifier: MIT
 * The five services Weather asks, each answering well, badly, or not at all: which one is asked next, and what is
 * kept of an answer. No request leaves the machine.
 */
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../src/http.h"

const char *weather_condition(int code); /* art.c */

enum { IPWHO, IPAPI, GEOCODER, NOMINATIM, OPEN_METEO, MET, SERVICES };
static const char *const hosts[SERVICES] = { "https://ipwho.is/", "https://ipapi.co/json/", "https://geocoding-api.open-meteo.com/v1/search?",
                                             "https://nominatim.openstreetmap.org/search?", "https://api.open-meteo.com/v1/forecast?",
                                             "https://api.met.no/weatherapi/locationforecast/2.0/compact?" };
static const char *body[SERVICES]; /* NULL: it cannot be reached */
static long status;
static char asked[100], url[2048];
static size_t (*take)(char *, size_t, size_t, void *);
static void *taker;

void *curl_easy_init(void) { return &status; }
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
int curl_easy_perform(void *curl)
{
    (void)curl;
    for (int i = 0; i < SERVICES; ++i)
        if (!strncmp(url, hosts[i], strlen(hosts[i]))) {
            assert(strlen(asked) < sizeof asked - 1);
            asked[strlen(asked) + 1] = 0;
            asked[strlen(asked)] = (char)('0' + i);
            if (!body[i]) return 28;
            /* in pieces, as from a network */
            for (size_t at = 0, n, size = strlen(body[i]); at < size; at += n) {
                n = size - at < 1000 ? size - at : 1000;
                if (take((char *)body[i] + at, 1, n, taker) != n) return 23;
            }
            return 0;
        }
    assert(!"a service that is not known");
    return 0;
}
int curl_easy_getinfo(void *curl, int option, ...)
{
    va_list args;
    (void)curl, (void)option;
    va_start(args, option);
    *va_arg(args, long *) = status;
    va_end(args);
    return 0;
}
static void silence(void)
{
    memset(body, 0, sizeof body);
    status = 200;
    asked[0] = 0;
}

/* What goes to the log names the service that failed. */
static void check_blame(void)
{
    static const char *const names[SERVICES] = { "ipwho.is:", "ipapi.co location:", "open-meteo geocoding:", "nominatim geocoding:", "open-meteo forecast:", "met.no forecast:" };
    char answer[8];
    silence();
    for (int i = 0; i < SERVICES; ++i)
        assert(http_get(hosts[i], answer, sizeof answer) == -1 && !strncmp(weather_http_error(), names[i], strlen(names[i])));
}

static void check_home(void)
{
    static const char good[] = "{\"success\":true,\"city\":\"Hu\xe1\xba\xbf\",\"latitude\":16.46,\"longitude\":107.59}";
    static const char *const bad[] = { NULL, "", "{\"city\":\"Hu\\u1ebf\",\"latitude\":1,\"longitude\":1}", "{\"success\":false,\"city\":\"Oslo\",\"latitude\":1,\"longitude\":1}", "{\"latitude\":1,\"longitude\":1}",
        "{\"city\":\"Oslo\",\"latitude\":900,\"longitude\":1}", "{\"city\":\"Oslo\",\"latitude\":-90.1,\"longitude\":1}", "{\"city\":\"Oslo\",\"latitude\":1,\"longitude\":180.1}",
        "{\"city\":\"Oslo\",\"latitude\":1,\"longitude\":-181}", "{\"city\":\"Oslo\",\"latitude\":1}", "{\"city\":\"Oslo\",\"latitude\":null,\"longitude\":1}" };
    char city[64];
    double lat, lon;
    silence();
    body[IPWHO] = body[IPAPI] = good;
    assert(!weather_geolocate(city, sizeof city, &lat, &lon) && !strcmp(asked, "0") && *city && lat == 16.46 && lon == 107.59);
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; ++i) {
        silence();
        body[IPWHO] = bad[i];
        body[IPAPI] = "{\"city\":\"Bergen\",\"latitude\":60.39,\"longitude\":5.32}";
        assert(!weather_geolocate(city, sizeof city, &lat, &lon) && !strcmp(asked, "01") && !strcmp(city, "Bergen") && lat == 60.39);
        body[IPAPI] = bad[i];
        assert(weather_geolocate(city, sizeof city, &lat, &lon) == -1);
    }
    silence();
    body[IPWHO] = "{\"city\":\"Pole\",\"latitude\":-90,\"longitude\":-180}";
    assert(!weather_geolocate(city, sizeof city, &lat, &lon) && lat == -90 && lon == -180);
    body[IPWHO] = "{\"city\":\"Pole\",\"latitude\":90,\"longitude\":180}";
    assert(!weather_geolocate(city, 5, &lat, &lon) && lat == 90 && lon == 180 && weather_geolocate(city, 4, &lat, &lon) == -1);
    /* A page of another status is no answer, whatever it says. */
    static const long statuses[] = { 301, 403, 404, 429, 500 };
    for (unsigned i = 0; i < sizeof statuses / sizeof *statuses; ++i) {
        silence();
        body[IPWHO] = body[IPAPI] = good;
        status = statuses[i];
        assert(weather_geolocate(city, sizeof city, &lat, &lon) == -1 && *weather_http_error());
    }
    silence();
    assert(weather_geolocate(NULL, 9, &lat, &lon) == -1 && weather_geolocate(city, 1, &lat, &lon) == -1);
    assert(weather_geolocate(city, 9, NULL, &lon) == -1 && weather_geolocate(city, 9, &lat, NULL) == -1 && !*asked);
}

static WeatherGeoResult found[WEATHER_GEO_MAX];
#define PLACE(name, lat) "{\"id\":1,\"name\":\"" name "\",\"latitude\":" lat ",\"longitude\":2.5,\"country\":\"Land\",\"admin1\":\"Region\"}"
static void check_search(void)
{
    /* What is typed is sent as it is meant. */
    static const struct { const char *typed, *sent; } names[] = {
        { "Oslo", "name=Oslo&count=8" }, { "New York", "name=New+York&" }, { "S\xc3\xa3o Tom\xc3\xa9", "name=S%C3%A3o+Tom%C3%A9&" },
        { "a&count=1#x?/=%", "name=a%26count%3D1%23x%3F%2F%3D%25&count=8" }, { "St. John-A_b", "name=St.+John-A_b&" } };
    for (unsigned i = 0; i < sizeof names / sizeof *names; ++i) {
        silence();
        body[GEOCODER] = "{\"results\":[" PLACE("There", "1.5") "]}";
        assert(weather_geocode_many(names[i].typed, found) == 1 && !strcmp(asked, "2") && strstr(url, names[i].sent));
        assert(!strcmp(found[0].name, "There") && found[0].latitude == 1.5 && found[0].longitude == 2.5 && !strcmp(found[0].country, "Land") && !strcmp(found[0].region, "Region"));
        body[GEOCODER] = NULL; /* the other service gets the same name */
        body[NOMINATIM] = "[]";
        assert(weather_geocode_many(names[i].typed, found) == 0);
        const char *q = strstr(url, "?q="), *sent = strchr(names[i].sent, '=');
        assert(q && !strncmp(q + 3, sent + 1, strcspn(sent + 1, "&") + 1));
    }
    char longest[300];
    memset(longest, 'a', sizeof longest);
    longest[255] = 0;
    silence();
    assert(weather_geocode_many("", found) == -1 && !*asked);
    body[GEOCODER] = "{\"results\":[]}";
    assert(weather_geocode_many(longest, found) == 0 && !strcmp(asked, "2")); /* no such place: nobody else is asked */
    longest[255] = 'a';
    longest[256] = 0;
    asked[0] = 0;
    assert(weather_geocode_many(longest, found) == -1 && !*asked);
    longest[254] = ' ';
    longest[255] = 0;
    assert(weather_geocode_many(longest, found) == 0);
    memset(longest, '\xe9', 86); /* three letters each */
    longest[86] = 0;
    asked[0] = 0;
    assert(weather_geocode_many(longest, found) == -1 && !*asked);
    longest[85] = 0;
    assert(weather_geocode_many(longest, found) == 0);

    /* Brackets and quotes in a name do not end a place; one after another, never more than eight. */
    silence();
    body[GEOCODER] = "{\"results\": [\n" "{\"name\":\"A\",\"latitude\":1,\"longitude\":2,\"admin1\":\"B \\\"}\\\" [C]\",\"more\":{\"latitude\":9}}" " ,\t\r\n" PLACE("D", "-90") " ]}";
    assert(weather_geocode_many("x", found) == 2 && !strcmp(found[0].name, "A") && found[0].latitude == 1 && !*found[0].country && !strcmp(found[1].name, "D") && found[1].latitude == -90);
    body[GEOCODER] = "{\"results\":[" PLACE("1", "1") "," PLACE("2", "2") "," PLACE("3", "3") "," PLACE("4", "4") "," PLACE("5", "5") "," PLACE("6", "6") "," PLACE("7", "7") "," PLACE("8", "8") "," PLACE("9", "9") "]}";
    assert(weather_geocode_many("x", found) == WEATHER_GEO_MAX && !strcmp(found[7].name, "8"));

    /* The poles and the date line are places. */
    body[GEOCODER] = "{\"results\":[{\"name\":\"N\",\"latitude\":90,\"longitude\":180},{\"name\":\"S\",\"latitude\":-90,\"longitude\":-180}]}";
    assert(weather_geocode_many("x", found) == 2 && found[0].longitude == 180 && found[1].longitude == -180);
    body[GEOCODER] = NULL;
    body[NOMINATIM] = "[{\"display_name\":\"N\",\"lat\":\"90\",\"lon\":\"180\"},{\"display_name\":\"S\",\"lat\":\"-90\",\"lon\":\"-180\"}]";
    assert(weather_geocode_many("x", found) == 2 && found[0].latitude == 90 && found[1].latitude == -90);

    /* A large city comes with all its postal codes, here as many as Luxembourg has. It is found all the same, and the next place takes nothing from it. */
    static char capital[8000] = "{\"results\":[{\"id\":2960316,\"name\":\"Luxembourg\",\"latitude\":49.60982,\"longitude\":6.13268,\"elevation\":259.0,\"feature_code\":\"PPLC\",\"country_code\":\"LU\","
                                "\"admin1_id\":2960315,\"admin2_id\":2960317,\"timezone\":\"Europe/Luxembourg\",\"population\":76684,\"postcodes\":[\"L-1111\"";
    for (int i = 1; i < 719; ++i) sprintf(capital + strlen(capital), ",\"L-%d\"", 1111 + i);
    strcat(capital, "],\"country_id\":2960313,\"country\":\"Luxembourg\",\"admin1\":\"Canton Luxembourg\",\"admin2\":\"Ville de Luxembourg\"},"
                    "{\"id\":2960313,\"name\":\"Luxembourg\",\"latitude\":49.75,\"longitude\":6.16667,\"country\":\"Luxembourg\"}]}");
    silence();
    body[GEOCODER] = capital;
    assert(weather_geocode_many("Luxembourg", found) == 2 && !strcmp(asked, "2") && !strcmp(found[0].name, "Luxembourg") && found[0].latitude == 49.60982 && found[0].longitude == 6.13268);
    assert(!strcmp(found[0].country, "Luxembourg") && !strcmp(found[0].region, "Canton Luxembourg") && found[1].latitude == 49.75 && !*found[1].region);

    /* An answer that cannot be right is not shown in part: the other service is asked. */
    static char huge[5000];
    strcpy(huge, "{\"results\":[{\"name\":\"");
    memset(huge + strlen(huge), 'h', 2100);
    strcat(huge, "\",\"latitude\":1,\"longitude\":1}]}");
    static const char other[] = "[{\"display_name\":\"Paris, France\",\"lat\":\"48.85\",\"lon\":\"2.35\"}]";
    const char *const wrong[] = { "{\"results\":[" PLACE("D", "1") ",{\"name\":\"cut", "{\"results\":[" PLACE("D", "90.5") "]}", "{\"results\":[5]}", "{\"results\":[{\"name\":\"D\\nE\",\"latitude\":1,\"longitude\":1}]}", "{\"results\":[{\"name\":\"D\nE\",\"latitude\":1,\"longitude\":1}]}", "{\"results\":[{\"name\":\"\",\"latitude\":1,\"longitude\":1}]}",
        "{\"results\":[{\"latitude\":1,\"longitude\":1}]}", "{\"results\":[{\"name\":\"D\",\"latitude\":1,\"longitude\":181}]}", huge };
    for (unsigned i = 0; i < sizeof wrong / sizeof *wrong; ++i) {
        silence();
        body[GEOCODER] = wrong[i];
        body[NOMINATIM] = other;
        assert(weather_geocode_many("x", found) == 1 && !strcmp(asked, "23") && !strcmp(found[0].name, "Paris") && !strcmp(found[0].region, "Paris, France"));
        assert(found[0].latitude == 48.85 && found[0].longitude == 2.35);
        body[NOMINATIM] = NULL;
        assert(weather_geocode_many("x", found) == -1);
    }

    /* Of the other service's list, what has no usable place is left out. */
    silence();
    body[NOMINATIM] = "[{\"display_name\":\"No place\"},{\"display_name\":\"Far\",\"lat\":\"91\",\"lon\":\"0\"},{\"display_name\":\"East\",\"lat\":\"0\",\"lon\":\"180.5\"},"
                      "{\"display_name\":\"Words\",\"lat\":\"north\",\"lon\":\"0\"},{\"display_name\":\"Half\",\"lat\":\"1x\",\"lon\":\"0\"},{\"display_name\":\"None\",\"lat\":\"nan\",\"lon\":\"0\"},"
                      "{\"lat\":\"1\",\"lon\":\"1\"},{\"display_name\":\"Rome\",\"lat\":\"41.9\",\"lon\":\"12.5\"}]";
    assert(weather_geocode_many("x", found) == 1 && !strcmp(found[0].name, "Rome") && !strcmp(found[0].region, "Rome"));
    body[NOMINATIM] = "[{\"display_name\":\"Cut";
    assert(weather_geocode_many("x", found) == -1);
    static char list[1000] = "[";
    for (int i = 0; i < 10; ++i) sprintf(list + strlen(list), "{\"display_name\":\"P%d\",\"lat\":\"%d\",\"lon\":\"1\"},", i, i);
    body[NOMINATIM] = list;
    assert(weather_geocode_many("x", found) == WEATHER_GEO_MAX && !strcmp(found[7].name, "P7"));
    memset(huge, 0, sizeof huge);
    strcpy(huge, "[{\"display_name\":\"");
    memset(huge + strlen(huge), 'h', 100);
    strcat(huge, ", Land\",\"lat\":\"1\",\"lon\":\"1\"}]");
    body[NOMINATIM] = huge;
    assert(weather_geocode_many("x", found) == 1 && strlen(found[0].name) == 63 && strlen(found[0].region) == 63);

    /* The best match alone. */
    char city[8];
    double lat, lon;
    body[GEOCODER] = "{\"results\":[{\"name\":\"Oslo\",\"latitude\":59.9,\"longitude\":10.7}," PLACE("Oslo", "1") "]}";
    assert(!weather_geocode("x", city, sizeof city, &lat, &lon) && !strcmp(city, "Oslo") && lat == 59.9 && lon == 10.7);
    assert(weather_geocode("x", city, 4, &lat, &lon) == -1 && weather_geocode("x", NULL, 9, &lat, &lon) == -1);
    body[GEOCODER] = "{\"results\":[]}";
    assert(weather_geocode("x", city, sizeof city, &lat, &lon) == -1);
}

static int temp, humidity, code, high[8], low[8], rain[8], codes[8]; /* a week, and one more that nobody asks for */
static char dates[8][11];
static long updated;
static int forecast(void)
{
    asked[0] = 0;
    updated = 0;
    return weather_request(59.9, 10.75, &temp, &humidity, &code, &updated, dates, high, low, rain, codes, 7);
}
#define NOW(t, h, c) "{\"current\":{\"temperature_2m\":" t ",\"relative_humidity_2m\":" h ",\"weather_code\":" c "}"
#define WEEK(rain) ",\"daily\":{\"time\":[\"2026-12-21\",\"2026-12-22\",\"2026-12-23\",\"2026-12-24\",\"2026-12-25\",\"2026-12-26\",\"2026-12-27\"]," \
    "\"temperature_2m_max\":[1,2,3,4,5,6,7.5],\"temperature_2m_min\":[-1,-2,-3,-4,-5,-6,-7.5],\"precipitation_probability_max\":" rain ",\"weather_code\":[0,1,2,3,45,61,95]}}"
#define SAMPLE(time, details, more) "{\"time\":\"" time "\",\"data\":{\"instant\":{\"details\":{" details "}}" more "}},"
#define OUTLOOK(symbol, chance) ",\"next_1_hours\":{\"summary\":{\"symbol_code\":\"" symbol "\"},\"details\":{\"probability_of_precipitation\":" chance "}}"
static void check_forecast(void)
{
    silence();
    body[OPEN_METEO] = NOW("-0.5", "63.4", "3") WEEK("[0,10,null,30,40,50,100]");
    assert(forecast() == 0 && !strcmp(asked, "4") && temp == -1 && humidity == 63 && code == 3 && updated > 0);
    assert(!strcmp(dates[6], "2026-12-27") && high[6] == 8 && low[6] == -8 && rain[2] == -1 && rain[6] == 100 && codes[5] == 61);
    /* It was asked for this very place, and for a week that starts with the day it is there. */
    assert(strstr(url, "latitude=59.9") && strstr(url, "longitude=10.75") && strstr(url, "forecast_days=7") && strstr(url, "timezone=auto"));
    /* As it is really sent, each part has its units first, under the same names. */
    body[OPEN_METEO] = "{\"latitude\":48.853382,\"longitude\":2.355208,\"generationtime_ms\":0.3336668014526367,\"utc_offset_seconds\":3600,\"timezone\":\"Europe/Paris\",\"timezone_abbreviation\":\"GMT+1\",\"elevation\":43.0,"
        "\"current_units\":{\"time\":\"iso8601\",\"interval\":\"seconds\",\"temperature_2m\":\"\xc2\xb0" "C\",\"relative_humidity_2m\":\"%\",\"weather_code\":\"wmo code\"},"
        "\"current\":{\"time\":\"2026-12-22T04:15\",\"interval\":900,\"temperature_2m\":7.8,\"relative_humidity_2m\":93,\"weather_code\":61},"
        "\"daily_units\":{\"time\":\"iso8601\",\"temperature_2m_max\":\"\xc2\xb0" "C\",\"temperature_2m_min\":\"\xc2\xb0" "C\",\"precipitation_probability_max\":\"%\",\"weather_code\":\"wmo code\"},"
        "\"daily\":{\"time\":[\"2026-12-22\",\"2026-12-23\",\"2026-12-24\",\"2026-12-25\",\"2026-12-26\",\"2026-12-27\",\"2026-12-28\"],\"temperature_2m_max\":[9.4,10.6,10.0,11.9,10.6,8.4,8.7],"
        "\"temperature_2m_min\":[5.9,5.5,5.8,8.3,7.6,3.5,1.7],\"precipitation_probability_max\":[100,25,5,1,30,35,12],\"weather_code\":[63,61,3,3,61,61,45]}}";
    assert(forecast() == 0 && !strcmp(asked, "4") && temp == 8 && humidity == 93 && code == 61);
    assert(!strcmp(dates[0], "2026-12-22") && high[6] == 9 && low[6] == 2 && rain[0] == 100 && codes[6] == 45);
    /* A clear sky is code 0, and 0 and 100 are values like any other. */
    body[OPEN_METEO] = NOW("0", "100", "0") WEEK("[100,0,null,0,0,0,0]");
    assert(forecast() == 0 && !strcmp(asked, "4") && temp == 0 && humidity == 100 && code == 0 && rain[0] == 100 && rain[1] == 0);
    /* Without usable chances of rain, the week is still shown. */
    body[OPEN_METEO] = NOW("5", "0", "99") WEEK("[0,10,20,30,40,50,\"?\"]");
    assert(forecast() == 0 && !strcmp(asked, "4") && high[0] == 1 && rain[0] == -1 && rain[6] == -1);

    /* Without an answer the other service is asked, and if it is silent too, nothing changes. */
    static const char *const wrong[] = { NOW("null", "50", "3") WEEK("[0,0,0,0,0,0,0]"), NOW("5x", "50", "3") WEEK("[0,0,0,0,0,0,0]"), NOW("5", "inf", "3") WEEK("[0,0,0,0,0,0,0]"), NOW("5", "50", "") WEEK("[0,0,0,0,0,0,0]"), "{\"current\":[]}", "", "<html>" };
    for (unsigned i = 0; i < sizeof wrong / sizeof *wrong; ++i) {
        body[OPEN_METEO] = wrong[i];
        temp = 77;
        assert(forecast() == -1 && !strcmp(asked, "45") && temp == 77 && !updated);
    }
    /* What it is now, without a whole week: used only if the other service has nothing. */
    static const struct { const char *right, *damaged; } days[] = { { "[1,2,3,", "[1,2,3,3," }, { "[1,2,3,", "[1,2," }, { "[1,2,3,", "[1;2,3," }, { "[1,2,3,", "[1,nan,3," }, { "[1,2,3,", "1,2,3," },
        { "2026-12-22", "2026/12-22" }, { "2026-12-22", "2026-12/22" }, { "2026-12-22", "2026-12-2" }, { "2026-12-22", "|026-12-22" }, { "2026-12-22", "20|6-12-22" }, { "2026-12-22", "2026-1\n-22" }, { "2026-12-22", "2026-12-2x" }, { "2026-12-22", "2026-12-22T00" }, { "\"2026-12-22\",", "" }, { "\"daily\":", "\"weekly\":" } };
    static const char whole[] = NOW("5", "50", "3") WEEK("[0,0,0,0,0,0,0]");
    for (unsigned i = 0; i < sizeof days / sizeof *days; ++i) {
        static char damaged[1000];
        const char *place = strstr(whole, days[i].right);
        snprintf(damaged, sizeof damaged, "%.*s%s%s", (int)(place - whole), whole, days[i].damaged, place + strlen(days[i].right));
        body[OPEN_METEO] = damaged;
        assert(forecast() == 1 && !strcmp(asked, "45") && temp == 5 && humidity == 50 && code == 3);
    }

    /* The other service gives moments, not days: the highest, the lowest and the most likely rain of each UTC day. */
    body[MET] = "{\"properties\":{\"timeseries\":["
        SAMPLE("2026-12-21T22:00:00Z", "\"air_temperature\":-3.5,\"relative_humidity\":81.2,\"cloud_area_fraction\":100", OUTLOOK("clearsky_night", "10"))
        SAMPLE("2026-12-21T23:00:00Z", "\"air_temperature\":2.4", OUTLOOK("lightrain", "60"))
        SAMPLE("2026-12-22T00:00:00Z", "\"air_temperature\":1", OUTLOOK("fair_day", "20"))
        SAMPLE("2026-12-22T01:00:00Z", "\"wind_speed\":1", OUTLOOK("fog", "99")) /* no temperature: not counted */
        SAMPLE("20|6-12-22T02:00:00Z", "\"air_temperature\":40", "") /* no date: nor this */
        SAMPLE("2026-12-22T03:00:00Z", "\"air_temperature\":4", OUTLOOK("partlycloudy_day", "5"))
        SAMPLE("2026-12-23T00:00:00Z", "\"air_temperature\":4", OUTLOOK("snowshowers_day", "101"))
        SAMPLE("2026-12-24T00:00:00Z", "\"air_temperature\":4", OUTLOOK("rainandthunder", "100"))
        SAMPLE("2026-12-25T00:00:00Z", "\"air_temperature\":4", OUTLOOK("heavysleet", "0"))
        SAMPLE("2026-12-26T00:00:00Z", "\"air_temperature\":4", OUTLOOK("fog", "0"))
        SAMPLE("2026-12-27T00:00:00Z", "\"air_temperature\":4", OUTLOOK("cloudy", "0"))
        SAMPLE("2026-12-27T12:00:00Z", "\"air_temperature\":9", OUTLOOK("cloudy", "30"))
        SAMPLE("2026-12-28T00:00:00Z", "\"air_temperature\":40", OUTLOOK("fog", "100")) /* an eighth day */
        "{}]}}";
    for (int i = 0; i < 8; ++i) { high[i] = 99; low[i] = -99; rain[i] = 100; codes[i] = 99; } /* nothing of what was there before counts */
    assert(forecast() == 0 && !strcmp(asked, "45") && temp == -4 && humidity == 81 && code == 0 && updated > 0);
    static const int highs[7] = { 2, 4, 4, 4, 4, 4, 9 }, lows[7] = { -4, 1, 4, 4, 4, 4, 4 }, rains[7] = { 60, 20, -1, 100, 0, 0, 30 }, skies[7] = { 61, 2, 71, 95, 67, 45, 3 };
    assert(!memcmp(high, highs, sizeof highs) && !memcmp(low, lows, sizeof lows) && !memcmp(rain, rains, sizeof rains) && !memcmp(codes, skies, sizeof skies));
    assert(!strcmp(dates[0], "2026-12-21") && !strcmp(dates[6], "2026-12-27") && high[7] == 99 && low[7] == -99 && rain[7] == 100 && codes[7] == 99 && !*dates[7] && strstr(url, "lat=59.9000&lon=10.7500"));

    /* Too few days: only what it is now. Clouds say it where no word does. */
    static const struct { const char *body; int code, humidity; } now[] = {
        { "{\"timeseries\":[" SAMPLE("2026-12-21T22:00:00Z", "\"air_temperature\":1,\"relative_humidity\":50,\"cloud_area_fraction\":9.9", "") "{}]}", 0, 50 },
        { "{\"timeseries\":[" SAMPLE("2026-12-21T22:00:00Z", "\"air_temperature\":1,\"relative_humidity\":50,\"cloud_area_fraction\":10", "") "{}]}", 2, 50 },
        { "{\"timeseries\":[" SAMPLE("2026-12-21T22:00:00Z", "\"air_temperature\":1,\"relative_humidity\":50,\"cloud_area_fraction\":60", "") "{}]}", 3, 50 },
        { "{\"timeseries\":[" SAMPLE("2026-12-21T22:00:00Z", "\"air_temperature\":1", OUTLOOK("something_new", "0")) "{}]}", 3, 0 } };
    body[OPEN_METEO] = NULL;
    for (unsigned i = 0; i < sizeof now / sizeof *now; ++i) {
        body[MET] = now[i].body;
        assert(forecast() == 1 && temp == 1 && code == now[i].code && humidity == now[i].humidity);
    }
    static const char *const nothing[] = { "{\"timeseries\":[" SAMPLE("today", "\"air_temperature\":1", "") "{}]}",
        "{\"timeseries\":[" SAMPLE("20261221T000000Z", "\"air_temperature\":1", "") "{}]}", "{\"timeseries\":[" SAMPLE("20|6-12-21T00:00:00Z", "\"air_temperature\":1", "") "{}]}",
        "{\"timeseries\":[]}", "{\"timeseries\":{}}", "{}" };
    for (unsigned i = 0; i < sizeof nothing / sizeof *nothing; ++i) {
        body[MET] = nothing[i];
        assert(forecast() == -1);
    }

    /* A place that is none is not asked for. */
    body[OPEN_METEO] = NOW("5", "50", "3") WEEK("[0,0,0,0,0,0,0]");
    assert(!weather_request(90, 180, &temp, &humidity, &code, &updated, dates, high, low, rain, codes, 7) && !weather_request(-90, -180, &temp, &humidity, &code, &updated, dates, high, low, rain, codes, 7));
    static const double nowhere[][2] = { { 90.1, 0 }, { -90.1, 0 }, { 0, 180.1 }, { 0, -180.1 }, { NAN, 0 }, { 0, INFINITY } };
    asked[0] = 0;
    for (unsigned i = 0; i < sizeof nowhere / sizeof *nowhere; ++i)
        assert(weather_request(nowhere[i][0], nowhere[i][1], &temp, &humidity, &code, &updated, dates, high, low, rain, codes, 7) == -1);
    assert(weather_request(1, 1, &temp, &humidity, &code, &updated, dates, high, low, rain, codes, 6) == -1 && !*asked);
}

/* Every weather code of either service has its words. */
static void check_words(void)
{
    static const struct { int from, to; const char *words, *shorter; } known[] = {
        { 0, 0, "Clear", "Clear" }, { 1, 1, "Mostly clear", "Partly cloudy" }, { 2, 2, "Partly cloudy", "Partly cloudy" }, { 3, 3, "Overcast", "Partly cloudy" },
        { 4, 44, "Cloudy", "Cloudy" }, { 45, 45, "Fog", "Fog" }, { 46, 47, "Cloudy", "Cloudy" }, { 48, 48, "Fog", "Fog" }, { 49, 50, "Cloudy", "Cloudy" }, { 51, 57, "Drizzle", "Drizzle" },
        { 58, 60, "Cloudy", "Cloudy" }, { 61, 67, "Rain", "Rain" }, { 68, 70, "Cloudy", "Cloudy" }, { 71, 77, "Snow", "Snow" }, { 78, 79, "Cloudy", "Cloudy" }, { 80, 82, "Showers", "Showers" },
        { 83, 84, "Cloudy", "Cloudy" }, { 85, 86, "Snow showers", "Snow showers" }, { 87, 94, "Cloudy", "Cloudy" }, { 95, 99, "Thunderstorms", "Thunderstorms" } };
    for (unsigned i = 0; i < sizeof known / sizeof *known; ++i)
        for (int c = known[i].from; c <= known[i].to; ++c)
            assert(!strcmp(weather_condition(c), known[i].words) && !strcmp(weather_description(c), known[i].shorter));
}

/* An answer that does not fit with its end is none, and nothing is written behind the room for it. */
static void check_room(void)
{
    static char text[1012], room[1013];
    for (size_t n = 1009; n <= 1011; ++n) {
        silence();
        memset(text, 'x', n);
        text[n] = 0;
        memset(room, 'y', sizeof room);
        body[IPWHO] = text;
        assert(http_get("https://ipwho.is/", room, 1010) == (n == 1009 ? 0 : -1));
        assert((n > 1009 || !strcmp(room, text)) && room[1010] == 'y' && room[1011] == 'y');
    }
}

/* Settings sends its reader to weather.log: what each service answered is there. */
static void check_log(void)
{
    char city[64], log[4096] = "";
    double lat, lon;
    assert(!system("rm -rf build/host/weather-sources && mkdir -p build/host/weather-sources/build") && !chdir("build/host/weather-sources"));
    silence();
    body[IPWHO] = "Forbidden";
    status = 403;
    assert(weather_geolocate(city, sizeof city, &lat, &lon) == -1);
    FILE *f = fopen("build/weather.log", "r");
    assert(f && fread(log, 1, sizeof log - 1, f) && !fclose(f) && !chdir("../../.."));
    assert(strstr(log, "ipwho.is: curl=0 HTTP=403") && strstr(log, "ipapi.co location: curl=28 HTTP=0"));
}

int main(void)
{
    check_room();
    check_log();
    check_home();
    check_search();
    check_forecast();
    check_words();
    check_blame();
    puts("Weather source checks passed");
    return 0;
}
