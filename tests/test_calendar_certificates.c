/* SPDX-License-Identifier: GPL-3.0-only */
/* Calendar must say which certificates to trust: the player's libcurl has no list of its own, so without one
 * every helper is refused. Nor may it follow a helper that sends it elsewhere. Runs the real request code with a stand-in for curl. */
#include <assert.h>
#include <curl/curl.h>
#include <stdio.h>
#include <string.h>
#undef curl_easy_setopt
#undef curl_easy_getinfo
#include "../src/calendar_http.c"

static char trusted[64];
static long peer, host, follow;

CURL *curl_easy_init(void) { return (CURL *)trusted; }
void curl_easy_cleanup(CURL *c) { (void)c; }
struct curl_slist *curl_slist_append(struct curl_slist *list, const char *text)
{
    (void)text;
    static struct curl_slist one;
    static char none[] = "";
    one.data = none;
    return list ? list : &one;
}
void curl_slist_free_all(struct curl_slist *list) { (void)list; }
CURLcode curl_easy_setopt(CURL *c, CURLoption option, ...)
{
    (void)c;
    va_list args;
    va_start(args, option);
    if (option == CURLOPT_CAINFO)
        snprintf(trusted, sizeof trusted, "%s", va_arg(args, const char *));
    else if (option == CURLOPT_SSL_VERIFYPEER)
        peer = va_arg(args, long);
    else if (option == CURLOPT_SSL_VERIFYHOST)
        host = va_arg(args, long);
    else if (option == CURLOPT_FOLLOWLOCATION)
        follow = va_arg(args, long);
    va_end(args);
    return CURLE_OK;
}
CURLcode curl_easy_perform(CURL *c)
{
    (void)c;
    return CURLE_OK;
}
CURLcode curl_easy_getinfo(CURL *c, CURLINFO info, ...)
{
    (void)c;
    (void)info;
    va_list args;
    va_start(args, info);
    *va_arg(args, long *) = 200;
    va_end(args);
    return CURLE_OK;
}

int main(void)
{
    /* Each of the ways Calendar asks: pairing, status and events, disconnecting. */
    static const struct { const char *endpoint, *token; int post; } asks[] = {
        {"/pair-native", NULL, 1}, {"/status", "credential", 0}, {"/disconnect", "credential", 1},
    };
    for (unsigned i = 0; i < sizeof asks / sizeof asks[0]; ++i) {
        char *body;
        trusted[0] = 0;
        peer = host = 0;
        follow = 0; /* as curl does unless told */
        assert(calendar_request("https://helper.test", asks[i].endpoint, asks[i].token, asks[i].post, &body) == 200);
        free(body);
        assert(!strcmp(trusted, "/etc/scrobble-ca.pem")); /* the firmware's list, which Weather names too */
        assert(peer == 1 && host == 2);
        assert(!follow); /* libcurl before 7.83, as the player's, sends the credential along, to http:// too (CVE-2022-27776) */
    }
    puts("Calendar certificate checks passed");
    return 0;
}
