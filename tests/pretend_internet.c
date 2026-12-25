/* SPDX-License-Identifier: GPL-3.0-only
 * In place of libcurl, so that tests/menu_texts.py can search for a city and nothing leaves the computer: the geocoder knows one
 * place, finds none called Nowhere, and all else cannot be reached.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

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
int curl_easy_perform(void *curl)
{
    static char place[] = "{\"results\":[{\"name\":\"Q2ville\",\"latitude\":10.5,\"longitude\":20.5,\"country\":\"Q2land\",\"admin1\":\"Q2shire\"}]}";
    static char none[] = "{}";
    char *body = strstr(url, "name=Q2ville&") ? place : strstr(url, "name=Nowhere&") ? none : NULL;
    (void)curl;
    if (!body) return 7;
    return take(body, 1, strlen(body), taker) == strlen(body) ? 0 : 23;
}
int curl_easy_getinfo(void *curl, int option, ...)
{
    va_list args;
    (void)curl, (void)option;
    va_start(args, option);
    *va_arg(args, long *) = 200;
    va_end(args);
    return 0;
}
