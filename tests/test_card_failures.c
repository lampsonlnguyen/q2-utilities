/* SPDX-License-Identifier: GPL-3.0-only
 * Tasks, cities and counters on a card that fails: every step of saving is refused once, and files are read back
 * damaged. Whatever happens, the file on the card stays whole and the screen shows what the file holds.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define ROOT "build/host/card-failures"
#define TASKS ROOT "/tasks.tsv"
#define CLOCKS TASKS ".clocks"
#define COUNTERS ROOT "/counters.tsv"

enum { NOTHING, NO_TEMP, NO_STREAM, NO_WRITE, NO_SYNC, NO_CLOSE, NO_RENAME, FAILURES };
static int fails;
static bool power_cut; /* while the new file is written */
static int card_open(const char *path, int flags, ...)
{
    if (!(flags & O_CREAT)) return open(path, flags);
    if (fails == NO_TEMP) return errno = EROFS, -1;
    assert(flags & O_EXCL);
    va_list args;
    va_start(args, flags);
    int mode = va_arg(args, int);
    va_end(args);
    return open(path, flags, mode);
}
static FILE *card_stream(int fd, const char *mode)
{
    if (fails == NO_STREAM) return NULL;
    if (fails == NO_WRITE) {
        int full = open("/dev/full", O_WRONLY);
        assert(full >= 0 && dup2(full, fd) == fd);
        close(full);
    }
    return fdopen(fd, mode);
}
static char written[4096]; /* what was written out to the card and renamed, in turn */
static int card_sync(int fd)
{
    if (power_cut) _exit(0);
    char link[32], path[256] = "";
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    assert(readlink(link, path, sizeof path - 1) > 0);
    strcat(written, strrchr(path, '/'));
    return fails == NO_SYNC ? (errno = EIO, -1) : fails == NO_WRITE ? 0 : fsync(fd);
}
static int card_close(FILE *f) { int r = fclose(f); return fails == NO_CLOSE ? EOF : r; }
static int card_rename(const char *from, const char *to)
{
    if (fails == NO_RENAME) return errno = EIO, -1;
    strcat(written, " renamed");
    return rename(from, to);
}

#define open card_open
#define fdopen card_stream
#define fsync card_sync
#define fclose card_close
#define rename card_rename
#include "../src/app.c"
#undef open
#undef fdopen
#undef fclose

static struct app app;
static const struct tm today = { .tm_year = 126, .tm_mday = 1 };
static uint32_t pixels[WIDTH * HEIGHT];
static void does(const char *message) { app_input(&app, message, 1000, &today); app_draw(&app, pixels, HEIGHT, 1000, 0, &today); }

static void put(const char *path, const char *text, size_t size)
{
    FILE *f = fopen(path, "w");
    assert(f && fwrite(text, 1, size, f) == size && !fclose(f));
}
/* The card holds exactly this file, and nothing half-written beside it. */
static bool holds(const char *path, const char *text, size_t size, int count)
{
    static char now[8192];
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(now, 1, sizeof now, f) : 0;
    if (f) fclose(f);
    int files = 0;
    DIR *d = opendir(ROOT);
    for (struct dirent *e; (e = readdir(d));) files += e->d_name[0] != '.';
    closedir(d);
    if (n != size || memcmp(now, text, n) || files != count) fprintf(stderr, "failure %d: %d files, %.*s\n", fails, files, (int)n, now);
    return n == size && !memcmp(now, text, n) && files == count;
}
/* Renaming the new file is not the end: without it and its folder written out once more, FAT has the old list for half a
 * minute, or none, and a power cut brings that back. */
static bool settled(const char *file)
{
    char end[64];
    snprintf(end, sizeof end, " renamed/%s/card-failures", file);
    size_t all = strlen(written), last = strlen(end);
    bool ok = all > last && !strcmp(written + all - last, end);
    if (!ok) fprintf(stderr, "written: %s\n", written);
    *written = 0;
    return ok;
}
static void fresh(const char *tasks)
{
    *written = 0;
    assert(!system("rm -rf " ROOT " && mkdir -p " ROOT));
    fails = NOTHING;
    if (tasks) put(TASKS, tasks, strlen(tasks));
    app_init(&app, TASKS);
}
static void new_task(const char *text)
{
    list_open(&app, TODO, app.task_count);
    does("k u 218");
    assert(app.screen == EDIT_TASK && !*app.draft && !app.save_failed);
    strcpy(app.draft, text);
    app.focus = T9_DONE;
    does("k u 218");
}
/* Done or Mark Open for this task (act 0), or Delete and its confirmation (act 1). */
static void act_on(int task, int act)
{
    list_open(&app, TODO, task);
    does("k u 218");
    assert(app.screen == TASK_ACTIONS && app.task_index == task);
    app.focus = act;
    does("k u 218");
    if (act) {
        assert(app.confirm == CONFIRM_DELETE);
        does("w -28");
        does("k u 218");
    }
    assert(!app.confirm && app.screen == TODO);
}

