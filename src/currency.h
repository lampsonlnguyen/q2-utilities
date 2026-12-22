/* SPDX-License-Identifier: GPL-3.0-only
 * Currencies, what a US dollar buys of each, and how amounts are written. No network here: currency_fetch.c. */
#ifndef UTILITIES_CURRENCY_H
#define UTILITIES_CURRENCY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { CURRENCY_LIMIT = 160 };
/* Two services that do not depend on each other; both are free and need no key. */
enum currency_source { CURRENCY_EXCHANGERATE_API, CURRENCY_FRANKFURTER, CURRENCY_SOURCES };
/* How getting rates online stands: currency_fetch.h. */
enum currency_fetch { CURRENCY_FETCH_FAILED = -1, CURRENCY_FETCH_IDLE, CURRENCY_FETCH_BUSY, CURRENCY_FETCH_DONE };

typedef struct {
    int64_t published, fetched; /* seconds since 1970; no rates while fetched is 0 */
    int source;
    double rate[CURRENCY_LIMIT]; /* for one US dollar, 0 when the source has none */
} CurrencyRates;

int currency_count(void);
const char *currency_code(int i);
const char *currency_name(int i);
int currency_find(const char *code); /* its first three letters; -1: not one of ours */

/* A source's reply. False, and out as it was, for anything but a full set of sound rates. */
bool currency_parse(int source, const char *reply, CurrencyRates *out);
/* Whether newer rates may be out: they come once a day, and are not asked for again within the hour. */
bool currency_stale(const CurrencyRates *rates, int64_t now);
/* False when either currency has no rate. */
bool currency_convert(const CurrencyRates *rates, int from, int to, double amount, double *out);

bool currency_save(const char *path, const CurrencyRates *rates);
bool currency_load(const char *path, CurrencyRates *rates);
bool currency_pair_save(const char *path, int from, int to);
bool currency_pair_load(const char *path, int *from, int *to);

/* "26,082,433", "15.38", "0.00003834": as a sum of money, and to six figures as a rate. */
void currency_amount_text(char *out, size_t size, double amount, double per_dollar);
void currency_rate_text(char *out, size_t size, double rate);
/* What is typed, with its thousands apart: "1000000.5" is "1,000,000.5". */
void currency_group(char *out, size_t size, const char *number);
#endif
