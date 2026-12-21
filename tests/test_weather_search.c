/* SPDX-License-Identifier: MIT */
/* Drive the actual field and worker without threads, network access or sleeps. */
#include <assert.h>
#include <pthread.h>
#include <string.h>
#include "http.h"

static int starts, requests, refuse;
static void *(*worker)(void *);
static int launch(pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
    (void)attr;
    (void)arg;
    ++starts;
    if (refuse) return 1;
    *thread = (pthread_t)0;
    worker = fn;
    return 0;
}
static int detach(pthread_t thread) { (void)thread; return 0; }
static int lookup(const char *query, WeatherGeoResult matches[WEATHER_GEO_MAX]);
#define pthread_create launch
#define pthread_detach detach
#define weather_geocode_many lookup
#define main weather_main
#include "../src/weather_browse.c"
#undef main

static int lookup(const char *query, WeatherGeoResult matches[WEATHER_GEO_MAX]) {
    ++requests;
    if (requests == 1) {
        assert(!strcmp(query, "San"));
        start_search_once("San F");
        start_search_once("San Fran");
        start_search_once("San Francisco");
        assert(starts == 1 && rt.search_pending && !rt.search_count);
    } else if (requests == 2) {
        assert(!strcmp(query, "San Francisco"));
        assert(!rt.search_count && rt.search_pending);
    } else {
        assert(requests == 3 && !strcmp(query, "Tokyo"));
    }
    snprintf(matches[0].name, sizeof matches[0].name, "%.63s", query);
    return 1;
}

int main(void) {
    start_search_once("S");
    start_search_once("San"); /* edit before the worker runs */
    assert(starts == 1 && rt.search_pending);
    worker(NULL);
    assert(requests == 2 && !rt.search_pending && rt.search_count == 1);
    assert(!strcmp(rt.search_matches[0].name, "San Francisco"));
    start_search_once("San Francisco");
    assert(starts == 1);
    refuse = 1;
    start_search_once("Tokyo");
    assert(!rt.search_pending && !rt.search_count);
    refuse = 0;
    start_search_once("Tokyo");
    assert(rt.search_pending && starts == 3);
    worker(NULL);
    assert(requests == 3 && !rt.search_pending && rt.search_count == 1);
    assert(!strcmp(rt.search_matches[0].name, "Tokyo"));
    Reply reply = { 0 };
    page_cities(&reply, "1", "Tokyo");
    assert(starts == 3 && reply.count == 2);
    assert(strstr(reply.rows, "savecity") && strstr(reply.rows, "Tokyo"));
    puts("Weather city search checks passed");
    return 0;
}
