/* SPDX-License-Identifier: MIT */
#include "../src/http.h"

#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *response;
static const char *alternate_response;
static int fail_open_meteo;
static int fail_ipwho;
static char requested_url[1024];
static size_t (*writer)(char *, size_t, size_t, void *);
static void *write_ctx;
/* The transport policy of the latest request; -1 means the option was never set. */
static long verify_peer = -1, verify_host = -1, protocols = -1, redir_protocols = -1, max_redirs = -1;

static int slow, inside, most; /* requests under way now, and the most there were at once */
static int searching;          /* the city search is about to ask */
static char order[8];          /* whose requests they were: u the update's, s the search's */

void *curl_easy_init(void) {
    int now = __atomic_add_fetch(&inside, 1, __ATOMIC_SEQ_CST);
    if (now > __atomic_load_n(&most, __ATOMIC_SEQ_CST)) __atomic_store_n(&most, now, __ATOMIC_SEQ_CST);
    return (void *)1;
}
int curl_easy_setopt(void *curl, int option, ...) {
    (void)curl;
    va_list ap;
    va_start(ap, option);
    if (option == 10002)
        snprintf(requested_url, sizeof requested_url, "%s", va_arg(ap, const char *));
    else if (option == 20011)
        writer = va_arg(ap, size_t(*)(char *, size_t, size_t, void *));
    else if (option == 10001)
        write_ctx = va_arg(ap, void *);
    else if (option == 10018 || option == 10065)
        (void)va_arg(ap, const char *);
    else {
        long value = va_arg(ap, long);
        if (option == 64) verify_peer = value;           /* CURLOPT_SSL_VERIFYPEER */
        else if (option == 81) verify_host = value;      /* CURLOPT_SSL_VERIFYHOST */
        else if (option == 181) protocols = value;       /* CURLOPT_PROTOCOLS */
        else if (option == 182) redir_protocols = value; /* CURLOPT_REDIR_PROTOCOLS */
        else if (option == 68) max_redirs = value;       /* CURLOPT_MAXREDIRS */
    }
    va_end(ap);
    return 0;
}
int curl_easy_perform(void *curl) {
    (void)curl;
    if (slow) {
        __atomic_store_n(&order[strlen(order)], strstr(requested_url, "geocoding") ? 's' : 'u', __ATOMIC_SEQ_CST);
        while (!__atomic_load_n(&searching, __ATOMIC_SEQ_CST)) usleep(1000);
        return usleep(100000), 6;
    }
    if (fail_open_meteo && strstr(requested_url, "api.open-meteo.com")) return 28;
    if (fail_ipwho && strstr(requested_url, "ipwho.is")) return 6;
    const char *selected = strstr(requested_url, "api.met.no") ? alternate_response : response;
    if (!selected) return 6;
    return writer((char *)selected, 1, strlen(selected), write_ctx) == strlen(selected) ? 0 : 23;
}
int curl_easy_getinfo(void *curl, int option, ...) {
    (void)curl;
    assert(option == 0x200002);
    va_list ap;
    va_start(ap, option);
    long *status = va_arg(ap, long *);
    *status = 200;
    va_end(ap);
    return 0;
}
void curl_easy_cleanup(void *curl) {
    (void)curl;
    __atomic_sub_fetch(&inside, 1, __ATOMIC_SEQ_CST);
}
static void *ask(void *url) {
    char body[64];
    if (strstr(url, "geocoding")) __atomic_store_n(&searching, 1, __ATOMIC_SEQ_CST);
    for (int i = 0; i < 2; ++i) assert(http_get(url, body, sizeof body) == -1);
    return NULL;
}

static const char *complete = "{\"latitude\":33.77,\"longitude\":-117.94,"
                              "\"current\":{\"time\":\"2026-11-18T22:00\",\"temperature_2m\":21.8,"
                              "\"relative_humidity_2m\":63,\"weather_code\":3},"
                              "\"daily\":{\"time\":[\"2026-11-18\",\"2026-11-19\",\"2026-11-20\","
                              "\"2026-11-21\",\"2026-11-22\",\"2026-11-23\",\"2026-11-24\"],"
                              "\"temperature_2m_max\":[24,25,24,23,25,26,24],"
                              "\"temperature_2m_min\":[14,14,13,12,13,14,12],"
                              "\"precipitation_probability_max\":[null,10,20,15,5,0,0],"
                              "\"weather_code\":[3,3,61,61,2,1,0]}}";

