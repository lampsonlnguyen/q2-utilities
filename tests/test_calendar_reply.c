/* SPDX-License-Identifier: GPL-3.0-only */
/* The calendar reply is read as text, so a NUL inside an event title must not hide the events after it.
 * Runs the real request code with a stand-in for curl. */
#include <assert.h>
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef curl_easy_setopt
#undef curl_easy_getinfo
#include "../src/calendar_http.c"

#define LIMIT (1024u * 1024u)

static const char *answer;
static size_t answer_size, piece;
static curl_write_callback writer;
static void *writer_data;

CURL *curl_easy_init(void) { return (CURL *)&answer; }
void curl_easy_cleanup(CURL *c) { (void)c; }
struct curl_slist *curl_slist_append(struct curl_slist *list, const char *text) { (void)text; return list; }
void curl_slist_free_all(struct curl_slist *list) { (void)list; }
CURLcode curl_easy_setopt(CURL *c, CURLoption option, ...)
{
    (void)c;
    va_list args;
    va_start(args, option);
    if (option == CURLOPT_WRITEFUNCTION)
        writer = va_arg(args, curl_write_callback);
    else if (option == CURLOPT_WRITEDATA)
        writer_data = va_arg(args, void *);
    va_end(args);
    return CURLE_OK;
}
CURLcode curl_easy_perform(CURL *c)
{
    (void)c;
    for (size_t at = 0; at < answer_size;) {
        size_t n = answer_size - at < piece ? answer_size - at : piece;
        char *copy = malloc(n); /* exactly as long as said, for the sanitizer */
        assert(copy);
        memcpy(copy, answer + at, n);
        size_t taken = writer(copy, 1, n, writer_data);
        free(copy);
        if (taken != n)
            return CURLE_WRITE_ERROR;
        at += n;
    }
    return CURLE_OK;
}
CURLcode curl_easy_getinfo(CURL *c, CURLINFO info, ...)
{
    (void)c;
    va_list args;
    va_start(args, info);
    *va_arg(args, long *) = 200;
    va_end(args);
    return CURLE_OK;
}

static int fetch(const char *text, size_t size, size_t pieces, char **body)
{
    answer = text;
    answer_size = size;
    piece = pieces;
    return calendar_request("https://helper.test", "/events-native", NULL, 0, body);
}

int main(void)
{
    static const char events[] = "Q2CAL/1\n2026-01-01\t2026-01-01\tAll day\tNew\0Year\n2026-01-02\t2026-01-02\tAll day\tDentist\n";
    static const char shown[] = "Q2CAL/1\n2026-01-01\t2026-01-01\tAll day\tNew Year\n2026-01-02\t2026-01-02\tAll day\tDentist\n";
    static const char edges[] = "\0a\0\0b\0";
    char *body;
    for (size_t pieces = 1; pieces <= sizeof events; ++pieces) {
        assert(fetch(events, sizeof events - 1, pieces, &body) == 200 && !strcmp(body, shown));
        free(body);
        assert(fetch(shown, sizeof shown - 1, pieces, &body) == 200 && !strcmp(body, shown));
        free(body);
        assert(fetch(edges, sizeof edges - 1, pieces, &body) == 200 && !strcmp(body, " a  b "));
        free(body);
    }

    /* The size limit still holds, for a reply of nothing but NULs too. */
    char *large = calloc(LIMIT + 1, 1);
    assert(large);
    assert(fetch(large, LIMIT, 16384, &body) == 200 && strlen(body) == LIMIT);
    free(body);
    assert(fetch(large, LIMIT + 1, 16384, &body) == 0 && !body);
    free(large);

    assert(fetch("", 0, 1, &body) == 200 && !body);
    puts("Calendar reply checks passed");
    return 0;
}
