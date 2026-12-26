/* SPDX-License-Identifier: GPL-3.0-only
 * The worker that gets rates online, with a stand-in for curl: how it asks, the second source, and stopping. */
#include <assert.h>
#include <curl/curl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#undef curl_easy_setopt
#undef curl_easy_getinfo
#include "../src/currency_fetch.c"

#define CACHE "build/host/fetched-currency.txt"
#define LOG "build/host/fetched-currency-error.txt"
static enum { ANSWERS, REFUSES, NONSENSE, FLOODS, HANGS, NO_DATE } first, second;
static int asked, handles, started;
static struct { char url[128], trusted[64], agent[128]; long peer, host, version, follow, timeout; void *to;
                size_t (*write)(char *, size_t, size_t, void *); int (*progress)(void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t); long quiet; } q;
static pthread_mutex_t names = PTHREAD_MUTEX_INITIALIZER; /* held while a name server is silent */

CURLcode curl_global_init(long flags) { (void)flags; ++started; return CURLE_OK; }
void curl_global_cleanup(void) { --started; }
CURL *curl_easy_init(void) { memset(&q, 0, sizeof q); q.quiet = 1; ++handles; return (CURL *)&q; }
void curl_easy_cleanup(CURL *c) { (void)c; --handles; }
CURLcode curl_easy_setopt(CURL *c, CURLoption option, ...)
{
    (void)c;
    va_list a;
    va_start(a, option);
    if (option == CURLOPT_URL) snprintf(q.url, sizeof q.url, "%s", va_arg(a, const char *));
    else if (option == CURLOPT_CAINFO) snprintf(q.trusted, sizeof q.trusted, "%s", va_arg(a, const char *));
    else if (option == CURLOPT_USERAGENT) snprintf(q.agent, sizeof q.agent, "%s", va_arg(a, const char *));
    else if (option == CURLOPT_SSL_VERIFYPEER) q.peer = va_arg(a, long);
    else if (option == CURLOPT_SSL_VERIFYHOST) q.host = va_arg(a, long);
    else if (option == CURLOPT_SSLVERSION) q.version = va_arg(a, long);
    else if (option == CURLOPT_FOLLOWLOCATION) q.follow = va_arg(a, long);
    else if (option == CURLOPT_TIMEOUT) q.timeout = va_arg(a, long);
    else if (option == CURLOPT_NOPROGRESS) q.quiet = va_arg(a, long);
    else if (option == CURLOPT_WRITEDATA) q.to = va_arg(a, void *);
    else if (option == CURLOPT_WRITEFUNCTION) q.write = va_arg(a, size_t (*)(char *, size_t, size_t, void *));
    else if (option == CURLOPT_XFERINFOFUNCTION) q.progress = va_arg(a, int (*)(void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t));
    va_end(a);
    return CURLE_OK;
}
static char synced[2][400]; /* what was written out to the card last, and before that, by the names that they had then */
int fsync(int fd)
{
    char link[32];
    memcpy(synced[1], synced[0], sizeof *synced);
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    ssize_t n = readlink(link, synced[0], sizeof *synced - 1);
    synced[0][n > 0 ? n : 0] = 0;
    struct stat st;
    assert(!fstat(fd, &st) && (S_ISDIR(st.st_mode) || st.st_size)); /* not before it is written */
    return 0;
}
static long status;
static bool put(const char *text)
{
    size_t left = strlen(text);
    while (left) { /* in small pieces */
        size_t n = left < 100 ? left : 100;
        if (q.write((char *)text, 1, n, q.to) != n) return false;
        text += n;
        left -= n;
    }
    return true;
}
CURLcode curl_easy_perform(CURL *c)
{
    (void)c;
    int source = asked++;
    char part[128];
    assert(!strcmp(q.url, urls[source]) && !strncmp(q.url, "https://", 8) && !strcmp(q.trusted, "/etc/scrobble-ca.pem") && strstr(q.agent, "q2-utilities"));
    assert(q.peer == 1 && q.host == 2 && q.version == CURL_SSLVERSION_TLSv1_2 && !q.follow && !q.quiet && q.timeout > 0 && q.timeout <= 30);
    status = 200;
    switch (source ? second : first) {
    case REFUSES: status = 429; put("slow down"); return CURLE_OK;
    case NONSENSE: put("<html>Sign in</html>"); return CURLE_OK;
    case FLOODS: for (;;) if (!put("[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[")) { status = 0; return (CURLcode)23; }
    case HANGS: while (!q.progress(NULL, 0, 0, 0, 0)) usleep(1000);
        pthread_mutex_lock(&names); pthread_mutex_unlock(&names); /* libcurl waits for the lookup, given up or not */
        status = 0; return CURLE_ABORTED_BY_CALLBACK;
    case ANSWERS: case NO_DATE: break;
    }
    if (source) put("["); else {
        sprintf(part, "{\"result\":\"success\",\"time_last_update_unix\":%s,\"base_code\":\"USD\",\"rates\":{\"USD\":1", first == NO_DATE ? "nan" : "1797897751");
        put(part);
    }
    for (int i = 1; i < 60; ++i) {
        if (source) sprintf(part, "%s{\"date\":\"2026-12-22\",\"base\":\"USD\",\"quote\":\"%s\",\"rate\":%d}", i > 1 ? "," : "", currency_code(i), i + 1);
        else sprintf(part, ",\"%s\":%d", currency_code(i), i + 1);
        put(part);
    }
    put(source ? "]" : "}}");
    return CURLE_OK;
}
CURLcode curl_easy_getinfo(CURL *c, CURLINFO info, ...)
{
    (void)c; (void)info;
    va_list a;
    va_start(a, info);
    *va_arg(a, long *) = status;
    va_end(a);
    return CURLE_OK;
}

