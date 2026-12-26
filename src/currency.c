/* SPDX-License-Identifier: GPL-3.0-only */
#include "currency.h"
#include "card_settle.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The ones most asked for, then the others by name: a place alone where its currency's name would not fit a card. */
static const struct { char code[4]; const char *name; } currencies[] = {
    {"USD","US Dollar"},{"EUR","Euro"},{"GBP","British Pound"},{"JPY","Japanese Yen"},{"CNY","Chinese Yuan"},
    {"VND","Vietnamese Dong"},{"KRW","South Korean Won"},{"AUD","Australian Dollar"},{"CAD","Canadian Dollar"},
    {"SGD","Singapore Dollar"},{"HKD","Hong Kong Dollar"},{"TWD","Taiwan Dollar"},{"THB","Thai Baht"},{"INR","Indian Rupee"},
    {"CHF","Swiss Franc"},{"MXN","Mexican Peso"},{"PHP","Philippine Peso"},{"MYR","Malaysian Ringgit"},
    {"IDR","Indonesian Rupiah"},{"NZD","NZ Dollar"},
    {"AFN","Afghan Afghani"},{"ALL","Albanian Lek"},{"DZD","Algerian Dinar"},{"AOA","Angolan Kwanza"},{"ARS","Argentine Peso"},
    {"AMD","Armenian Dram"},{"AWG","Aruban Florin"},{"AZN","Azerbaijani Manat"},{"BSD","Bahamian Dollar"},{"BHD","Bahraini Dinar"},
    {"BDT","Bangladeshi Taka"},{"BBD","Barbadian Dollar"},{"BYN","Belarusian Ruble"},{"BZD","Belize Dollar"},{"BMD","Bermudian Dollar"},
    {"BTN","Bhutan Ngultrum"},{"BOB","Bolivian Boliviano"},{"BAM","Bosnian Mark"},{"BWP","Botswana Pula"},{"BRL","Brazilian Real"},
    {"BND","Brunei Dollar"},{"BIF","Burundian Franc"},{"KHR","Cambodian Riel"},{"CVE","Cape Verde"},{"XCG","Caribbean Guilder"},
    {"KYD","Cayman Dollar"},{"XAF","Central Africa"},{"XPF","CFP Franc"},{"CLP","Chilean Peso"},{"COP","Colombian Peso"},
    {"KMF","Comorian Franc"},{"CDF","Congolese Franc"},{"CRC","Costa Rican Colon"},{"CUP","Cuban Peso"},{"CZK","Czech Koruna"},
    {"DKK","Danish Krone"},{"DJF","Djibouti Franc"},{"DOP","Dominican Peso"},{"XCD","East Caribbean"},{"EGP","Egyptian Pound"},
    {"ERN","Eritrean Nakfa"},{"SZL","Eswatini Lilangeni"},{"ETB","Ethiopian Birr"},{"FKP","Falkland Pound"},{"FJD","Fijian Dollar"},
    {"GMD","Gambian Dalasi"},{"GEL","Georgian Lari"},{"GHS","Ghanaian Cedi"},{"GIP","Gibraltar Pound"},{"GTQ","Guatemala"},
    {"GNF","Guinean Franc"},{"GYD","Guyanese Dollar"},{"HTG","Haitian Gourde"},{"HNL","Honduran Lempira"},{"HUF","Hungarian Forint"},
    {"ISK","Icelandic Krona"},{"IRR","Iranian Rial"},{"IQD","Iraqi Dinar"},{"ILS","Israeli Shekel"},{"JMD","Jamaican Dollar"},
    {"JOD","Jordanian Dinar"},{"KZT","Kazakh Tenge"},{"KES","Kenyan Shilling"},{"KWD","Kuwaiti Dinar"},{"KGS","Kyrgyz Som"},
    {"LAK","Lao Kip"},{"LBP","Lebanese Pound"},{"LSL","Lesotho Loti"},{"LRD","Liberian Dollar"},{"LYD","Libyan Dinar"},
    {"MOP","Macanese Pataca"},{"MKD","Macedonian Denar"},{"MGA","Malagasy Ariary"},{"MWK","Malawian Kwacha"},{"MVR","Maldivian Rufiyaa"},
    {"MRU","Mauritania"},{"MUR","Mauritian Rupee"},{"MDL","Moldovan Leu"},{"MNT","Mongolian Tugrik"},{"MAD","Moroccan Dirham"},
    {"MZN","Mozambique"},{"MMK","Myanmar Kyat"},{"NAD","Namibian Dollar"},{"NPR","Nepalese Rupee"},{"NIO","Nicaragua"},
    {"NGN","Nigerian Naira"},{"NOK","Norwegian Krone"},{"OMR","Omani Rial"},{"PKR","Pakistani Rupee"},{"PAB","Panama"},
    {"PGK","Papua Kina"},{"PYG","Paraguay Guarani"},{"PEN","Peruvian Sol"},{"PLN","Polish Zloty"},{"QAR","Qatari Riyal"},
    {"RON","Romanian Leu"},{"RUB","Russian Ruble"},{"RWF","Rwandan Franc"},{"SHP","Saint Helena"},{"WST","Samoan Tala"},
    {"STN","Sao Tome Dobra"},{"SAR","Saudi Riyal"},{"RSD","Serbian Dinar"},{"SCR","Seychelles Rupee"},{"SLE","Sierra Leone"},
    {"SBD","Solomon Dollar"},{"SOS","Somali Shilling"},{"ZAR","South African Rand"},{"SSP","South Sudan"},{"LKR","Sri Lankan Rupee"},
    {"SDG","Sudanese Pound"},{"SRD","Suriname Dollar"},{"SEK","Swedish Krona"},{"SYP","Syrian Pound"},{"TJS","Tajik Somoni"},
    {"TZS","Tanzanian Shilling"},{"TOP","Tongan Paanga"},{"TTD","Trinidad Dollar"},{"TND","Tunisian Dinar"},{"TRY","Turkish Lira"},
    {"TMT","Turkmen Manat"},{"AED","UAE Dirham"},{"UGX","Ugandan Shilling"},{"UAH","Ukrainian Hryvnia"},{"UYU","Uruguayan Peso"},
    {"UZS","Uzbek Som"},{"VUV","Vanuatu Vatu"},{"VES","Venezuelan Bolivar"},{"XOF","West African Franc"},{"YER","Yemeni Rial"},
    {"ZMW","Zambian Kwacha"},{"ZWG","Zimbabwe Gold"},
};
#define COUNT ((int)(sizeof currencies / sizeof currencies[0]))
_Static_assert(sizeof currencies / sizeof currencies[0] <= CURRENCY_LIMIT, "more currencies than CurrencyRates holds");