#define THREE "0\tBread\n1\tCall Kim\n0\tWater the plants\n"
static bool three(void)
{
    return app.task_count == 3 && !strcmp(app.tasks[0].text, "Bread") && !app.tasks[0].done && !strcmp(app.tasks[1].text, "Call Kim") &&
           app.tasks[1].done && !strcmp(app.tasks[2].text, "Water the plants") && !app.tasks[2].done;
}
static void check_tasks(void)
{
    for (int failure = 1; failure < FAILURES; ++failure) {
        fresh(THREE);
        assert(three() && !app.load_failed);
        fails = failure;
        for (int task = 0; task < 3; ++task)
            for (int act = 0; act < 2; ++act) {
                act_on(task, act);
                assert(app.save_failed && three() && app.focus == task && holds(TASKS, THREE, strlen(THREE), 1));
            }
        /* What was typed is still there, to try again. */
        new_task("  Feed the cat ");
        assert(app.save_failed && three() && app.screen == EDIT_TASK && !strcmp(app.draft, "  Feed the cat ") && holds(TASKS, THREE, strlen(THREE), 1));
        fails = NOTHING;
        does("k u 218");
        assert(!app.save_failed && settled("tasks.tsv") && app.screen == TODO && app.focus == 3 && holds(TASKS, THREE "0\tFeed the cat\n", strlen(THREE) + 15, 1));
        act_on(1, 0);
        assert(settled("tasks.tsv"));
        act_on(0, 1);
        assert(settled("tasks.tsv"));
        const char *left = "0\tCall Kim\n0\tWater the plants\n0\tFeed the cat\n";
        assert(!app.save_failed && holds(TASKS, left, strlen(left), 1));
        app_init(&app, TASKS);
        assert(app.task_count == 3 && !strcmp(app.tasks[0].text, "Call Kim") && !app.tasks[0].done);
    }
    fresh(THREE);
    new_task("    ");
    assert(three() && app.screen == EDIT_TASK && holds(TASKS, THREE, strlen(THREE), 1)); /* nothing typed */
    fresh(NULL);
    new_task("First");
    assert(!app.load_failed && holds(TASKS, "0\tFirst\n", 8, 1));

    char deep[600];
    memset(deep, 'x', sizeof deep);
    deep[508] = 0; /* no room for a temporary file's name */
    app_init(&app, deep);
    app.load_failed = false;
    new_task("Lost");
    assert(app.save_failed && !app.task_count);
}

/* A list that was not read whole is never written over. */
static void check_damage(void)
{
    char many[33 * 8 + 1] = "", letters[200];
    for (int i = 0; i < 33; ++i) sprintf(many + strlen(many), "0\tT%03d\n", i);
    memset(letters, 'a', sizeof letters);
    letters[0] = '0';
    letters[1] = '\t';
    letters[143] = '\n'; /* 141 letters, one more than a task holds */
    static const struct { const char *text; size_t size; } odd[] = {
        { "0\tgood\nbroken\n1\tlater\n", 22 }, { "0\tgood\n2\tother\n", 15 }, { "0\tgood\n0 space\n", 15 }, { "0\tgood\n0\t\n", 10 },
        { "0\tgood\n0\tno end", 15 }, { "0\tgood\n\n0\tlater\n", 16 }, { "0\tgo\0od\n", 9 },
        { "0\tgood\rbad\n0\tlater\n", 19 }, { "0\tBread\r1\tCall Kim\r", 19 } }; /* only a line feed ends a line */
    for (unsigned i = 0; i < sizeof odd / sizeof *odd + 2; ++i) {
        const char *text = i < sizeof odd / sizeof *odd ? odd[i].text : i % 2 ? many : letters;
        size_t size = i < sizeof odd / sizeof *odd ? odd[i].size : i % 2 ? strlen(many) : 144;
        fresh(NULL);
        put(TASKS, text, size);
        app_init(&app, TASKS);
        assert(app.load_failed);
        int count = app.task_count;
        if (count) {
            act_on(0, 0);
            assert(app.save_failed && !app.tasks[0].done);
            act_on(0, 1);
            assert(app.save_failed);
        }
        if (count < TASK_LIMIT) new_task("New");
        assert(app.task_count == count && holds(TASKS, text, size, 1));
    }
    /* Saved on a computer, it is whole all the same. */
    for (int i = 0; i < 2; ++i) {
        fresh(i ? "0\tBread\r\n1\tCall Kim\r\n0\tWater the plants\r\n" : "0\tBread\r\r\n1\tCall Kim\r\r\n0\tWater the plants\r\r\n");
        assert(!app.load_failed && three());
    }
    /* 32 tasks of 140 letters are a whole list. */
    static char full[TASK_LIMIT * 143 + 1];
    for (int i = 0; i < TASK_LIMIT; ++i) sprintf(full + i * 143, "%d\t%0140d\n", i % 2, i);
    fresh(full);
    assert(!app.load_failed && app.task_count == TASK_LIMIT && strlen(app.tasks[31].text) == TASK_LENGTH);
    act_on(31, 0);
    full[31 * 143] = '0';
    assert(!app.save_failed && holds(TASKS, full, sizeof full - 1, 1));
    fresh(NULL);
    assert(!mkdir(TASKS, 0755)); /* it opens, but gives nothing */
    app_init(&app, TASKS);
    assert(app.load_failed && !app.task_count);
}

