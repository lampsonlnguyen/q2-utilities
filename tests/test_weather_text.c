/* SPDX-License-Identifier: MIT */
/* Everything Weather sends the firmware is valid UTF-8, whatever a service answered and wherever a long name was
 * cut, and valid text of any language arrives as it was.
 * Runs the real search and page code with a stand-in for curl. */
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int curl_global_init(long flags);
#define main worker_main
#include "../src/weather_browse.c"
#undef main

static char said[2048];
static bool backup; /* asked OpenStreetMap, not Open-Meteo */
static size_t (*writer)(char *, size_t, size_t, void *);
static void *writer_data;

int curl_global_init(long flags) { return flags != 3; }
void *curl_easy_init(void) { return said; }
void curl_easy_cleanup(void *c) { (void)c; }
int curl_easy_setopt(void *c, int option, ...)
{
    (void)c;
    va_list args;
    va_start(args, option);
    if (option == 10002) /* URL */
        backup = strstr(va_arg(args, const char *), "openstreetmap") != NULL;
    else if (option == 20011) /* WRITEFUNCTION */
        writer = va_arg(args, size_t (*)(char *, size_t, size_t, void *));
    else if (option == 10001) /* WRITEDATA */
        writer_data = va_arg(args, void *);
    va_end(args);
    return 0;
}
/* Open-Meteo cannot be reached, so OpenStreetMap's answer is used. */
int curl_easy_perform(void *c)
{
    (void)c;
    return !backup || writer(said, 1, strlen(said), writer_data) != strlen(said);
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

/* RFC 3629, by the characters' numbers rather than by their bytes. */
static bool valid(const char *text)
{
    static const unsigned least[] = {0, 0x80, 0x800, 0x10000};
    for (const unsigned char *s = (const unsigned char *)text; *s;) {
        int more = *s < 0x80 ? 0 : *s >> 5 == 6 ? 1 : *s >> 4 == 14 ? 2 : *s >> 3 == 30 ? 3 : -1;
        if (more < 0)
            return false;
        unsigned number = more ? *s & (0x3fu >> more) : *s;
        ++s;
        for (int i = 0; i < more; ++i, ++s) {
            if (*s >> 6 != 2)
                return false;
            number = number << 6 | (*s & 63u);
        }
        if (number < least[more] || number > 0x10ffff || (number >= 0xd800 && number < 0xe000))
            return false;
    }
    return true;
}

/* What the firmware is sent for text. */
static const char *sent(const char *text)
{
    static char out[512];
    assert(escape(out, sizeof out, text) == (int)strlen(out));
    return out;
}

static void every_sequence(void)
{
    static const unsigned char ends[] = {0x01, 0x7f, 0x80, 0x8f, 0x90, 0x9f, 0xa0, 0xbf, 0xc0, 0xff};
    unsigned kept = 0;
    for (unsigned a = 1; a < 256; ++a)
        for (unsigned b = 1; b < 256; ++b)
            for (unsigned c = 0; c < sizeof ends; ++c)
                for (unsigned d = 0; d < sizeof ends; ++d) {
                    const char text[] = {'<', (char)a, (char)b, (char)ends[c], (char)ends[d], '>', 0};
                    if (strpbrk(text, "%\t\r\n"))
                        continue;
                    const char *out = sent(text);
                    assert(valid(out) && out[0] == '<' && out[strlen(out) - 1] == '>');
                    if (valid(text)) {
                        assert(!strcmp(out, text));
                        ++kept;
                    }
                }
    assert(kept > 100000); /* the loop did meet valid text of every length */
}

static void known_text(void)
{
    static const char *const same[] = {
        "", "Oslo", "S\xc3\xa3o Paulo", "\xe4\xba\xac\xe9\x83\xbd\xe5\xb8\x82", "\xe0\xb9\x80\xe0\xb8\x8a\xe0\xb8\xb5\xe0\xb8\xa2\xe0\xb8\x87",
        "\xd8\xa7\xd9\x84\xd8\xb1\xd9\x8a\xd8\xa7\xd8\xb6", "\xf0\x9f\x8c\xa7 \xf4\x8f\xbf\xbf", "Hawai\xca\xbbi 'n \"so\"",
    };
    for (unsigned i = 0; i < sizeof same / sizeof same[0]; ++i)
        assert(!strcmp(sent(same[i]), same[i]));
    assert(!strcmp(sent("5%\tof\xc3\xa9\n"), "5%25%09of\xc3\xa9%0A"));
    assert(!strcmp(sent("Caf\xc3"), "Caf"));                   /* cut inside a character */
    assert(!strcmp(sent("\xe4\xba, Japan"), ", Japan"));       /* and followed by more */
    assert(!strcmp(sent("Caf\xe9 X"), "Caf X"));               /* another encoding */
    assert(!strcmp(sent("a\xc3%b"), "a%25b"));                 /* the next byte keeps its own meaning */
    assert(!strcmp(sent("a\xe4\xba\tb"), "a%09b"));

    char tight[6];
    assert(escape(tight, 6, "caf\xc3\xa9") == 5 && !strcmp(tight, "caf\xc3\xa9"));
    assert(escape(tight, 5, "caf\xc3\xa9") == -1);             /* never half of it */
    assert(escape(tight, 4, "a%") == -1);
}

/* A town whose OpenStreetMap address is longer than its row, in letters of three bytes, moved along a byte at a time. */
static void long_names(void)
{
    const char town[] = "\xe0\xb9\x80\xe0\xb8\x8a\xe0\xb8\xb5\xe0\xb8\xa2\xe0\xb8\x87\xe0\xb9\x83\xe0\xb8\xab\xe0\xb8\xa1\xe0\xb9\x88";
    int split = 0;
    for (int shift = 0; shift < 3; ++shift) {
        Reply page = {0};
        memset(&rt, 0, sizeof rt);
        snprintf(said, sizeof said, "[{\"display_name\":\"%.*s%s%s%s, %s\",\"lat\":\"18.79\",\"lon\":\"98.98\"}]",
                 shift, "xy", town, town, town, town);
        rt.search_count = weather_geocode_many("town", rt.search_matches);
        assert(rt.search_count == 1);
        snprintf(rt.search, sizeof rt.search, "town");
        split += !valid(rt.search_matches[0].region);
        result_rows(&page, 1, "town");
        assert(page.count == 1 && valid(page.rows));
        assert(strstr(page.rows, town) && strstr(page.rows, "1 18.790000 98.980000"));
    }
    assert(split == 2); /* two of the three were cut inside a letter */
}

int main(void)
{
    every_sequence();
    known_text();
    long_names();
    puts("Weather text checks passed");
    return 0;
}
