/* SPDX-License-Identifier: GPL-3.0-only
 * Currency rates without a network: replies good and bad, the cache, and how amounts read. The rates are made up. */
#include "currency.h"
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ROOT "build/host/currency"
static char reply[65536];
static int no_sync; /* the card refuses what was written */
static char synced[2][400] = { "/", "/" }; /* what was written out to the card last, and before that, by the names that they had then */
int fsync(int fd)
{
    char link[32];
    memcpy(synced[1], synced[0], sizeof *synced);
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    ssize_t n = readlink(link, synced[0], sizeof *synced - 1);
    synced[0][n > 0 ? n : 0] = 0;
    return no_sync ? errno = EIO, -1 : 0;
}
/* The new file was renamed, then written out under its own name, then its folder: before that, FAT has the old one for half
 * a minute, and a power cut brings it back or leaves a name without a file. */
static bool settled(const char *file, const char *folder)
{
    bool ok = !strcmp(strrchr(synced[1], '/') + 1, file) && !strcmp(strrchr(synced[0], '/') + 1, folder);
    if (!ok) fprintf(stderr, "written out last: %s, %s\n", synced[1], synced[0]);
    synced[0][1] = synced[1][1] = 0;
    return ok;
}
static double made_up(int i) { return i ? .5 + i * 3.25 : 1; }