static int city(const char *code)
{
    for (int i = 0; i < WC_MAP_COUNT; ++i)
        if (!strcmp(WC_CITIES[WC_MAP_ORDER[i]].code, code)) return i;
    assert(0);
    return -1;
}
static void add_city(const char *code)
{
    list_open(&app, WORLD_CLOCK, app.wc_count);
    does("k u 218");
    assert(app.screen == WC_MAP);
    app.wc_map = city(code);
    does("k u 218");
    assert(app.screen == WORLD_CLOCK);
}
static void check_cities(void)
{
    for (int failure = 1; failure < FAILURES; ++failure) {
        fresh(NULL);
        add_city("TYO");
        assert(!app.wc_save_failed && settled("tasks.tsv.clocks") && app.wc_count == 1 && holds(CLOCKS, "TYO\n", 4, 1));
        fails = failure;
        add_city("HNL");
        assert(app.wc_save_failed && holds(CLOCKS, "TYO\n", 4, 1));
        fails = NOTHING;
        app_init(&app, TASKS);
        add_city("HNL");
        assert(!app.wc_save_failed && app.wc_count == 2 && app.focus == 1 && holds(CLOCKS, "TYO\nHNL\n", 8, 1));
        add_city("TYO"); /* it is there: shown, not added twice */
        assert(app.wc_count == 2 && app.focus == 0 && holds(CLOCKS, "TYO\nHNL\n", 8, 1));
        app_init(&app, TASKS);
        assert(app.wc_count == 2 && app.wc_saved[1] == WC_MAP_ORDER[city("HNL")]);
    }
    fresh(NULL);
    put(CLOCKS, "HNL\nNOWHERE\nHNL\nTYO\n", 20); /* an unknown one, and one twice */
    app_init(&app, TASKS);
    assert(app.wc_count == 2 && app.wc_saved[0] == WC_MAP_ORDER[city("HNL")] && app.wc_saved[1] == WC_MAP_ORDER[city("TYO")]);
    app_open_tool(&app, WORLD_CLOCK);
    does("k u 218"); /* the first city's page, and back to it */
    assert(app.screen == WC_DETAIL && app.wc_selected == WC_MAP_ORDER[city("HNL")]);
    does("k u 170");
    assert(app.screen == WORLD_CLOCK && !app.focus); /* now over Tokyo to Add Time Zone: the map opens on Tokyo */
    does("w -28");
    does("w -28");
    assert(app.focus == 2);
    does("k u 218");
    assert(app.screen == WC_MAP && app.wc_map == city("TYO"));
}

