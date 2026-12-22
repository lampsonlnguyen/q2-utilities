/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef UTILITIES_CURRENCY_FETCH_H
#define UTILITIES_CURRENCY_FETCH_H
#include "currency.h"
/* One worker thread; all three are called from the UI's. New rates go to the file cache; why none came, to log. */
bool currency_fetch_start(const char *cache, const char *log);
/* Done and failed are said once; out gets the rates when done. */
enum currency_fetch currency_fetch_poll(CurrencyRates *out);
void currency_fetch_stop(void); /* before the process ends: gives up a request under way, and leaves one that hangs */
#endif
