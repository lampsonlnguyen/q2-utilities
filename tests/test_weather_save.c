/* SPDX-License-Identifier: MIT
 * Choosing and removing a city, on a scratch card that can refuse any one step. Runs the actual
 * page server code; the weather services are replaced, so no request leaves the machine.
 */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "http.h"
#include "weather.h"

static const char *hidden; /* a file with this name cannot be looked for */
static const char *stuck; /* nothing can be renamed onto, or removed from, a file with this name */
static int updates;       /* refreshes started */
static int writes;        /* times the card was asked to take a new state */
static int news;          /* what the next refresh finds: a temperature, or 0 for no answer */

static int named(const char *path, const char *name) {
    return name && !strcmp(strrchr(path, '/') + 1, name);
}
static char written[1024]; /* what was written out to the card and renamed, in turn */
static int card_rename(const char *from, const char *to) {
    if (named(to, stuck)) return errno = EIO, -1;
    strcat(written, " renamed");
    return rename(from, to);
}
static int card_unlink(const char *path) {
    if (named(path, stuck)) return errno = EROFS, -1;
    return unlink(path);
}
static enum { READABLE, CLOSED, BROKEN } card; /* whether the cities can be opened, and then read */
static FILE *card_fopen(const char *path, const char *mode) {
    if (card && *mode == 'r' && named(path, "state")) return card == CLOSED ? (errno = EIO, NULL) : fopen("/", mode);
    writes += *mode == 'w' && named(path, "state.tmp");
    return fopen(path, mode);
}
static int refused; /* this many files from now, the card does not take one: 1 is the next */
static int card_sync(int fd) {
    char link[32], path[256] = "";
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    assert(readlink(link, path, sizeof path - 1) > 0);
    strcat(written, strrchr(path, '/'));
    return refused && !--refused ? (errno = EIO, -1) : fsync(fd);
}
static int card_access(const char *path, int mode) {
    if (named(path, hidden)) return errno = EIO, -1;
    return access(path, mode);
}
static int look_up(WeatherApp *app, const WeatherBackend *services, int detect);
static int launch(pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
    (void)attr, (void)fn, (void)arg;
    memset(thread, 0, sizeof *thread);
    ++updates;
    return 0;
}
static int detach(pthread_t thread) { return (void)thread, 0; }

#define fopen card_fopen
#define weather_refresh look_up
#define rename card_rename
#define access card_access
#define unlink card_unlink
#define fsync card_sync
#define pthread_create launch
#define pthread_detach detach
#define main weather_main
#include "../src/weather_browse.c"
#undef main
#undef fopen
#undef rename
#undef access
#undef unlink
#undef fsync

static int look_up(WeatherApp *app, const WeatherBackend *services, int detect) {
    (void)services, (void)detect;
    assert((rt.error == WEATHER_CARD) == !!rt.unread); /* the pages show what is read now, not only after the update */
    if (!news) return WEATHER_FETCH;
    app->locations[0].temperature_c = news;
    return WEATHER_OK;
}

