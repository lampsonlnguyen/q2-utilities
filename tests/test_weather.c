/* SPDX-License-Identifier: MIT */
#include "../src/weather.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct {
    int daily, fail_first, fail_first_daily;
    int on, enabled, disabled, fail_online, fail_geo, fail_weather, requests, saved_first;
} Fake;
static int state(void *p) { return ((Fake *)p)->on; }
static int power(void *p, int value) {
    Fake *f = p;
    f->on = value;
    if (value)
        f->enabled++;
    else
        f->disabled++;
    return 0;
}
static int online(void *p, int seconds) {
    assert(seconds == 25);
    return ((Fake *)p)->fail_online;
}
static int geo(void *p, char *n, size_t c, double *a, double *b) {
    if (((Fake *)p)->fail_geo) return -1;
    snprintf(n, c, "Approximate City");
    *a = 33.77;
    *b = -117.94;
    return 0;
}
static int forecast(void *p, double a, double b, int *t, int *h, int *c, long *stamp) {
    Fake *f = p;
    assert(a >= -90 && a <= 90 && b >= -180 && b <= 180);
    if (!f->requests && a == 11.94 && b == 108.44) f->saved_first = 1;
    f->requests++;
    if (f->fail_weather || (f->fail_first && f->requests == 1)) return -1;
    *t = 22;
    *h = 65;
    *c = 3;
    *stamp = 1795000000;
    return 0;
}
static int forecast_days(void *p, double lat, double lon, WeatherDay *days, int count) {
    Fake *f = p;
    f->daily++;
    if (f->fail_first_daily && f->daily == 1) return -1;
    assert(count == Q2_FORECAST_DAYS);
    assert(lat >= -90 && lon <= 180);
    if (f->fail_weather) return -1;
    for (int i = 0; i < count; i++) {
        snprintf(days[i].date, sizeof(days[i].date), "2026-11-%02d", 18 + i);
        days[i].high_c = 23 + i;
        days[i].low_c = 12 + i;
        days[i].precipitation_pct = 15;
        days[i].weather_code = 3;
    }
    return 0;
}
static WeatherBackend backend(Fake *f) {
    WeatherBackend b = { f, state, power, online, geo, forecast, forecast_days };
    return b;
}
static int fail_new_city(void *p, double a, double b, int *t, int *h, int *c, long *stamp) {
    int result = forecast(p, a, b, t, h, c, stamp);
    return a == 33.77 ? -1 : result;
}
static void moving_home(void) {
    WeatherApp app;
    weather_init(&app);
    Fake f = { 0 };
    WeatherBackend b = backend(&f);
    assert(weather_set_location(&app, 0, "Old home", 10, 20) == WEATHER_OK);
    assert(weather_set_location(&app, 1, "Saved", 11.94, 108.44) == WEATHER_OK);
    assert(weather_refresh(&app, &b, 0) == WEATHER_OK);
    app.locations[0].temperature_c = 7;
    app.locations[0].days[6].low_c = -4;

    app.locations[1].temperature_c = 5;
    f = (Fake){ 0 };
    b.get_weather = fail_new_city;
    assert(weather_on_open(&app, &b) == WEATHER_FETCH);
    assert(f.saved_first && f.requests == 2 && !f.on);
    char state_buf[2048];
    WeatherApp restored;
    assert(weather_write(&app, state_buf, sizeof state_buf) > 0);
    assert(weather_read(&restored, state_buf) == 0);
    const WeatherLocation *home = &restored.locations[0];
    assert(!strcmp(home->name, "Old home") && home->latitude == 10 && home->longitude == 20);
    assert(home->valid && home->temperature_c == 7 && home->updated_at == 1795000000);
    assert(home->forecast_valid && home->days[6].low_c == -4);
    assert(!strcmp(restored.locations[1].name, "Saved") && restored.locations[1].valid);

    assert(restored.locations[1].temperature_c == 22);
    f = (Fake){ 0 };
    b.get_weather = forecast;
    assert(weather_on_open(&restored, &b) == WEATHER_OK);
    assert(!strcmp(home->name, "Approximate City") && home->temperature_c == 22);
    assert(home->forecast_valid && home->days[6].low_c == 18);

    /* The first ever lookup can still show the detected city while offline. */
    weather_init(&app);
    f.fail_weather = 1;
    assert(weather_on_open(&app, &b) == WEATHER_FETCH);
    assert(app.locations[0].used && !app.locations[0].valid);
}
int main(void) {
    moving_home();
    WeatherApp app;
    weather_init(&app);
    assert(weather_set_location(&app, 1, "Da Lat", 11.94, 108.44) == 0);
    Fake f = { 0 };
    WeatherBackend b = backend(&f);
    assert(weather_on_open(&app, &b) == 0);
    assert(f.enabled == 1 && f.disabled == 1 && !f.on && f.requests == 2);
    assert(f.saved_first); /* Saved location fetched first without IP lookup. */
    assert(strcmp(app.locations[0].name, "Approximate City") == 0);
    assert(app.locations[0].valid && app.locations[1].temperature_c == 22);
    assert(app.locations[0].forecast_valid && app.locations[1].forecast_valid);
    assert(weather_set_location(&app, 0, "Approximate City", 33.7700001, -117.94) == WEATHER_OK);
    assert(app.locations[0].valid && app.locations[0].forecast_valid);
    assert(app.locations[1].days[6].high_c == 29);
    char buf[1024];
    int n = weather_write(&app, buf, sizeof(buf));
    assert(n > 0);
    WeatherApp restored;
    assert(weather_read(&restored, buf) == 0);
    assert(restored.locations[0].valid && strcmp(restored.locations[1].name, "Da Lat") == 0);
    assert(restored.locations[1].forecast_valid);
    assert(restored.locations[1].days[6].high_c == 29);
    /* A bad final day invalidates its week, not the cities or the current readings. */
    WeatherApp broken = restored;
    broken.locations[0].temperature_c = 31;
    broken.locations[1].days[6].low_c = -201;
    assert(weather_write(&broken, buf, sizeof buf) > 0);
    WeatherApp recovered;
    assert(!weather_read(&recovered, buf));
    assert(recovered.locations[0].temperature_c == 31 && recovered.locations[0].forecast_valid);
    assert(recovered.locations[1].valid && !recovered.locations[1].forecast_valid);
    broken = restored;
    broken.locations[1].days[0].weather_code = -1; /* legacy null */
    assert(weather_write(&broken, buf, sizeof buf) > 0 && !weather_read(&recovered, buf));
    assert(!recovered.locations[1].forecast_valid && !strcmp(recovered.locations[1].name, "Da Lat"));
    assert(weather_write(&recovered, buf, sizeof buf) > 0 && !weather_read(&recovered, buf));
    assert(recovered.locations[0].valid && recovered.locations[1].valid);
    const char *legacy = "Q2W1\n0|1|City|1|2|1|201|50|1|10\n1|0|-|0|0|0|0|0|0|0\n";
    assert(!weather_read(&recovered, legacy));
    assert(!recovered.locations[0].valid && !strcmp(recovered.locations[0].name, "City"));
    broken = restored;
    broken.locations[0].humidity = 100;
    broken.locations[0].temperature_c = -1;
    broken.locations[1].days[6].precipitation_pct = -1;
    assert(weather_write(&broken, buf, sizeof buf) > 0 && !weather_read(&restored, buf));
    assert(restored.locations[0].temperature_c == -1 && restored.locations[0].humidity == 100);
    f = (Fake){ .on = 1 };
    b = backend(&f);
    assert(weather_refresh(&restored, &b, 0) == 0);
    assert(f.enabled == 0 && f.disabled == 0 && f.on == 1);
    f = (Fake){ .fail_online = 1 };
    b = backend(&f);
    assert(weather_refresh(&app, &b, 0) == WEATHER_OFFLINE);
    assert(f.enabled == 1 && f.disabled == 1 && !f.on);
    f = (Fake){ .fail_geo = 1 };
    b = backend(&f);
    assert(weather_refresh(&app, &b, 1) == WEATHER_GEO);
    assert(f.enabled == 1 && f.disabled == 1);
    assert(f.requests == 2); /* Both previously known cities still refresh. */
    f = (Fake){ .fail_weather = 1 };
    b = backend(&f);
    assert(weather_refresh(&app, &b, 0) == WEATHER_FETCH);
    assert(f.enabled == 1 && f.disabled == 1);
    assert(weather_set_location(&app, 1, "oops", 100, 0) == WEATHER_INVALID);
    assert(weather_set_location(&app, 2, "Hanoi", 21.03, 105.85) == WEATHER_INVALID);
    /* Two labels at the same coordinates need just one forecast per refresh. */
    weather_init(&app);
    assert(weather_set_location(&app, 1, "Saved", 33.77, -117.94) == WEATHER_OK);
    f = (Fake){ 0 };
    assert(weather_on_open(&app, &b) == WEATHER_OK);
    assert(f.requests == 1 && f.daily == 1 && f.enabled == 1 && f.disabled == 1);
    assert(weather_write(&app, buf, sizeof buf) > 0);
    assert(weather_read(&restored, buf) == 0);
    const WeatherLocation *home = &restored.locations[0];
    assert(!strcmp(home->name, "Approximate City") && !strcmp(restored.locations[1].name, "Saved"));
    assert(home->valid && home->temperature_c == 22 && home->updated_at == 1795000000);
    assert(home->humidity == 65 && home->weather_code == 3);
    assert(home->forecast_valid && home->days[6].high_c == 29);

    /* A failed fetch for Saved must not lend stale data to Home. */
    restored.locations[1].temperature_c = 1;
    restored.locations[0].temperature_c = 2;
    f = (Fake){ .fail_first = 1 };
    assert(weather_refresh(&restored, &b, 0) == WEATHER_FETCH);
    assert(f.requests == 2 && f.daily == 1 && home->temperature_c == 22);
    assert(restored.locations[1].temperature_c == 1);

    /* Current conditions alone do not make a cached weekly forecast fresh. */
    restored.locations[1].days[6].high_c = 4;
    f = (Fake){ .fail_first_daily = 1 };
    assert(weather_refresh(&restored, &b, 0) == WEATHER_FETCH);
    assert(f.requests == 2 && f.daily == 2 && home->days[6].high_c == 29);
    assert(restored.locations[1].days[6].high_c == 4);

    assert(weather_set_location(&restored, 0, "Nearby", 33.77, -117.95) == WEATHER_OK);
    f = (Fake){ 0 };
    assert(weather_refresh(&restored, &b, 0) == WEATHER_OK);
    assert(f.requests == 2 && f.daily == 2);
    puts("weather state and Wi-Fi ownership tests passed");
    return 0;
}