static void check_city_retry(void)
{
    /* The map knows four cities. The other two belong to another version of the app. */
    static const char before[] = "HNL\nEurope/Old_Name\nTYO\nLON\nAsia/New_Name\nLAX\n";
    static const char after[] = "HNL\nLON\nLAX\nEurope/Old_Name\nAsia/New_Name\n";
    const int saved[] = { WC_MAP_ORDER[city("HNL")], WC_MAP_ORDER[city("TYO")],
                          WC_MAP_ORDER[city("LON")], WC_MAP_ORDER[city("LAX")] };
    for (int failure = NO_TEMP; failure < FAILURES; ++failure) {
        fresh(NULL);
        put(CLOCKS, before, sizeof before - 1);
        app_init(&app, TASKS);
        assert(!app.wc_load_failed && app.wc_count == 4);
        app.wc_selected = saved[1];
        fails = failure;
        wc_remove(&app);
        assert(app.wc_save_failed && app.wc_count == 4 && app.focus == 1);
        for (int i = 0; i < 4; ++i) assert(app.wc_saved[i] == saved[i]);
        assert(holds(CLOCKS, before, sizeof before - 1, 1));

        /* Retry from the same list. Reloading first would hide a bad rollback. */
        fails = NOTHING;
        does("k u 218");
        assert(app.screen == WC_DETAIL && app.wc_selected == saved[1]);
        wc_remove(&app);
        assert(!app.wc_save_failed && app.wc_count == 3 && holds(CLOCKS, after, sizeof after - 1, 1));
        app_init(&app, TASKS);
        assert(!app.wc_load_failed && app.wc_count == 3);
        assert(app.wc_saved[0] == saved[0] && app.wc_saved[1] == saved[2] && app.wc_saved[2] == saved[3]);
    }
}

/* A city that only an older or a newer version has is not shown. It stays in the file for that one, whatever is added or removed here. */
static void check_unknown_cities(void)
{
    static const char before[] = "HNL\nEurope/Old_Name\nTYO\nAsia/New_Name\n", added[] = "HNL\nTYO\nLON\nEurope/Old_Name\nAsia/New_Name\n",
                      after[] = "TYO\nLON\nEurope/Old_Name\nAsia/New_Name\n";
    fresh(NULL);
    put(CLOCKS, before, sizeof before - 1);
    app_init(&app, TASKS);
    assert(app.wc_count == 2 && !app.wc_load_failed);
    add_city("LON");
    assert(!app.wc_save_failed && app.wc_count == 3 && holds(CLOCKS, added, sizeof added - 1, 1));
    app_init(&app, TASKS);
    app.wc_selected = app.wc_saved[0];
    wc_remove(&app);
    assert(!app.wc_save_failed && app.wc_count == 2 && holds(CLOCKS, after, sizeof after - 1, 1));

    /* Behind a whole list of 64 too. More of them than there is room for: the file stays as it is. */
    static char codes[65 * 64 + 1024];
    for (int many = 0; many < 2; ++many) {
        *codes = 0;
        for (int i = 0; i < 64; ++i) strcat(strcat(codes, WC_CITIES[i].code), "\n");
        for (int i = 0; i < (many ? 32 : 31); ++i) strcat(codes, "Europe/Old_Name\n");
        fresh(NULL);
        put(CLOCKS, codes, strlen(codes));
        app_init(&app, TASKS);
        assert(app.wc_count == 64 && app.wc_load_failed == many);
        app.wc_selected = app.wc_saved[0];
        wc_remove(&app);
        const char *left = many ? codes : strchr(codes, '\n') + 1;
        assert(app.wc_save_failed == many && holds(CLOCKS, left, strlen(left), 1));
    }
}

/* 64 cities are a whole list. Of a longer one the rest is not lost when a city is removed. */
static void check_many_cities(void)
{
    static char codes[65 * 64];
    for (int count = 64; count <= 65; ++count) {
        *codes = 0;
        for (int i = 0; i < count; ++i) strcat(strcat(codes, WC_CITIES[i].code), "\n");
        fresh(NULL);
        put(CLOCKS, codes, strlen(codes));
        app_init(&app, TASKS);
        assert(app.wc_count == 64);
        app.wc_selected = app.wc_saved[0];
        wc_remove(&app);
        const char *left = count == 64 ? strchr(codes, '\n') + 1 : codes;
        assert(app.wc_save_failed == (count == 65) && holds(CLOCKS, left, strlen(left), 1));
    }
}

/* The power goes while the tasks or the cities are saved, again and again: the lists stay, and what is left beside them does
 * not add up, as tasks deleted later could still be read in it. The next save takes it away. */
