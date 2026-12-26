/* SPDX-License-Identifier: GPL-3.0-only */
/* The calendar arithmetic, the stopwatch readout and the calculator of src/app.c, called directly.
 * app.c is included rather than linked because these functions are static. The expected values come
 * from a second method (a days-since-1970 count) or are worked out by hand, not from app.c. */
#include "../src/app.c"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Days since 1970-01-01 of a proleptic Gregorian date, month 1..12 (H. Hinnant's algorithm). */
static long ref_days(long y, int m, int d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/* 0 = Sunday; 1970-01-01 was a Thursday. */
static int ref_weekday(long y, int m, int d)
{
    return (int)((ref_days(y, m, d) % 7 + 11) % 7);
}

/* month is zero-based, as in struct tm. */
static int ref_month_days(long y, int month)
{
    long next = month == 11 ? ref_days(y + 1, 1, 1) : ref_days(y, month + 2, 1);
    return (int)(next - ref_days(y, month + 1, 1));
}

static void calendar_math(void)
{
    /* Dates whose weekday is known independently of both methods. */
    assert(ref_weekday(1970, 1, 1) == 4 && ref_weekday(2000, 1, 1) == 6);
    assert(ref_weekday(2024, 2, 1) == 4 && ref_weekday(1900, 3, 1) == 4 && ref_weekday(2100, 3, 1) == 1);
    assert(first_weekday(1970, 0) == 4 && first_weekday(2000, 0) == 6);
    assert(first_weekday(2024, 1) == 4 && first_weekday(1900, 2) == 4 && first_weekday(2100, 2) == 1);

    /* Month lengths, leap years included: every 4th year, except centuries not divisible by 400. */
    assert(days_in_month(2024, 1) == 29 && days_in_month(2023, 1) == 28);
    assert(days_in_month(1900, 1) == 28 && days_in_month(2000, 1) == 29 && days_in_month(2100, 1) == 28);
    assert(days_in_month(2024, 3) == 30 && days_in_month(2024, 11) == 31);
    for (int year = 1; year <= 9999; ++year)
        for (int month = 0; month < 12; ++month) {
            assert(days_in_month(year, month) == ref_month_days(year, month));
            assert(first_weekday(year, month) == ref_weekday(year, month + 1, 1));
        }
}

static void calendar_navigation(void)
{
    struct app app;
    memset(&app, 0, sizeof app);

    /* The year and month of struct tm (years since 1900, month from 0), with a fallback. */
    set_today(&app, &(struct tm){ .tm_year = 124, .tm_mon = 1 });
    assert(app.year == 2024 && app.month == 1);
    set_today(&app, &(struct tm){ .tm_year = -1899, .tm_mon = 11 });
    assert(app.year == 1 && app.month == 11);
    set_today(&app, &(struct tm){ .tm_year = 8099, .tm_mon = 0 });
    assert(app.year == 9999 && app.month == 0);
    set_today(&app, &(struct tm){ .tm_year = -1900, .tm_mon = 5 });
    assert(app.year == 1970 && app.month == 5);
    set_today(&app, &(struct tm){ .tm_year = 8100, .tm_mon = 12 });
    assert(app.year == 1970 && app.month == 0);
    set_today(&app, &(struct tm){ .tm_year = 100, .tm_mon = -1 });
    assert(app.year == 2000 && app.month == 0);

    /* Moving by months crosses year ends both ways and stops at January of year 1 and December 9999. */
    app.year = 2024; app.month = 0;
    move_month(&app, -1);
    assert(app.year == 2023 && app.month == 11);
    move_month(&app, 1);
    assert(app.year == 2024 && app.month == 0);
    move_month(&app, 13);
    assert(app.year == 2025 && app.month == 1);
    app.year = 1; app.month = 1;
    move_month(&app, -1);
    assert(app.year == 1 && app.month == 0);
    move_month(&app, -1);
    assert(app.year == 1 && app.month == 0);
    app.year = 9999; app.month = 10;
    move_month(&app, 1);
    assert(app.year == 9999 && app.month == 11);
    move_month(&app, 1);
    assert(app.year == 9999 && app.month == 11);
}

static void readout(const char *expected, int64_t ms)
{
    char text[32];
    format_elapsed(text, sizeof text, ms);
    if (strcmp(text, expected)) {
        fprintf(stderr, "format_elapsed(%lld) = \"%s\", expected \"%s\"\n", (long long)ms, text, expected);
        assert(0);
    }
}

static void stopwatch_readout(void)
{
    readout("00:00.00", 0);
    readout("00:00.09", 90);
    readout("00:00.10", 100);
    readout("00:01.00", 1000);
    readout("00:59.99", 59999);
    readout("01:00.00", 60000);
    readout("01:01.23", 61234);
    readout("59:59.99", 3599999);
    readout("1:00:00.00", 3600000);
    readout("3:25:45.67", 12345678);
    readout("10:00:00.00", 36000000);

    struct app app = { .running = false, .elapsed = 1500, .started = 700 };
    assert(elapsed(&app, 5000) == 1500);
    app.running = true;
    assert(elapsed(&app, 5000) == 1500 + 5000 - 700);
}

/* Press each character of `keys` on the calculator, then expect the readout. */
static void calc(struct app *app, const char *keys, const char *expected)
{
    for (const char *k = keys; *k; ++k) calculate(app, *k);
    if (strcmp(app->number, expected)) {
        fprintf(stderr, "calculator: \"%s\" shows \"%s\", expected \"%s\"\n", keys, app->number, expected);
        assert(0);
    }
}

static void calculator_logic(void)
{
    struct app app = { .number = "0" };

    calc(&app, "7/2=", "3.5");
    calc(&app, "C", "0");
    calc(&app, "0.1+0.2=", "0.3");
    calc(&app, "C1/3=", "0.333333333333");

    /* Entering numbers: one leading zero, one decimal point, at most 14 characters. */
    calc(&app, "C007", "7");
    calc(&app, "C.5", "0.5");
    calc(&app, "C1.2.3", "1.23");
    calc(&app, "C12345678901234", "12345678901234");
    calc(&app, "5", "12345678901234");
    calc(&app, "C1234567.891234", "1234567.891234");
    calc(&app, "9", "1234567.891234");

    /* Backspace deletes while typing and leaves a result alone. */
    calc(&app, "C123<", "12");
    calc(&app, "C12<", "1");
    calc(&app, "C=", "0"); /* C leaves a total of 0 behind, not just a readout of 0 */
    calc(&app, "C123<<<", "0");
    calc(&app, "<<", "0");
    calc(&app, "<", "0");
    calc(&app, "C2*3=", "6");
    calc(&app, "<", "6");

    /* Operators apply left to right; a second operator replaces the first; = with nothing to do does nothing. */
    calc(&app, "C2+3*4=", "20");
    calc(&app, "C5+-3=", "2");
    calc(&app, "C5-=", "5");
    calc(&app, "C5-3+=", "2");
    calc(&app, "C9=", "9");
    calc(&app, "=", "9");
    calc(&app, "C8-5=-1=", "2");

    /* A double only comes close to most decimals: a sum that is zero shows 0, not what was missed. */
    calc(&app, "C0+0=", "0");
    calc(&app, "C48.3-31.1-17.2=", "0");
    calc(&app, "C0.1+0.2-0.3=", "0");
    calc(&app, "C20000-19999.9999-0.0001=", "0");
    calc(&app, "C4.35*100-435=", "0");
    calc(&app, "C1.1*1.1*1.1*1.1-1.4641=", "0");
    calc(&app, "C1234.56-1234.5=", "0.06");
    calc(&app, "C49000000000.35-49000000000.3=", "0.05");
    calc(&app, "C0-1234.56+1234.5=", "-0.06");
    /* Digits that are really there stay. */
    calc(&app, "C1/3*3=", "1");
    calc(&app, "C10/3-3.333=", "0.000333333333333");
    calc(&app, "C0.000001-0.0000005=", "5e-07");
    calc(&app, "C100000000-0.01=", "99999999.99");
    calc(&app, "C550000000000+0.000244140625-550000000000=", "0.000244140625");
    calc(&app, "C4000000000000-0.0009765625-4000000000000=", "-0.0009765625");
    calc(&app, "C99999999999999-99999999999998=", "1");

    /* A result keeps being used, and typing after = starts a new number. */
    calc(&app, "C2+2=*3=", "12");
    calc(&app, "C2+2=7", "7");
    calc(&app, "+1=", "8");

    /* Errors hold until C. */
    calc(&app, "C5/0=", "Divide by zero");
    assert(app.error);
    calc(&app, "7+", "Divide by zero");
    calc(&app, "<", "Divide by zero");
    calc(&app, "C", "0");
    assert(!app.error && !app.op);
    /* 99999999999999 times itself passes the largest double (1.8e308) at the 23rd product. */
    for (int i = 0; i < 23 && !app.error; ++i)
        for (const char *k = "99999999999999*"; *k; ++k) calculate(&app, *k);
    assert(app.error && !strcmp(app.number, "Out of range"));
    calc(&app, "C", "0");
}

/* The calculator that Q2 Pod closed, opened again: from the line it left, or as new when it left none. */
static void close_and_open(const struct app *before, struct app *after)
{
    char line[256];
    *after = (struct app){ .screen = CALCULATOR, .number = "0" };
    if (typed_write(before, line, sizeof line)) typed_read(after, line);
}
/* Whatever was pressed before, the keys after that do what they would have done on the page that stayed open. */
static void calculator_closed(void)
{
    static const struct { const char *before, *shown, *after, *result; } sums[] = {
        { "3-5=", "-2", "*3=", "-6" }, { "0-1/3=", "-0.333333333333", "*3=", "-1" }, { "7+", "7", "5=", "12" },
        { "99999999999999*99999999999999=", "1e+28", "/99999999999999=", "1e+14" }, { "2/3*", "0.666666666667", "3=", "2" },
        { "0.000001-0.0000005=", "5e-07", "*2=", "1e-06" }, { "8*1.5", "1.5", "0<<<<2=", "16" }, { "12=", "12", "7", "7" } };
    struct app open, again;
    for (size_t i = 0; i < sizeof sums / sizeof *sums; ++i) {
        open = (struct app){ .screen = CALCULATOR, .number = "0" };
        calc(&open, sums[i].before, sums[i].shown);
        close_and_open(&open, &again);
        calc(&again, "", sums[i].shown);
        calc(&again, sums[i].after, sums[i].result);
    }
    static const char keys[] = "0123456789.+-*/=<C.123456789+-*/="; /* C and < less often than the rest */
    uint32_t random = 20261225;
    for (int round = 0; round < 20000; ++round) {
        char typed[32] = "";
        int length = 0, closed = 0;
        open = (struct app){ .screen = CALCULATOR, .number = "0" };
        for (int i = 0; i < 25; ++i) {
            random = random * 1664525u + 1013904223u;
            typed[length++] = keys[(random >> 16) % (sizeof keys - 1)];
            typed[length] = 0;
            calculate(&open, typed[length - 1]);
            if (closed) calculate(&again, typed[length - 1]);
            if (!closed && !open.error && (random >> 8) % 8 == 0) { close_and_open(&open, &again); closed = length; }
            if (closed && (strcmp(open.number, again.number) || open.op != again.op || open.error != again.error)) {
                fprintf(stderr, "calculator: %s, closed after %d keys: \"%s\", not \"%s\"\n", typed, closed, again.number, open.number);
                assert(0);
            }
        }
    }
}

/* The owner's words as they are drawn in English: no longer than there is room for, and never read past their end. */
static void owners_words(void)
{
    static const struct { const char *text; size_t size; const char *drawn; } words[] = {
        { "José", 5, "Jose" }, { "José", 4, "Jos" }, { "Straße", 6, "Stra" }, { "Straße", 7, "Strass" }, { "a\xf0\0\x9f\x8e\x89", 9, "a?" }, { "", 1, "" } };
    for (unsigned i = 0; i < sizeof words / sizeof *words; ++i) {
        char drawn[16];
        memset(drawn, 'x', sizeof drawn);
        readable(drawn, words[i].size, words[i].text);
        assert(!strcmp(drawn, words[i].drawn) && drawn[words[i].size] == 'x');
    }
    char own[3][TASK_LENGTH + 4], plain[3][TASK_LENGTH + 4];
    int count = wrap_lines("Déjà vu à la crème brûlée, où l’été à Zürich naît dans une forêt", 200, own, 3);
    assert(count == 3 && wrap_lines("Deja vu a la creme brulee, ou l'ete a Zurich nait dans une foret", 200, plain, 3) == count);
    for (int i = 0; i < count; ++i) assert(!strcmp(own[i], plain[i]));
}

int main(void)
{
    calendar_math();
    calendar_navigation();
    stopwatch_readout();
    calculator_logic();
    calculator_closed();
    owners_words();
    puts("App logic checks passed");
    return 0;
}