static char said[128]; /* what the player shows */
static void press(const char *op, const char *arg) {
    char *args[] = { "1", (char *)op, (char *)arg };
    Reply reply = { 0 };
    updates = rt.pending = 0;
    *written = 0;
    handle(args, 3, &reply);
    snprintf(said, sizeof said, "%s", reply.message);
}
/* What the next launch finds on the card. */
static const char *kept(int slot) {
    static WeatherApp saved;
    char text[2048];
    FILE *file = fopen(R(STATE_PATH), "rb");
    size_t n = file ? fread(text, 1, sizeof text - 1, file) : 0;
    if (file) fclose(file);
    text[n] = 0;
    weather_init(&saved);
    if (file) assert(!weather_read(&saved, text));
    return saved.locations[slot].name;
}
/* The next launch: all it knows is on the card. */
static void relaunch(void) {
    weather_init(&rt.app);
    assert(!load_state());
}
/* One whole refresh, and how often it wrote to the card. */
static int refreshed(int temperature) {
    news = temperature;
    writes = 0;
    *written = 0;
    rt.pending = 1;
    refresh_worker(NULL);
    assert(!rt.pending && rt.error == (temperature ? WEATHER_OK : WEATHER_FETCH));
    return writes;
}
static void damage(const char *mode, long at, const char *text) {
    FILE *file = fopen(R(STATE_PATH), mode);
    assert(file && !fseek(file, at, SEEK_SET));
    assert(fputs(text, file) >= 0 && !fclose(file));
}
static void read_state(char text[2048]) {
    FILE *file = fopen(R(STATE_PATH), "r");
    assert(file && fread(text, 1, 2047, file) > 0 && !fclose(file));
}
static void refuse(const char *path, int on) { /* a folder in the way of a file to be written */
    assert(on ? !mkdir(R(path), 0755) : !rmdir(R(path)));
}
/* The city shown, the one kept and its forecast are all the ones from before. */
static void unchanged(int slot, const char *name, int generation) {
    assert(!strcmp(rt.app.locations[slot].name, name) && !strcmp(kept(slot), name));
    assert(rt.app.locations[slot].valid && rt.app.locations[slot].temperature_c == 20 + slot);
    assert(rt.generation == generation && !updates);
    assert(access(R(STATE_TEMP), F_OK));
}

