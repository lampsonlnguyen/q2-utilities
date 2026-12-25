/* SPDX-License-Identifier: MIT */
/* Drive the actual field and worker without threads, network access or sleeps. */
#include <assert.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include "http.h"

static int starts, requests, refuse, outcome = 1;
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
static time_t ticks = 1000;
static int fake_clock(clockid_t id, struct timespec *ts) {
    assert(id == CLOCK_MONOTONIC); /* the time of day jumps when Wi-Fi comes on */
    *ts = (struct timespec){ .tv_sec = ticks };
    return 0;
}
static int lookup(const char *query, WeatherGeoResult matches[WEATHER_GEO_MAX]);
#define clock_gettime fake_clock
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
    } else if (requests == 3) {
        assert(!strcmp(query, "Tokyo"));
    }
    if (outcome <= 0) return outcome;
    snprintf(matches[0].name, sizeof matches[0].name, "%.63s", query);
    return 1;
}

/* The City name field (bar 0) or the title bar's search, as Q2 Pod asks for them. */
static void ask(Reply *r, int bar, char *text) {
    char *field[] = { "1", "cities", "1", text }, *glass[] = { "1", "search", text };
    memset(r, 0, sizeof *r);
    handle(bar ? glass : field, bar ? 3 : 4, r);
}

/* A new lookup starts, the page waits for it without starting more, and then shows how it ended. */
static void searched(Reply *r, int bar, char *text, const char *title, const char *hint) {
    int before = starts;
    for (int i = 0; i < 3; ++i) {
        ask(r, bar, text);
        assert(starts == before + 1 && strstr(r->rows, "Searching") && !strcmp(r->message, "refresh"));
    }
    worker(NULL);
    ticks += 2; /* Q2 Pod's next look at an open page */
    ask(r, bar, text);
    assert(starts == before + 1 && strstr(r->rows, title) && strstr(r->rows, hint) && !*r->message);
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

    /* A lookup that failed is made again when the same text is asked for again, however often. */
    assert(!system("mkdir -p build/host/no-wifi/sys/class/net/wlan0 && echo down > build/host/no-wifi/sys/class/net/wlan0/operstate"));
    for (int bar = 0; bar < 2; ++bar) {
        outcome = -1;
        setenv("WEATHER_ROOT", "build/host/no-wifi", 1);
        searched(&reply, bar, "Oslo", "Could not search", "Turn on Wi-Fi to search");
        unsetenv("WEATHER_ROOT");
        searched(&reply, bar, "Oslo", "Could not search", "Try again");
        char *anew[] = { "1", "cities", "1" };
        memset(&reply, 0, sizeof reply);
        handle(anew, 3, &reply); /* it was shown: a page opened after it starts empty */
        assert(reply.count == 1 && strstr(reply.rows, "Type a place"));
        outcome = 1;
        searched(&reply, bar, "Oslo", "savecity", "Oslo");

        /* An answer is not asked for twice, also when it is that there is no such place. */
        int before = starts;
        ask(&reply, bar, "Oslo");
        assert(starts == before && strstr(reply.rows, "savecity"));
        outcome = 0;
        searched(&reply, bar, "Osloo", "No place has that name", "Check the spelling");
        ticks += 1000;
        ask(&reply, bar, "Osloo");
        assert(starts == before + 1 && strstr(reply.rows, "No place has that name"));

        /* The page was left before the failure could be shown: later it is not shown any more. */
        outcome = -1;
        ask(&reply, bar, "Bergen");
        worker(NULL);
        ticks += 10;
        outcome = 1;
        searched(&reply, bar, "Bergen", "savecity", "Bergen");
        outcome = -1;
        ask(&reply, bar, "Oslo");
        worker(NULL);
        ticks += 10;
        char *opened[] = { "1", "cities", "1" };
        before = starts;
        memset(&reply, 0, sizeof reply);
        handle(opened, 3, &reply);
        assert(starts == before && reply.count == 1 && strstr(reply.rows, "Type a place"));
    }

    /* Another text's failure is neither shown nor forgotten. */
    outcome = -1;
    start_search_once("Oslo");
    worker(NULL);
    memset(&reply, 0, sizeof reply);
    result_rows(&reply, 1, "Bergen");
    assert(!reply.count && !strcmp(rt.search, "Oslo"));
    puts("Weather city search checks passed");
    return 0;
}