static CurrencyRates got;
static enum currency_fetch fetch(int one, int two)
{
    first = one; second = two;
    asked = 0;
    memset(&got, 0, sizeof got);
    unlink(CACHE);
    unlink(LOG);
    assert(currency_fetch_start(CACHE, LOG) && !currency_fetch_start(CACHE, LOG)); /* one at a time */
    enum currency_fetch state;
    while ((state = currency_fetch_poll(&got)) == CURRENCY_FETCH_BUSY) usleep(500);
    assert(currency_fetch_poll(&got) == CURRENCY_FETCH_IDLE && !handles && !started);
    return state;
}
int main(void)
{
    CurrencyRates kept;
    assert(currency_fetch_poll(&got) == CURRENCY_FETCH_IDLE);
    currency_fetch_stop();
    assert(fetch(ANSWERS, REFUSES) == CURRENCY_FETCH_DONE && asked == 1 && got.source == 0 && got.rate[1] == 2);
    assert(got.published == 1797897751 && got.fetched >= time(NULL) - 60);
    assert(currency_load(CACHE, &kept) && kept.fetched == got.fetched && kept.rate[59] == 60 && access(LOG, F_OK));
    static const int fails[] = {REFUSES, NONSENSE, FLOODS};
    for (int i = 0; i < 3; ++i) {
        assert(fetch(fails[i], ANSWERS) == CURRENCY_FETCH_DONE && asked == 2 && got.source == 1 && got.rate[1] == 2 && !access(LOG, F_OK));
        for (int j = 0; j < 3; ++j)
            assert(fetch(fails[i], fails[j]) == CURRENCY_FETCH_FAILED && asked == 2 && !got.fetched && access(CACHE, F_OK) && !access(LOG, F_OK) &&
                   !strcmp(strrchr(synced[1], '/'), "/fetched-currency-error.txt") && !strcmp(strrchr(synced[0], '/'), "/host")); /* the report before it is gone */
    }
    /* Rates with a date that is none are not saved: they would not load again, and the second service has good ones. */
    assert(fetch(NO_DATE, ANSWERS) == CURRENCY_FETCH_DONE && asked == 2 && got.source == 1 && currency_load(CACHE, &kept) && kept.source == 1 && !unlink(CACHE));
    /* Leaving does not wait for a server that says nothing, nor ask the other one. */
    first = HANGS;
    asked = 0;
    assert(currency_fetch_start(CACHE, LOG));
    while (!asked) usleep(500);
    assert(currency_fetch_poll(&got) == CURRENCY_FETCH_BUSY);
    currency_fetch_stop();
    assert(asked == 1 && !handles && !started && currency_fetch_poll(&got) == CURRENCY_FETCH_IDLE);
    /* Nor for a silent name server: the worker is left behind, and saves no rates when it wakes up. */
    asked = 0;
    pthread_mutex_lock(&names);
    assert(currency_fetch_start(CACHE, LOG));
    while (!asked) usleep(500);
    alarm(3); /* Q2 Pod kills a tool that is not gone by then */
    currency_fetch_stop();
    alarm(0);
    assert(currency_fetch_poll(&got) == CURRENCY_FETCH_BUSY);
    pthread_mutex_unlock(&names);
    while (currency_fetch_poll(&got) == CURRENCY_FETCH_BUSY) usleep(500);
    assert(asked == 1 && !handles && !started && access(CACHE, F_OK));
    assert(fetch(ANSWERS, ANSWERS) == CURRENCY_FETCH_DONE); /* and it can be asked again */
    puts("Currency fetch checks passed");
    return 0;
}