int currency_count(void) { return COUNT; }
const char *currency_code(int i) { return currencies[i].code; }
const char *currency_name(int i) { return currencies[i].name; }
int currency_find(const char *code)
{
    for (int i = 0; i < COUNT; ++i)
        if (!strncmp(code, currencies[i].code, 3))
            return i;
    return -1;
}

static bool sound(double rate) { return rate > 1e-9 && rate < 1e12; } /* not NaN either */

static const char *space(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    return p;
}
/* What follows "key": in text, before end; NULL when it is not there. */
static const char *after(const char *text, const char *end, const char *key)
{
    size_t n = strlen(key);
    for (const char *p = text; (p = strstr(p, key)) && p < end; p += n)
        if (p > text && p[-1] == '"' && p[n] == '"') {
            const char *q = space(p + n + 1);
            if (*q == ':') return space(q + 1);
        }
    return NULL;
}
static bool number(const char *p, double *out)
{
    char *end;
    if (!p) return false;
    *out = strtod(p, &end);
    return end != p;
}
/* Days from 1970 to a date, by Howard Hinnant's algorithm. */
static int64_t day_number(int y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int of_era = (int)(y - era * 400), of_year = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + of_year - 719468;
}

/* {"result":"success",..."time_last_update_unix":N,..."base_code":"USD","rates":{"USD":1,"AED":3.6725,...}} */
static bool parse_exchangerate_api(const char *text, CurrencyRates *r)
{
    const char *end = text + strlen(text), *ok = after(text, end, "result"), *base = after(text, end, "base_code");
    const char *p = after(text, end, "rates");
    double when;
    if (!ok || strncmp(ok, "\"success\"", 9) || !base || strncmp(base, "\"USD\"", 5) || !p || *p++ != '{' ||
        !number(after(text, end, "time_last_update_unix"), &when) || !(when >= 1e9 && when <= 1e11)) /* nan is neither below nor above */
        return false;
    r->published = (int64_t)when;
    for (p = space(p); *p == '"'; p = space(p + 1)) {
        const char *code = p + 1, *close = strchr(code, '"');
        char *stop;
        if (!close || *(p = space(close + 1)) != ':') return false;
        const char *value = space(p + 1);
        double rate = strtod(value, &stop);
        if (stop == value) return false;
        int i = close - code == 3 ? currency_find(code) : -1;
        if (i >= 0 && sound(rate)) r->rate[i] = rate;
        p = space(stop);
        if (*p == '}') return true;
        if (*p != ',') return false;
    }
    return false; /* cut short */
}
/* [{"date":"2026-12-22","base":"USD","quote":"EUR","rate":0.93403},...] */
static bool parse_frankfurter(const char *text, CurrencyRates *r)
{
    const char *p = space(text);
    if (*p++ != '[') return false;
    r->rate[currency_find("USD")] = 1;
    for (p = space(p); *p == '{'; p = space(p + 1)) {
        const char *end = strchr(p, '}');
        if (!end) return false;
        const char *base = after(p, end, "base"), *quote = after(p, end, "quote"), *date = after(p, end, "date");
        double rate;
        int y, m, d, i = quote && *quote == '"' && strcspn(quote + 1, "\"") == 3 ? currency_find(quote + 1) : -1;
        if (!base || strncmp(base, "\"USD\"", 5) || !number(after(p, end, "rate"), &rate) ||
            !date || sscanf(date, "\"%4d-%2d-%2d\"", &y, &m, &d) != 3 || y < 2000 || y > 9999 || m < 1 || m > 12 || d < 1 || d > 31)
            return false;
        if (i >= 0 && sound(rate)) {
            int64_t when = day_number(y, m, d) * 86400;
            r->rate[i] = rate;
            if (when > r->published) r->published = when;
        }
        p = space(end + 1);
        if (*p == ']') return true;
        if (*p != ',') return false;
    }
    return false;
}
/* Few rates, or a dollar that is not a dollar, are no reply to trust. */
static bool complete(const CurrencyRates *r)
{
    int n = 0;
    for (int i = 0; i < COUNT; ++i) n += r->rate[i] > 0;
    return n >= 25 && r->rate[currency_find("USD")] == 1 && r->rate[currency_find("EUR")] > 0;
}
bool currency_parse(int source, const char *reply, CurrencyRates *out)
{
    CurrencyRates next = {.source = source};
    if (!(source == CURRENCY_FRANKFURTER ? parse_frankfurter : parse_exchangerate_api)(reply, &next) || !complete(&next))
        return false;
    next.fetched = next.published;
    *out = next;
    return true;
}
bool currency_stale(const CurrencyRates *r, int64_t now)
{
    if (!r->fetched || r->fetched > now + 60) return true; /* none, or the clock was set back */
    int64_t from = r->published < r->fetched ? r->published : r->fetched; /* a date ahead of its reply is no reason to wait */
    return now - from >= 24 * 3600 + 1800 && now - r->fetched >= 3600;
}
bool currency_convert(const CurrencyRates *r, int from, int to, double amount, double *out)
{
    if (!r->fetched || r->rate[from] <= 0 || r->rate[to] <= 0) return false;
    *out = from == to ? amount : amount / r->rate[from] * r->rate[to];
    return true;
}