int main(void) {
    int temp = 0, humidity = 0, weather_code = 0, highs[7], lows[7], rain[7], codes[7];
    long updated = 0;
    char dates[7][11] = { { 0 } };
    response = complete;
    assert(weather_request(33.77, -117.94, &temp, &humidity, &weather_code, &updated, dates, highs,
                           lows, rain, codes, 7) == 0);
    assert(temp == 22 && humidity == 63 && weather_code == 3);
    assert(rain[0] == -1 && rain[1] == 10);
    assert(!strcmp(dates[6], "2026-11-24") && highs[3] == 23);
    assert(strstr(requested_url, "precipitation_probability_max"));
    /* Every request verifies the server and may only follow a few redirects, and only to HTTPS
     * (CURLPROTO_HTTPS is 2): an https:// URL must not be turned into plain http:// by a reply. */
    assert(verify_peer == 1 && verify_host == 2);
    assert(protocols == 2 && redir_protocols == 2);
    assert(max_redirs >= 1 && max_redirs <= 5);

    response = "{\"current\":{\"temperature_2m\":18.2,"
               "\"relative_humidity_2m\":65,\"weather_code\":1}}";
    assert(weather_request(33.77, -117.94, &temp, &humidity, &weather_code, &updated, dates, highs,
                           lows, rain, codes, 7) == 1);
    assert(temp == 18 && humidity == 65 && weather_code == 1);
    response = "{\"error\":true,\"reason\":\"invalid response\"}";
    assert(weather_request(33.77, -117.94, &temp, &humidity, &weather_code, &updated, dates, highs,
                           lows, rain, codes, 7) == -1);
    /* Invalid current conditions must not be reported as a successful update. */
    const char *bad[] = {
        "{\"current\":{\"temperature_2m\":201,\"relative_humidity_2m\":10,\"weather_code\":3}}",
        "{\"current\":{\"temperature_2m\":12,\"relative_humidity_2m\":101,\"weather_code\":3}}",
        "{\"current\":{\"temperature_2m\":12,\"relative_humidity_2m\":10,\"weather_code\":100}}",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        response = bad[i];
        assert(weather_request(1, 2, &temp, &humidity, &weather_code, &updated, dates, highs,
                               lows, rain, codes, 7) == -1);
    }
    /* Missing temperatures aren't -1 C. Null rain remains supported above. */
    char partial[1024];
    snprintf(partial, sizeof partial, "%s", complete);
    char *first_high = strstr(partial, "[24,25,24");
    assert(first_high);
    memmove(first_high + 5, first_high + 3, strlen(first_high + 3) + 1);
    memcpy(first_high + 1, "null", 4);
    response = partial;
    assert(weather_request(1, 2, &temp, &humidity, &weather_code, &updated, dates, highs,
                           lows, rain, codes, 7) == 1 && temp == 22);

    /* If Open-Meteo is unreachable, use the independent MET Norway
     * timeseries API instead of inventing a forecast. */
    char met[16000];
    size_t offset = 0;
    offset +=
        (size_t)snprintf(met + offset, sizeof met - offset, "{\"properties\":{\"timeseries\":[");
    for (int i = 0; i < 7; ++i) {
        offset += (size_t)snprintf(met + offset, sizeof met - offset,
                                   "%s{\"time\":\"2026-11-%02dT12:00:00Z\","
                                   "\"data\":{\"instant\":{\"details\":{"
                                   "\"air_temperature\":%d,\"relative_humidity\":60,"
                                   "\"cloud_area_fraction\":50}},"
                                   "\"next_1_hours\":{\"summary\":{"
                                   "\"symbol_code\":\"partlycloudy_day\"}}}}",
                                   i ? "," : "", 18 + i, 19 + i);
    }
    snprintf(met + offset, sizeof met - offset, "]}}");
    alternate_response = met;
    fail_open_meteo = 1;
    assert(weather_request(33.77, -117.94, &temp, &humidity, &weather_code, &updated, dates, highs,
                           lows, rain, codes, 7) == 0);
    assert(strstr(requested_url, "api.met.no"));
    assert(temp == 19 && humidity == 60 && highs[6] == 25 && rain[0] == -1);
    char *reading = strstr(met, "\"air_temperature\":19");
    assert(reading);
    char *value = strchr(reading, ':') + 1;
    memmove(value + 3, value + 2, strlen(value + 2) + 1);
    memcpy(value, "201", 3);
    /* A bad first sample cannot become the current temperature. */
    assert(weather_request(1, 2, &temp, &humidity, &weather_code, &updated, dates, highs,
                           lows, rain, codes, 7) == -1);
    fail_open_meteo = 0;
    response = "{\"current\":{\"temperature_2m\":18,\"relative_humidity_2m\":65,\"weather_code\":1}}";
    assert(weather_request(1, 2, &temp, &humidity, &weather_code, &updated, dates, highs,
                           lows, rain, codes, 7) == 1 && temp == 18 && humidity == 65);
    alternate_response = NULL;

    /* If IPWhois fails, ipapi.co can supply a matching city and coordinates. */
    char city[64] = { 0 };
    double lat = 0, lon = 0;
    response = "{\"city\":\"Westminster\","
               "\"latitude\":33.759,\"longitude\":-117.987}";
    fail_ipwho = 1;
    assert(weather_geolocate(city, sizeof city, &lat, &lon) == 0);
    assert(!strcmp(city, "Westminster") && lat > 33 && lon < -117);
    assert(strstr(requested_url, "ipapi.co/json/"));
    fail_ipwho = 0;

    /* A fallback result is complete in itself: nothing an earlier use left in the array (a partly
     * parsed Open-Meteo reply fills it before failing) may survive in a field Nominatim has no value for. */
    response = "[{\"display_name\":\"Elsewhere, Region\",\"lat\":\"10\",\"lon\":\"20\"}]";
    fail_open_meteo = 1;
    WeatherGeoResult stale[WEATHER_GEO_MAX] = { 0 };
    snprintf(stale[0].country, sizeof stale[0].country, "Leftover");
    assert(weather_geocode_many("Elsewhere", stale) == 1);
    assert(!strcmp(stale[0].name, "Elsewhere") && !stale[0].country[0]);
    fail_open_meteo = 0;

    /* City search remains available when Open-Meteo geocoding fails. */
    response = "[{\"display_name\":\"Westminster, California, United States\","
               "\"lat\":\"33.759\",\"lon\":\"-117.987\"}]";
    fail_open_meteo = 1;
    WeatherGeoResult osm[WEATHER_GEO_MAX] = { 0 };
    assert(weather_geocode_many("Westminster", osm) == 1);
    assert(strstr(requested_url, "nominatim.openstreetmap.org"));
    assert(!strcmp(osm[0].name, "Westminster"));
    fail_open_meteo = 0;

    /* Each Nominatim result object is copied into a 4096-byte buffer with its terminator: the
     * largest object that fits (4095 bytes, braces included) is read, and a 4096-byte one is
     * refused instead of being terminated one byte past the buffer. */
    static const char head[] =
        "{\"display_name\":\"Boundary Town, Test\",\"lat\":\"10\",\"lon\":\"20\",\"pad\":\"";
    for (size_t size = 4095; size <= 4096; ++size) {
        char *body = malloc(size + 3);
        assert(body);
        size_t head_length = strlen(head);
        body[0] = '[';
        memcpy(body + 1, head, head_length);
        memset(body + 1 + head_length, 'A', size - head_length - 2);
        memcpy(body + size - 1, "\"}", 2);
        body[size + 1] = ']';
        body[size + 2] = 0;
        response = body;
        fail_open_meteo = 1;
        int found = weather_geocode_many("Boundary", osm);
        fail_open_meteo = 0;
        if (size == 4095)
            assert(found == 1 && !strcmp(osm[0].name, "Boundary Town"));
        else
            assert(found == -1);
        free(body);
        response = NULL;
    }

    /* Multiple same-name cities must remain distinct. */
    WeatherGeoResult cities[WEATHER_GEO_MAX] = { 0 };
    const char *ambiguous = "{\"results\":["
                            "{\"name\":\"Westminster\",\"latitude\":33.759,\"longitude\":-117.987,"
                            "\"admin1\":\"California\",\"country\":\"United States\"},"
                            "{\"name\":\"Westminster\",\"latitude\":39.836,\"longitude\":-105.037,"
                            "\"admin1\":\"Colorado\",\"country\":\"United States\"},"
                            "{\"name\":\"Westminster\",\"latitude\":51.498,\"longitude\":-0.133,"
                            "\"admin1\":\"England\",\"country\":\"United Kingdom\"}]}";
    assert(weather_geocode_parse(ambiguous, cities) == 3);
    assert(!strcmp(cities[0].region, "California"));
    assert(!strcmp(cities[1].region, "Colorado"));
    assert(!strcmp(cities[2].country, "United Kingdom"));
    assert(cities[0].latitude != cities[1].latitude);
    response = ambiguous;
    assert(weather_geocode_many("Westminster", cities) == 3);
    assert(strstr(requested_url, "count=8"));

    /* An Open-Meteo object is copied into 32768 bytes with its terminator: one of 32767 is read and one of 32768 is
     * refused. So is one without its end, although all that is asked for is in it. */
    for (size_t size = 32767; size <= 32768; ++size) {
        char reply[32800] = "{\"results\":[{\"name\":\"Long Town\",\"latitude\":10,\"longitude\":20,";
        memset(reply + strlen(reply), ' ', sizeof reply - strlen(reply));
        strcpy(reply + 12 + size - 1, "}]}"); /* the object starts after 12 bytes */
        assert(weather_geocode_parse(reply, cities) == (size == 32767 ? 1 : -1));
    }
    assert(weather_geocode_parse("{\"results\":[{\"name\":\"Cut Town\",\"latitude\":10,\"longitude\":20,", cities) == -1);

    /* A question is encoded into 256 bytes with its terminator, and a comma takes three of them. */
    static const struct { int letters; const char *last; int found; } questions[] = {
        { 252, ",", 3 }, { 253, ",", -1 }, { 255, "", 3 }, { 255, "a", -1 }, { 255, " ", -1 }
    };
    for (size_t i = 0; i < sizeof questions / sizeof questions[0]; ++i) {
        char question[300];
        memset(question, 'a', sizeof question);
        strcpy(question + questions[i].letters, questions[i].last);
        assert(weather_geocode_many(question, cities) == questions[i].found);
    }
    assert(weather_geocode_parse("{\"results\":[]}", cities) == 0);
    assert(weather_geocode_parse("{\"results\":[{\"name\":\"Fake\","
                                 "\"latitude\":900,\"longitude\":0}]}",
                                 cities) == -1);

    /* A reply that ends right after a key must not be searched past its terminator. The bytes
     * after the NUL below are a valid "results" array: finding it means the scan left the string. */
    static const char cut[] = "{\"results\"\0\"results\":[{\"name\":\"Beyond\","
                              "\"latitude\":10,\"longitude\":20}]}";
    assert(weather_geocode_parse(cut, cities) == 0);

    /* An update and a city search, each on its own thread: the library never has two of their requests at once, and the
     * search is next after the one under way, not after all of the update's. */
    pthread_t update, search;
    slow = 1;
    assert(!pthread_create(&update, NULL, ask, "https://api.open-meteo.com/v1/forecast"));
    while (!__atomic_load_n(&order[0], __ATOMIC_SEQ_CST)) usleep(1000);
    assert(!pthread_create(&search, NULL, ask, "https://geocoding-api.open-meteo.com/v1/search"));
    assert(!pthread_join(update, NULL) && !pthread_join(search, NULL));
    assert(most == 1 && !inside && !strcmp(order, "usus"));
    puts("Open-Meteo parser tests passed");
    return 0;
}
