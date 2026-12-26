/* SPDX-License-Identifier: GPL-3.0-only */
#include "currency_fetch.h"
#include "card_settle.h"
#include <curl/curl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { REPLY_MAX = 128 * 1024 }; /* they are 4 and 13 KB */
static const char *const urls[CURRENCY_SOURCES] = {
    "https://open.er-api.com/v6/latest/USD", "https://api.frankfurter.dev/v2/rates?base=usd"};

static pthread_t thread;
static bool active; /* the UI thread's */
static int finished, cancelled; /* shared, atomic */
static enum currency_fetch outcome; /* and rates: the worker's until finished */
static CurrencyRates rates;
static char cache_path[512], log_path[512];

struct reply { char *text; size_t size; };
static size_t receive(char *data, size_t size, size_t count, void *user)
{
    struct reply *r = user;
    size_t n = size * count;
    if (n > REPLY_MAX - r->size) return 0;
    memcpy(r->text + r->size, data, n);
    r->text[r->size += n] = 0;
    return n;
}
static int progress(void *user, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
    (void)user; (void)a; (void)b; (void)c; (void)d;
    return __atomic_load_n(&cancelled, __ATOMIC_ACQUIRE);
}
static bool ask(int source, struct reply *r, char *why, size_t size)
{
    CURL *c = curl_easy_init();
    long status = 0;
    if (!c) { snprintf(why, size, "curl did not start"); return false; }
    r->size = 0;
    r->text[0] = 0;
    curl_easy_setopt(c, CURLOPT_URL, urls[source]);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "Q2Utilities/1 (+https://github.com/lampsonlnguyen/q2-utilities)");
    curl_easy_setopt(c, CURLOPT_CAINFO, "/etc/scrobble-ca.pem"); /* the player's libcurl has no list of its own */
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(c, CURLOPT_SSLVERSION, (long)CURL_SSLVERSION_TLSv1_2);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progress);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, r);
    CURLcode error = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(c);
    if (error == CURLE_OK && status == 200) return true;
    snprintf(why, size, "curl %d, HTTP %ld", (int)error, status);
    return false;
}
static void *work(void *unused)
{
    (void)unused;
    enum currency_fetch end = CURRENCY_FETCH_FAILED;
    struct reply r = {malloc(REPLY_MAX + 1), 0};
    char report[256] = "";
    for (int source = 0; r.text && source < CURRENCY_SOURCES && end != CURRENCY_FETCH_DONE; ++source) {
        char why[64] = "not a full set of rates";
        if (__atomic_load_n(&cancelled, __ATOMIC_ACQUIRE)) break;
        if (ask(source, &r, why, sizeof why) && currency_parse(source, r.text, &rates)) {
            rates.fetched = (int64_t)time(NULL);
            currency_save(cache_path, &rates); /* a full card: they serve until the tool closes */
            end = CURRENCY_FETCH_DONE;
        } else {
            size_t n = strlen(report);
            snprintf(report + n, sizeof report - n, "%s: %s\n", urls[source], why);
        }
    }
    free(r.text);
    FILE *f = *report ? fopen(log_path, "w") : NULL;
    if (f) { fputs(report, f); fclose(f); card_settle(log_path); }
    outcome = end;
    __atomic_store_n(&finished, 1, __ATOMIC_RELEASE);
    return NULL;
}

static void join(void)
{
    pthread_join(thread, NULL);
    active = false;
    curl_global_cleanup();
}
bool currency_fetch_start(const char *cache, const char *log)
{
    if (active || strlen(cache) >= sizeof cache_path || strlen(log) >= sizeof log_path) return false;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) return false;
    strcpy(cache_path, cache);
    strcpy(log_path, log);
    finished = cancelled = 0;
    if (pthread_create(&thread, NULL, work, NULL)) { curl_global_cleanup(); return false; }
    return active = true;
}
enum currency_fetch currency_fetch_poll(CurrencyRates *out)
{
    if (!active) return CURRENCY_FETCH_IDLE;
    if (!__atomic_load_n(&finished, __ATOMIC_ACQUIRE)) return CURRENCY_FETCH_BUSY;
    join();
    if (outcome == CURRENCY_FETCH_DONE) *out = rates;
    return outcome;
}
void currency_fetch_stop(void)
{
    if (!active) return;
    __atomic_store_n(&cancelled, 1, __ATOMIC_RELEASE);
    /* curl does not give up while it looks up a name, 10 to 20 s when the name servers are silent: what has not ended in
     * half a second ends with the process. */
    for (int i = 0; !__atomic_load_n(&finished, __ATOMIC_ACQUIRE); ++i) {
        if (i == 5) return;
        nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
    }
    join();
}