/* Written beside, then put in its place: a card that is full or pulled out keeps the old file. */
static FILE *write_open(const char *path, char *temp, size_t size)
{
    return snprintf(temp, size, "%s.new", path) < (int)size ? fopen(temp, "w") : NULL;
}
static bool write_close(FILE *f, bool ok, const char *temp, const char *path)
{
    if (fflush(f) || fsync(fileno(f))) ok = false;
    if (fclose(f)) ok = false;
    if (ok && !rename(temp, path)) {
        card_settle(path);
        return true;
    }
    unlink(temp);
    return false;
}
bool currency_save(const char *path, const CurrencyRates *r)
{
    char temp[560];
    FILE *f = write_open(path, temp, sizeof temp);
    if (!f) return false;
    bool ok = fprintf(f, "Q2FX/1 %lld %lld %d\n", (long long)r->published, (long long)r->fetched, r->source) > 0;
    for (int i = 0; i < COUNT; ++i)
        if (r->rate[i] > 0 && fprintf(f, "%s %.10g\n", currencies[i].code, r->rate[i]) < 0) ok = false;
    return write_close(f, ok, temp, path);
}
bool currency_load(const char *path, CurrencyRates *out)
{
    CurrencyRates next = {0};
    long long published, fetched;
    char code[8];
    double rate;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool ok = fscanf(f, "Q2FX/1 %lld %lld %d", &published, &fetched, &next.source) == 3 && published > 0 && fetched > 0 &&
              next.source >= 0 && next.source < CURRENCY_SOURCES;
    char line[64], rest;
    while (ok && fgets(line, sizeof line, f)) { /* a damaged line costs its own rate, not those after it */
        if (!strchr(line, '\n') || sscanf(line, "%7s %lf %c", code, &rate, &rest) != 2) continue; /* nor is half a number a rate */
        int i = strlen(code) == 3 ? currency_find(code) : -1;
        if (i >= 0 && sound(rate)) next.rate[i] = rate;
    }
    fclose(f);
    if (!ok || !complete(&next)) return false;
    next.published = published;
    next.fetched = fetched;
    *out = next;
    return true;
}
bool currency_pair_save(const char *path, int from, int to)
{
    char temp[560];
    FILE *f = write_open(path, temp, sizeof temp);
    return f && write_close(f, fprintf(f, "%s %s\n", currencies[from].code, currencies[to].code) > 0, temp, path);
}
bool currency_pair_load(const char *path, int *from, int *to)
{
    char a[8] = "", b[8] = "";
    FILE *f = fopen(path, "r");
    if (!f) return false;
    int n = fscanf(f, "%7s %7s", a, b), i = strlen(a) == 3 ? currency_find(a) : -1, j = strlen(b) == 3 ? currency_find(b) : -1;
    fclose(f);
    if (n != 2 || i < 0 || j < 0) return false;
    *from = i;
    *to = j;
    return true;
}