static void check_power_cuts(void)
{
    const char *left = "1\tCall Kim\n0\tWater the plants\n";
    fresh(THREE);
    for (int i = 0; i < 6; ++i) {
        int status;
        pid_t child = fork();
        if (!child) {
            power_cut = true;
            if (i % 2) add_city("TYO");
            else act_on(0, 1);
            _exit(1);
        }
        assert(child > 0 && waitpid(child, &status, 0) == child && !status);
        assert(holds(TASKS, THREE, strlen(THREE), i ? 3 : 2) && access(CLOCKS, F_OK));
    }
    act_on(0, 1);
    add_city("TYO");
    assert(!app.save_failed && !app.wc_save_failed && holds(TASKS, left, strlen(left), 2) && holds(CLOCKS, "TYO\n", 4, 2));
}

static void check_private_lists(void)
{
    fresh(NULL);
    put(ROOT "/kept", "keep\n", 5);
    assert(!symlink("kept", TASKS ".tmp"));
    assert(!link(ROOT "/kept", CLOCKS ".tmp"));
    mode_t previous = umask(0);
    new_task("First");
    add_city("TYO");
    umask(previous);
    assert(!app.save_failed && !app.wc_save_failed);
    assert(holds(ROOT "/kept", "keep\n", 5, 3));
    assert(holds(TASKS, "0\tFirst\n", 8, 3) && holds(CLOCKS, "TYO\n", 4, 3));
    struct stat st;
    assert(!lstat(TASKS, &st) && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0600);
    assert(!lstat(CLOCKS, &st) && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0600);
}

/* What a slow card is written with is on the screen first; when the card does not take it, all is as before. */
static int looks;
static struct app then;
static void look(struct app *a)
{
    ++looks;
    then = *a;
    assert(!*written); /* nothing was sent to the card yet */
    assert(!a->save_failed && !a->wc_save_failed);
}
static void watched(const char *tasks, int failure)
{
    fresh(tasks);
    fails = failure;
    app.show = look;
    looks = 0;
}
static void check_shown_first(void)
{
    static const int failures[] = { NOTHING, NO_SYNC };
    for (int i = 0; i < 2; ++i) {
        bool failed = i;
        watched(THREE, failures[i]);
        act_on(2, 0);
        assert(looks == 1 && then.screen == TODO && then.focus == 2 && then.tasks[2].done && app.save_failed == failed && app.tasks[2].done == !failed);
        watched(THREE, failures[i]);
        act_on(1, 1);
        assert(looks == 1 && then.screen == TODO && then.focus == 1 && then.task_count == 2 && app.save_failed == failed && app.task_count == 2 + failed);
        watched(THREE, failures[i]);
        list_open(&app, TODO, 3);
        does("k u 218");
        strcpy(app.draft, "Eggs");
        app.focus = T9_DONE;
        does("k u 218");
        assert(looks == 1 && then.screen == TODO && then.focus == 3 && then.task_count == 4 && !strcmp(then.tasks[3].text, "Eggs"));
        assert(app.save_failed == failed && app.task_count == 4 - failed && app.screen == (failed ? EDIT_TASK : TODO));
        assert(!failed || (app.focus == T9_DONE && !strcmp(app.draft, "Eggs"))); /* another try is one press */
        watched(NULL, failures[i]);
        add_city("TYO");
        assert(looks == 1 && then.screen == WORLD_CLOCK && !then.focus && then.wc_count == 1 && app.wc_save_failed == failed && app.wc_count == !failed);
        watched(NULL, NOTHING);
        app.show = NULL;
        add_city("TYO");
        *written = 0;
        app.show = look;
        fails = failures[i];
        app.wc_selected = app.wc_saved[0];
        wc_remove(&app);
        assert(looks == 1 && then.screen == WORLD_CLOCK && !then.wc_count && app.wc_save_failed == failed && app.wc_count == failed);
    }
    /* A list that was not read is not written: no change is shown that cannot be. */
    fresh(NULL);
    assert(!symlink("tasks.tsv", TASKS) && !symlink("tasks.tsv.clocks", CLOCKS));
    app_init(&app, TASKS);
    app.show = look;
    looks = 0;
    add_city("TYO");
    new_task("Eggs");
    assert(!looks && app.wc_save_failed && app.save_failed);
}

static void count_one(void)
{
    extra_action(&app.extra, TOOL_COUNTER, 0, 1000, &today);
    extra_save(&app.extra);
}
static void check_counters(void)
{
    fresh(NULL);
    app.screen = EVENT_COUNTER;
    count_one();
    int counted = app.extra.counter.values[0];
    assert(counted && !app.extra.counter.save_error);
    char path[512];
    strcpy(path, app.extra.counter.path);
    assert(!unlink(path) && !mkdir(path, 0755)); /* nothing can take its place */
    count_one();
    assert(app.extra.counter.save_error);
    does("w 0");
    strcat(path, ".tmp");
    assert(access(path, F_OK));
}

