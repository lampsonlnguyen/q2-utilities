/* SPDX-License-Identifier: MIT */
/* Weather and Calendar ask for TLS 1.2 or newer: the player's older libcurl accepts TLS 1.0 unless told.
 * Weather also names the certificates to trust, as test_calendar_certificates.c checks for Calendar, and the time a
 * request may take.
 * Runs both real request functions, built as for the player (no HOST), with a stand-in for curl, whose options
 * are numbers here as in http.c. */
#include <assert.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/calendar_http.h"

int http_get(const char *url, char *body, size_t capacity);

enum { TIMEOUT = 13, SSLVERSION = 32, VERIFYPEER = 64, CONNECTTIMEOUT = 78, VERIFYHOST = 81, WRITEDATA = 10001, CAINFO = 10065, WRITEFUNCTION = 20011,
       TLS_1_2 = 6 };

static char trusted[64];
static long minimum, peer, host, whole, connecting;
static size_t (*writer)(char *, size_t, size_t, void *);
static void *writer_data;

void *curl_easy_init(void) { return &minimum; }
void curl_easy_cleanup(void *c) { (void)c; }
void *curl_slist_append(void *list, const char *text)
{
    (void)list;
    (void)text;
    return &minimum;
}
void curl_slist_free_all(void *list) { (void)list; }
int curl_easy_setopt(void *c, int option, ...)
{
    (void)c;
    va_list args;
    va_start(args, option);
    if (option == SSLVERSION)
        minimum = va_arg(args, long);
    else if (option == VERIFYPEER)
        peer = va_arg(args, long);
    else if (option == VERIFYHOST)
        host = va_arg(args, long);
    else if (option == TIMEOUT)
        whole = va_arg(args, long);
    else if (option == CONNECTTIMEOUT)
        connecting = va_arg(args, long);
    else if (option == CAINFO)
        snprintf(trusted, sizeof trusted, "%s", va_arg(args, const char *));
    else if (option == WRITEFUNCTION)
        writer = va_arg(args, size_t (*)(char *, size_t, size_t, void *));
    else if (option == WRITEDATA)
        writer_data = va_arg(args, void *);
    va_end(args);
    return 0;
}
int curl_easy_perform(void *c)
{
    (void)c;
    char ok[] = "ok";
    return writer(ok, 1, 2, writer_data) != 2;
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

int main(void)
{
    char text[16], *body;
    assert(!http_get("https://weather.test/", text, sizeof text));
    assert(minimum == TLS_1_2);
    /* The player's libcurl has no list of its own: without the firmware's, every request fails. */
    assert(!strcmp(trusted, "/etc/scrobble-ca.pem"));
    assert(peer == 1 && host == 2);
    /* curl has no limit of its own, and every other request of Weather waits until this one ends. */
    assert(whole > 0 && whole <= 30 && connecting > 0 && connecting <= whole);
    minimum = 0;
    assert(calendar_request("https://helper.test", "/pair-native", NULL, 1, &body) == 200);
    free(body);
    assert(minimum == TLS_1_2);
    puts("Minimum TLS version checks passed");
    return 0;
}