void currency_group(char *out, size_t size, const char *number_text)
{
    size_t n = 0, whole = strspn(number_text, "0123456789");
    for (size_t i = 0; number_text[i] && n + 2 < size; ++i) {
        if (i && i < whole && (whole - i) % 3 == 0) out[n++] = ',';
        out[n++] = number_text[i];
    }
    if (size) out[n] = 0;
}
/* A number to so many decimals, its thousands apart; loose drops the zeros at its end. */
static void write_number(char *out, size_t size, double value, int decimals, bool loose)
{
    char text[48];
    int n = snprintf(text, sizeof text, "%.*f", decimals, value);
    if (loose && decimals) {
        while (n > 0 && text[n - 1] == '0') text[--n] = 0;
        if (n > 0 && text[n - 1] == '.') text[--n] = 0;
    }
    currency_group(out, size, text);
}
/* Decimals that leave a number below 1 this many figures. */
static int small_decimals(double value, int figures)
{
    while (value < .1) { value *= 10; ++figures; }
    return figures;
}
void currency_amount_text(char *out, size_t size, double amount, double per_dollar)
{
    if (amount <= 0) snprintf(out, size, "0");
    else if (amount >= 1e15 || amount < 1e-9) snprintf(out, size, "%.4g", amount);
    else if (amount < 1) write_number(out, size, amount, small_decimals(amount, 4), true);
    else write_number(out, size, amount, per_dollar >= 100 && amount >= 100 ? 0 : 2, false); /* nobody counts a hundredth of a yen */
}
void currency_rate_text(char *out, size_t size, double rate)
{
    int decimals = 5;
    if (rate >= 1e15 || rate < 1e-9) { snprintf(out, size, "%.4g", rate); return; }
    if (rate < 1) decimals = small_decimals(rate, 6);
    else for (double at = 10; at <= rate && decimals; at *= 10) --decimals;
    write_number(out, size, rate, decimals, true);
}