/* Cities and counters that are there but could not be read are never written over: a link to itself does not open, and
 * one to its folder opens but cannot be read. */
static void check_unread(void)
{
    static const char *const clocks[] = { "tasks.tsv.clocks", "." }, *const counters[] = { "counters.tsv", "." };
    char link[32];
    for (int i = 0; i < 2; ++i) {
        fresh(NULL);
        assert(!symlink(clocks[i], CLOCKS) && !symlink(counters[i], COUNTERS));
        app_init(&app, TASKS);
        add_city("TYO");
        assert(app.wc_save_failed && !app.wc_count && readlink(CLOCKS, link, sizeof link) > 0);
        count_one();
        assert(app.extra.counter.save_error && app.extra.counter.values[0] == 1 && readlink(COUNTERS, link, sizeof link) > 0);
    }
}

/* Nor are counters of which a part is damaged: the owner can still put them right on a computer. */
static void check_damaged_counters(void)
{
    static const char *const damaged[] = { "120\n45\n9\n", "120\n45\n9\n7x\n", "120\n45\n9\n10000000\n", "120\n45\n9\n-7\n", "120\n45\n9\n7\n8\n", "A\n", "10000000\n", "-7\n" };
    for (unsigned i = 0; i < sizeof damaged / sizeof *damaged; ++i) {
        size_t size = strlen(damaged[i]);
        fresh(NULL);
        put(COUNTERS, damaged[i], size);
        app_init(&app, TASKS);
        assert(app.extra.counter.load_failed); /* "Not Loaded" */
        count_one();
        assert(app.extra.counter.save_error && holds(COUNTERS, damaged[i], size, 1));
    }
    fresh(NULL);
    put(COUNTERS, "", 0); /* nothing to lose */
    app_init(&app, TASKS);
    count_one();
    assert(!app.extra.counter.save_error && holds(COUNTERS, "1\n0\n0\n0\n", 8, 1));
}

/* A long name wraps between words or, without any, between letters, and says when it is cut. */
static void check_names(void)
{
    char lines[TASK_LINES][TASK_LENGTH + 4], name[TASK_LENGTH + 1], joined[TASK_LENGTH * 2];
    int width = WIDTH - 2 * LOOK.text_x;
    memset(name, 'W', TASK_LENGTH);
    name[TASK_LENGTH] = 0;
    int count = wrap_lines(name, width, lines, TASK_LINES);
    assert(count == TASK_LINES && strstr(lines[count - 1], GLYPH_ELLIPSIS));
    for (int i = 0; i < count; ++i) assert(text_width(BODY, lines[i]) <= width);
    const char *words = "  one two three four five six seven eight nine ten eleven twelve thirteen";
    count = wrap_lines(words, width, lines, TASK_LINES);
    joined[0] = 0;
    for (int i = 0; i < count; ++i) {
        assert(text_width(BODY, lines[i]) <= width && lines[i][0] != ' ' && lines[i][strlen(lines[i]) - 1] != ' ');
        strcat(strcat(joined, i ? " " : ""), lines[i]);
    }
    assert(count > 1 && !strcmp(joined, words + 2)); /* no word is lost or broken */
    count = wrap_lines("MMMMMMMMMMMMMMMM WWWWWWWWWWWWWWWW OOOOOOOOOOOOOOOO QQQQQQQQQQQQQQQQ GGGGGGGGGGGGGGGG DDDDDDDDDDDDDDDD HHHHHHHHHHHHHHHH", width, lines, TASK_LINES);
    assert(count == 6 && strspn(lines[5], "D") == 16 && strstr(lines[5], GLYPH_ELLIPSIS)); /* one word a line: the sixth ends the sixth */
    assert(wrap_lines("", width, lines, TASK_LINES) == 1 && !*lines[0]);
    assert(wrap_lines("WW", 1, lines, TASK_LINES) == 2 && !strcmp(lines[0], "W")); /* narrower than a letter: still ends */
}

int main(void)
{
    app_theme("", "", NULL, 12);
    check_tasks();
    check_damage();
    check_cities();
    check_unknown_cities();
    check_city_retry();
    check_many_cities();
    check_power_cuts();
    check_private_lists();
    check_shown_first();
    check_counters();
    check_unread();
    check_damaged_counters();
    check_names();
    puts("Card failure checks passed");
    return 0;
}