static const char *er_api(int count, const char *last)
{
    int n = sprintf(reply, "{\"result\":\"success\",\"provider\":\"https://www.exchangerate-api.com\",\"time_last_update_unix\":1797897751,"
                    "\"time_last_update_utc\":\"Tue, 22 Dec 2026 00:02:31 +0000\",\"time_eol_unix\":0,\"base_code\":\"USD\",\"rates\":{\"USD\":1");
    for (int i = 1; i < count; ++i) n += sprintf(reply + n, ",\"%s\":%.6g", currency_code(i), made_up(i));
    sprintf(reply + n, "%s", last);
    return reply;
}
static const char *frankfurter(int count, const char *last)
{
    int n = sprintf(reply, "[");
    for (int i = 1; i < count; ++i)
        n += sprintf(reply + n, "%s{\"date\":\"2026-12-%d\",\"base\":\"USD\",\"quote\":\"%s\",\"rate\":%.6g}", i > 1 ? "," : "", 20 + i % 3, currency_code(i), made_up(i));
    sprintf(reply + n, "%s", last);
    return reply;
}
static CurrencyRates rates;
static void good(int source, const char *text, int count)
{
    memset(&rates, 0x55, sizeof rates);
    assert(currency_parse(source, text, &rates) && rates.source == source && rates.fetched == rates.published);
    for (int i = 0; i < currency_count(); ++i)
        assert(i < count ? fabs(rates.rate[i] - made_up(i)) < 1e-3 : rates.rate[i] == 0);
}
static void bad(int source, const char *text)
{
    CurrencyRates before = rates;
    assert(!currency_parse(source, text, &rates) && !memcmp(&before, &rates, sizeof rates));
}
/* A good reply with a part of it replaced. */
static const char *but(const char *text, const char *from, const char *to)
{
    static char changed[65536];
    const char *at = strstr(text, from);
    assert(at);
    sprintf(changed, "%.*s%s%s", (int)(at - text), text, to, at + strlen(from));
    return changed;
}
static void check_list(void)
{
    assert(currency_count() > 140 && currency_count() <= CURRENCY_LIMIT);
    assert(!currency_find("USD") && currency_find("EUR") == 1 && currency_find("XXX") < 0 && currency_find("") < 0);
    for (int i = 0; i < currency_count(); ++i) {
        assert(strlen(currency_code(i)) == 3 && currency_find(currency_code(i)) == i);
        for (int j = 0; j < i; ++j) assert(strcmp(currency_name(i), currency_name(j)));
        if (i > 20) assert(strcasecmp(currency_name(i - 1), currency_name(i)) < 0); /* by name, after the common ones */
    }
}
static void check_replies(void)
{
    int all = currency_count(), er = CURRENCY_EXCHANGERATE_API, fr = CURRENCY_FRANKFURTER;
    good(er, er_api(all, "}}"), all);
    assert(rates.published == 1797897751);
    good(er, er_api(40, ",\"XDR\":0.7,\"QQQQ\":4}}"), 40);
    good(er, er_api(40, " , \"ZWG\" : -3 , \"YER\":0,\"ZMW\":1e99 } }"), 40); /* no rates */
    bad(er, er_api(20, "}}"));
    bad(er, er_api(40, ""));
    bad(er, er_api(40, ",\"ZWG\":"));
    bad(er, er_api(40, ",\"ZWG\":\"3\"}}"));
    bad(er, er_api(40, ",\"ZW"));
    bad(er, but(er_api(40, "}}"), "success", "error"));
    bad(er, but(er_api(40, "}}"), "\"base_code\":\"USD", "\"base_code\":\"EUR"));
    bad(er, but(er_api(40, "}}"), "\"USD\":1,", "\"USD\":2,"));
    bad(er, but(er_api(40, "}}"), "\"EUR\"", "\"EUX\""));
    bad(er, but(er_api(40, "}}"), "1797897751", "0"));
    bad(er, but(er_api(40, "}}"), "1797897751", "nan")); /* a number to strtod, and neither too early nor too late */
    bad(er, but(er_api(40, "}}"), "1797897751", "999999999"));
    good(er, but(er_api(40, "}}"), "1797897751", "1000000000"), 40);
    good(er, but(er_api(40, "}}"), "1797897751", "100000000000"), 40);
    bad(er, but(er_api(40, "}}"), "1797897751", "100000000001"));
    bad(er, "");
    bad(er, "<html>Sign in to this Wi-Fi network</html>");
    bad(er, "{\"result\":\"error\",\"error-type\":\"unsupported-code\"}");
    good(fr, frankfurter(all, "]"), all);
    assert(rates.published == 1797897600); /* 22 December 2026, the latest */
    good(fr, frankfurter(40, ",{\"date\":\"2026-12-23\",\"base\":\"USD\",\"quote\":\"BTC\",\"rate\":0.00001}]"), 40);
    assert(rates.published == 1797897600);
    bad(fr, frankfurter(20, "]"));
    bad(fr, frankfurter(40, ""));
    bad(fr, frankfurter(40, ",{\"date\""));
    bad(fr, frankfurter(40, ",{\"date\":\"soon\",\"base\":\"USD\",\"quote\":\"ZWG\",\"rate\":2}]"));
    static const char *const dates[] = { "1999-12-31", "2026-00-21", "2026-13-21", "2026-12-00", "2026-12-32" };
    for (unsigned i = 0; i < sizeof dates / sizeof *dates; ++i) bad(fr, but(frankfurter(40, "]"), "2026-12-21", dates[i]));
    good(fr, but(frankfurter(40, "]"), "2026-12-21", "2000-01-31"), 40);
    bad(fr, but(frankfurter(40, "]"), "\"USD\"", "\"EUR\""));
    bad(fr, "[]");
    bad(fr, er_api(40, "}}"));
    bad(er, frankfurter(40, "]"));
    /* Cut short or damaged anywhere, a reply is refused or sound; it is never read past its end. */
    for (int source = 0; source < 2; ++source) {
        char whole[8192];
        strcpy(whole, source ? frankfurter(40, "]") : er_api(40, "}}"));
        size_t length = strlen(whole);
        for (size_t i = 0; i < length; ++i) {
            char *part = malloc(i + 1);
            memcpy(part, whole, i);
            part[i] = 0;
            CurrencyRates out;
            assert(!currency_parse(source, part, &out) || i >= length - 1);
            free(part);
            char *damaged = strdup(whole);
            damaged[i] = "\"{}[],:9x"[i % 9];
            if (currency_parse(source, damaged, &out))
                for (int c = 0; c < currency_count(); ++c) assert(out.rate[c] >= 0 && isfinite(out.rate[c]));
            free(damaged);
        }
    }
}
static void check_age(void)
{
    CurrencyRates r = {0};
    assert(currency_stale(&r, 1797897751));
    r.published = 1797897751;
    r.fetched = r.published + 3600;
    assert(!currency_stale(&r, r.fetched) && !currency_stale(&r, r.published + 86400) && currency_stale(&r, r.published + 90000));
    r.fetched = r.published + 90000; /* a weekend: nothing newer was out */
    assert(!currency_stale(&r, r.fetched + 60) && currency_stale(&r, r.fetched + 3600));
    assert(currency_stale(&r, 1000)); /* the clock was set back */
    r.published = r.fetched + 400 * 86400; /* a wrong date: asked again a day later, not in 400 */
    assert(!currency_stale(&r, r.fetched + 3600) && !currency_stale(&r, r.fetched + 86400) && currency_stale(&r, r.fetched + 90000));
    r.published = r.fetched + 3600; /* an hour ahead is no reason to wait an hour longer */
    assert(currency_stale(&r, r.fetched + 90000));
}
static void check_files(void)
{
    CurrencyRates in;
    int from = 7, to = 8;
    assert(!system("rm -rf " ROOT " && mkdir -p " ROOT));
    good(0, er_api(currency_count(), "}}"), currency_count());
    rates.fetched += 500;
    rates.rate[3] = 1875837.759419;
    rates.rate[4] = 0;
    assert(!currency_load(ROOT "/none", &in) && !currency_save(ROOT "/no/folder", &rates));
    assert(currency_save(ROOT "/rates", &rates) && settled("rates", "currency") && access(ROOT "/rates.new", F_OK) && currency_load(ROOT "/rates", &in));
    assert(in.published == rates.published && in.fetched == rates.fetched && in.source == rates.source);
    for (int i = 0; i < currency_count(); ++i) assert(fabs(in.rate[i] - rates.rate[i]) <= rates.rate[i] * 1e-9);
    for (int bad = 5; bad < currency_count(); ++bad) { /* one damaged line: every other rate is still there */
        char all[8192], code[8];
        FILE *whole = fopen(ROOT "/rates", "r+");
        assert(whole);
        all[fread(all, 1, sizeof all - 1, whole)] = 0;
        snprintf(code, sizeof code, "\n%s ", currency_code(bad));
        char *at = strstr(all, code);
        assert(at);
        at[5 + bad % 2] = '#'; /* the number's first character, or its second */
        rewind(whole);
        assert(fputs(all, whole) >= 0 && !fclose(whole));
        assert(currency_load(ROOT "/rates", &in));
        for (int i = 0; i < currency_count(); ++i) assert((in.rate[i] > 0) == (i != bad && i != 4));
        assert(currency_save(ROOT "/rates", &rates) && currency_load(ROOT "/rates", &in));
    }
    struct stat st;
    assert(!stat(ROOT "/rates", &st));
    CurrencyRates kept = in;
    for (off_t size = st.st_size; size >= 0; size -= 7)
        for (int zeros = 0; zeros < 2; ++zeros) { /* written halfway: the rest is missing, or zeros */
            assert(!truncate(ROOT "/rates", zeros ? st.st_size : size));
            if (!currency_load(ROOT "/rates", &in)) assert(!memcmp(&kept, &in, sizeof in));
            for (int i = 0; i < currency_count(); ++i) assert(!in.rate[i] || in.rate[i] == kept.rate[i]); /* no half of a number */
            in = kept;
        }
    assert(!currency_load(ROOT "/rates", &in));
    assert(!currency_pair_load(ROOT "/pair", &from, &to) && from == 7);
    assert(currency_pair_save(ROOT "/pair", 5, 0) && settled("pair", "currency") && currency_pair_load(ROOT "/pair", &from, &to) && from == 5 && to == 0);
    for (no_sync = 0; no_sync < 2; ++no_sync) { /* a full card, one that refuses: the pair before stays, and nothing half-written */
        if (!no_sync) assert(!symlink("/dev/full", ROOT "/pair.new"));
        assert(!currency_pair_save(ROOT "/pair", 1, 2) && access(ROOT "/pair.new", F_OK));
        assert(currency_pair_load(ROOT "/pair", &from, &to) && from == 5 && to == 0);
    }
    no_sync = 0;
    FILE *f = fopen(ROOT "/pair", "w");
    fputs("USD XXX\n", f);
    fclose(f);
    assert(!currency_pair_load(ROOT "/pair", &from, &to) && from == 5);
}
static void amount(double value, double per_dollar, const char *text)
{
    char out[40];
    currency_amount_text(out, sizeof out, value, per_dollar);
    if (strcmp(out, text)) { fprintf(stderr, "%.12g: %s, not %s\n", value, out, text); assert(!"the amount"); }
}
static void rate(double value, const char *text)
{
    char out[40];
    currency_rate_text(out, sizeof out, value);
    if (strcmp(out, text)) { fprintf(stderr, "%.12g: %s, not %s\n", value, out, text); assert(!"the rate"); }
}
static void check_numbers(void)
{
    double value;
    CurrencyRates r = {.fetched = 1, .rate = {1, .8, 0, 160}};
    assert(currency_convert(&r, 1, 3, 10, &value) && fabs(value - 2000) < 1e-9);
    assert(currency_convert(&r, 3, 1, 2000, &value) && fabs(value - 10) < 1e-9);
    assert(currency_convert(&r, 3, 3, .1, &value) && value == .1);
    assert(!currency_convert(&r, 0, 2, 1, &value) && !currency_convert(&r, 2, 2, 1, &value));
    r.fetched = 0;
    assert(!currency_convert(&r, 0, 1, 1, &value));
    amount(0, 1, "0");
    amount(1, 1, "1.00");
    amount(1234567.891, 1, "1,234,567.89");
    amount(2608243.3, 26082.4, "2,608,243");
    amount(52.4, 26082.4, "52.40");
    amount(999.999, 1, "1,000.00");
    amount(.5887, .3, "0.5887");
    amount(.25, 1, "0.25");
    amount(.00003833812, 1, "0.00003834");
    amount(6.1e21, 1, "6.1e+21");
    rate(26082.43, "26,082.4");
    rate(1.070664, "1.07066");
    rate(155.2, "155.2");
    rate(1, "1");
    rate(6108231.5, "6,108,232");
    rate(.0000117742, "0.0000117742");
    char out[40];
    currency_group(out, sizeof out, "1000000.5000"); assert(!strcmp(out, "1,000,000.5000"));
    currency_group(out, sizeof out, "999"); assert(!strcmp(out, "999"));
    currency_group(out, sizeof out, "0."); assert(!strcmp(out, "0."));
    currency_group(out, 6, "123456789"); assert(strlen(out) < 6);
}
int main(void)
{
    check_list();
    check_replies();
    check_age();
    check_files();
    check_numbers();
    puts("Currency checks passed");
    return 0;
}