int main(void) {
    char root[] = "/tmp/weather-save.XXXXXX", path[256];
    static const char *const folders[] = { "/mnt", "/mnt/mmc", "/mnt/mmc/.utilities",
                                           "/mnt/mmc/.utilities/weather", "/tmp" };
    assert(mkdtemp(root) && !setenv("WEATHER_ROOT", root, 1));
    for (unsigned i = 0; i < sizeof folders / sizeof *folders; ++i) {
        snprintf(path, sizeof path, "%s%s", root, folders[i]);
        assert(!mkdir(path, 0755));
    }
    /* Two places with a forecast, on the card; and a search that found two more. */
    assert(!weather_set_location(&rt.app, 0, "Hanoi", 21, 105));
    assert(!weather_set_location(&rt.app, 1, "Lima", -12, -77));
    for (int i = 0; i < 2; ++i) {
        rt.app.locations[i].valid = 1;
        rt.app.locations[i].temperature_c = 20 + i;
    }
    save_state();
    rt.search_matches[0] = (WeatherGeoResult){ .name = "Oslo", .latitude = 59.91, .longitude = 10.75 };
    rt.search_matches[1] = (WeatherGeoResult){ .name = "Quito", .latitude = -0.18, .longitude = -78.47 };
    rt.search_count = 2;

    /* The Saved City: refused as the file is opened, then as it is renamed. */
    for (int i = 0; i < 2; ++i) {
        if (i) stuck = "state"; else refuse(STATE_TEMP, 1);
        press("savecity", "1 59.910000 10.750000");
        if (i) stuck = NULL; else refuse(STATE_TEMP, 0);
        assert(!strcmp(said, "Couldn't save that place"));
        unchanged(1, "Lima", 0);
    }
    /* Its removal, refused the same two ways. */
    for (int i = 0; i < 2; ++i) {
        if (i) stuck = "state"; else refuse(STATE_TEMP, 1);
        press("clear", "");
        if (i) stuck = NULL; else refuse(STATE_TEMP, 0);
        assert(!strcmp(said, "Couldn't remove the Saved City"));
        unchanged(1, "Lima", 0);
    }
    /* The Home City is a mark and a place: neither is kept without the other, nor before both are on the card. After a
     * power cut a place without its mark would be replaced by one that is looked up. */
    for (int i = 0; i < 5; ++i) {
        if (i == 0) refuse(MANUAL_HOME_PATH, 1);
        if (i == 1) refuse(STATE_TEMP, 1);
        if (i == 2) stuck = "state";
        if (i > 2) refused = i - 2;
        press("savecity", "0 59.910000 10.750000");
        assert(!refused); /* both were written out */
        if (i == 0) refuse(MANUAL_HOME_PATH, 0);
        if (i == 1) refuse(STATE_TEMP, 0);
        stuck = NULL;
        assert(!strcmp(said, "Couldn't save that place"));
        unchanged(0, "Hanoi", 0);
        assert(!manual_home_enabled()); /* still found by itself */
    }

    /* The same presses once the card takes them. Renaming is not the end: without the file and its folder written out once
     * more, FAT has the old city for half a minute, which after a power cut would be the one chosen by hand. */
    press("savecity", "1 59.910000 10.750000");
    assert(!strcmp(said, "Oslo is your Saved City") && !strcmp(kept(1), "Oslo"));
    assert(!strcmp(written, "/state.tmp renamed/state/weather"));
    assert(!strcmp(rt.app.locations[1].name, "Oslo") && rt.generation == 1 && updates == 1);
    press("savecity", "0 59.910000 10.750000");
    assert(!strcmp(said, "Oslo is your Home City") && !strcmp(kept(0), "Oslo"));
    assert(!strcmp(written, "/manual-home/state.tmp renamed/state/weather"));
    assert(manual_home_enabled() && rt.generation == 2 && updates == 1);

    /* Changing a Home City chosen by hand, refused: it stays chosen by hand. */
    stuck = "state";
    press("savecity", "0 -0.180000 -78.470000");
    stuck = NULL;
    assert(!strcmp(said, "Couldn't save that place") && !strcmp(kept(0), "Oslo"));
    assert(!strcmp(rt.app.locations[0].name, "Oslo") && manual_home_enabled() && !updates);

    /* Back to finding it: nothing is promised while the mark cannot be removed. */
    stuck = "manual-home";
    press("autohome", "");
    stuck = NULL;
    assert(!strcmp(said, "Couldn't change the Home City") && manual_home_enabled() && !updates);
    for (int i = 0; i < 2; ++i) { /* the second press finds no mark, which is no failure */
        press("autohome", "");
        assert(!strcmp(said, "Finding your location") && !manual_home_enabled() && updates == 1);
    }
    /* A mark that cannot be looked for may be there: its city is not replaced by the one found. */
    hidden = "manual-home";
    assert(manual_home_enabled());
    hidden = NULL;

    press("clear", "");
    assert(!strcmp(said, "Saved City removed") && !*kept(1) && !rt.app.locations[1].used);
    assert(rt.generation == 3 && !strcmp(kept(0), "Oslo"));
    /* A place that is no longer among the matches changes nothing. */
    press("savecity", "1 1.000000 2.000000");
    assert(!strcmp(said, "Search again: the results changed") && !*kept(1) && !updates);

    /* A refresh writes to the card only when the card would be any different for it. */
    for (int i = 0; i < 3; ++i) assert(!refreshed(0)); /* no answer, and the retries after it */
    assert(refreshed(31) == 1 && !refreshed(31) && !refreshed(0));
    assert(refreshed(32) == 1);
    /* What counts is what is on the card, not what was last sent there. */
    stuck = "state";
    assert(refreshed(33) == 1);
    stuck = NULL;
    assert(refreshed(0) == 1 && !refreshed(0)); /* refused before: written now, once */
    assert(!unlink(R(STATE_PATH)));
    assert(refreshed(0) == 1 && !strcmp(kept(0), "Oslo"));
    damage("r+", 0, "Q2W1"); /* as long as before, with other contents */
    assert(refreshed(0) == 1);
    damage("a", 0, "0|0|-|0|0|0|0\n"); /* the same, with more after it */
    assert(refreshed(0) == 1);
    assert(!truncate(R(STATE_PATH), 40)); /* the same, cut short */
    assert(refreshed(0) == 1 && !refreshed(0) && !strcmp(kept(0), "Oslo"));
    /* A choice the card already has is a success without a write. */
    press("savecity", "0 59.910000 10.750000");
    assert(!strcmp(said, "Oslo is your Home City"));
    writes = 0;
    press("savecity", "0 59.910000 10.750000");
    assert(!strcmp(said, "Oslo is your Home City") && !writes && updates == 1);

    /* Names in any script, also the longest there can be (63 bytes), are still there at the next launch. */
#define TOWN "\xe4\xba\xac\xe9\x83\xbd\xe5\xb8\x82"
    rt.search_matches[0] = (WeatherGeoResult){ .name = "S\xc3\xa3o Paulo", .latitude = -23.5475, .longitude = -46.63611 };
    rt.search_matches[1] = (WeatherGeoResult){ .name = TOWN TOWN TOWN TOWN TOWN TOWN TOWN,
                                               .latitude = 35.02107, .longitude = 135.75385 };
    press("savecity", "0 -23.547500 -46.636110");
    assert(!strcmp(said, "S\xc3\xa3o Paulo is your Home City"));
    press("savecity", "1 35.021070 135.753850");
    relaunch();
    for (int i = 0; i < 2; ++i) assert(!strcmp(rt.app.locations[i].name, rt.search_matches[i].name));

    /* Cities that cannot be opened or read are still on the card after a refresh and after a press, and the pages say so.
     * The first refresh that can read them brings them back. */
    for (card = CLOSED; card <= BROKEN; ++card) {
        Reply page = { 0 };
        weather_init(&rt.app);
        assert(load_state() == -1);
        news = 25;
        writes = 0;
        rt.pending = 1;
        refresh_worker(NULL);
        assert(rt.error == WEATHER_CARD);
        page_menu(&page);
        assert(strstr(page.rows, "\tHome City\tNot Loaded\t") && strstr(page.rows, "\tSaved City\tNot Loaded\t") && !strstr(page.rows, "Add a City"));
        page = (Reply){ 0 };
        page_settings(&page);
        assert(strstr(page.rows, "\tCities not loaded\t") && strstr(page.rows, "\tHome City\tNot Loaded\t") && strstr(page.rows, "\tSaved City\tNot Loaded\t"));
        press("savecity", "1 -23.547500 -46.636110");
        assert(!strcmp(said, "Couldn't save that place") && !writes && !updates);
        for (int i = 0; i < 2; ++i) assert(!strcmp(kept(i), rt.search_matches[i].name));
        int now = card;
        card = READABLE;
        assert(refreshed(25 + now) == 1);
        for (int i = 0; i < 2; ++i) assert(!strcmp(rt.app.locations[i].name, rt.search_matches[i].name) && !strcmp(kept(i), rt.search_matches[i].name));
        card = now;
    }
    card = READABLE;
    /* Nor are cities in a damaged file written over: whoever repairs it has them back at the next refresh. An empty file has none. */
    static const struct { long at; const char *with; } damages[] = { { 0, "Q2W3" }, { 5, "x" } };
    for (int i = 0; i < 2; ++i) {
        char whole[2048] = "", broken[2048] = "", now[2048] = "";
        read_state(whole);
        damage("r+", damages[i].at, damages[i].with);
        read_state(broken);
        weather_init(&rt.app);
        assert(load_state() == -1);
        news = 27;
        writes = 0;
        rt.pending = 1;
        refresh_worker(NULL);
        assert(rt.error == WEATHER_CARD && !writes);
        Reply page = { 0 };
        page_menu(&page);
        assert(strstr(page.rows, "\tHome City\tNot Loaded\t") && strstr(page.rows, "\tSaved City\tNot Loaded\t"));
        press("savecity", "1 -23.547500 -46.636110");
        assert(!strcmp(said, "Couldn't save that place") && !writes && !updates);
        press("clear", "");
        assert(!strcmp(said, "Couldn't remove the Saved City") && !writes);
        read_state(now);
        assert(!strcmp(now, broken));
        damage("w", 0, whole);
        assert(refreshed(28 + i) == 1);
        for (int k = 0; k < 2; ++k) assert(!strcmp(rt.app.locations[k].name, rt.search_matches[k].name) && !strcmp(kept(k), rt.search_matches[k].name));
    }
    {
        char whole[2048] = "";
        read_state(whole);
        damage("w", 0, "");
        weather_init(&rt.app);
        assert(load_state() == -1 && !rt.unread && refreshed(0) == 1);
        damage("w", 0, whole);
        relaunch();
    }
    /* Nor does what is left of the standalone app take the place of anything newer that cannot be looked for. */
    snprintf(path, sizeof path, "mkdir '%s/mnt/mmc/.weather'", root);
    assert(!system(path));
    for (int i = 0; i < 2; ++i) {
        snprintf(path, sizeof path, "%s/mnt/mmc/.weather/%s", root, i ? "manual-home" : "state");
        FILE *file = fopen(path, "w");
        assert(file && fputs("Q2W1\n0|1|Lima|-12|-77|0|0|0|0|0\n1|0|-|0|0|0|0|0|0|0\n", file) >= 0 && !fclose(file));
    }
    assert(!unlink(R(MANUAL_HOME_PATH)));
    hidden = ".migrated";
    assert(!load_state() && !manual_home_enabled());
    assert(!unlink(R(q2_app_path("weather/.migrated"))));
    hidden = "state";
    assert(!load_state());
    hidden = NULL;
    for (int i = 0; i < 2; ++i) assert(!strcmp(kept(i), rt.search_matches[i].name));

    /* So is ordinary weather: a clear sky (code 0) at 0 degrees, and 100 % or 0 % of what is counted in percent.
     * And a thunderstorm with hail, the highest code (99); an answer without the humidity is kept as 0. */
    WeatherLocation *home = &rt.app.locations[0], *saved = &rt.app.locations[1];
    home->valid = home->forecast_valid = 1;
    home->temperature_c = home->weather_code = 0;
    home->humidity = 100;
    for (int i = 0; i < Q2_FORECAST_DAYS; ++i)
        home->days[i] = (WeatherDay){ .date = "2026-12-21", .precipitation_pct = i ? 0 : 100, .weather_code = i ? 0 : 99 };
    saved->valid = 1;
    saved->temperature_c = saved->humidity = 0;
    saved->weather_code = 99;
    assert(save_state());
    relaunch();
    Reply page = { 0 };
    page_location(&page, "0");
    assert(strstr(page.rows, "\t0\xc2\xb0 Clear\t") && strstr(page.rows, "Humidity 100%25"));
    assert(strstr(page.rows, "Rain 100%25") && strstr(page.rows, "Rain 0%25"));
    page_location(&page, "1");
    assert(strstr(page.rows, "\t0\xc2\xb0 Thunderstorms\t"));

    /* A translation is shown as it is, never read as a printf format: the language file is on the card too. */
    static const char pack[] = "Q2L2\1\0\1\0" "\x1c\0\0\0\x2f\0\0\0" "\1\0\0\0\0\0\0\0\x1c\0\0\0" "Saved City removed\0" "50%% off";
    static const struct { const char *name, *bytes; size_t size; } files[] = {
        { "config.ini", "[Q2POD]\nLANG=xx\n", 16 }, { "q2-lang-xx.tsv", "#", 1 }, { "xx.menu.q2l", pack, sizeof pack } };
    for (int i = 0; i < 3; ++i) {
        snprintf(path, sizeof path, "%s/%s", root, files[i].name);
        FILE *file = fopen(path, "wb");
        assert(file && fwrite(files[i].bytes, 1, files[i].size, file) == files[i].size && !fclose(file));
    }
    assert(q2l_init_menu(root, root));
    press("clear", "");
    assert(!strcmp(said, "50%% off"));
    assert(!q2l_init_menu("/nonexistent", root));

    snprintf(path, sizeof path, "rm -rf '%s'", root);
    assert(!system(path));
    puts("Weather city save checks passed");
    return 0;
}
