/* SPDX-License-Identifier: GPL-3.0-only */
/* A sync that brings the events already on the card must not write them again, and every other one must. */
#include "../src/calendar_cache.h"
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char folder[] = "/tmp/q2-calendar-cache-XXXXXX", path[64];

static char synced[2][400]; /* what was written out to the card last, and before that, by the names that they had then */
static int syncs;
int fsync(int fd)
{
    char link[32];
    memcpy(synced[1], synced[0], sizeof *synced);
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    ssize_t n = readlink(link, synced[0], sizeof *synced - 1);
    synced[0][n > 0 ? n : 0] = 0;
    ++syncs;
    return 0;
}

/* Every write makes a new file and renames it, so the file's number tells whether there was one. */
static ino_t file(void)
{
    struct stat st;
    assert(stat(path, &st) == 0);
    return st.st_ino;
}
static void put(const char *bytes, size_t n)
{
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(bytes, 1, n, f) == n && fclose(f) == 0);
}
static int holds(const char *text)
{
    struct stat st;
    char *body = calendar_cache_read(path);
    int same = body && !strcmp(body, text) && stat(path, &st) == 0 && (size_t)st.st_size == strlen(text);
    free(body);
    return same;
}
static void save(const char *text, int written)
{
    ino_t before = file();
    syncs = 0;
    assert(calendar_cache_write(path, text) == 1);
    assert(holds(text));
    assert((file() != before) == written);
    /* The new file, then after it was renamed the same again and its folder: until then FAT has the old one for half a minute. */
    assert(syncs == written * 3 && (!written || (!strcmp(synced[1], path) && !strcmp(synced[0], folder))));
}

int main(void)
{
    assert(mkdtemp(folder));
    snprintf(path, sizeof path, "%s/calendar.json", folder);
    const char *events = "Q2CAL/1\n2026-01-01\t2026-01-01\tAll day\tNew Year\n";

    assert(calendar_cache_write(path, events) == 1 && holds(events)); /* nothing saved yet */
    for (int i = 0; i < 3; ++i)
        save(events, 0);
    save("Q2CAL/1\n2026-01-01\t2026-01-01\tAll day\tNew Year\n2026-01-02\t2026-01-02\tAll day\tDentist\n", 1);
    save(events, 1);                                                  /* the start of what was saved */
    save("Q2CAL/1\n2026-01-01\t2026-01-01\tAll day\tNew Yeah\n", 1); /* as long as what was saved */
    save("Q2CAL/1\n", 1);
    save("Q2CAL/1\n", 0);

    /* A damaged file is replaced, also where the damage only follows the right text or has the right size. */
    put("Q2CAL/1\n\0junk", 13);
    save("Q2CAL/1\n", 1);
    put("Q2CAL/1\n\n\n", 10);
    save("Q2CAL/1\n", 1);
    put("Q2CAL/1\0", 8);
    save("Q2CAL/1\n", 1);
    put("", 0);
    save("Q2CAL/1\n", 1);
    save("", 1);
    save("", 0);

    char *large = malloc(1024 * 1024 + 2);
    assert(large);
    memset(large, 'x', 1024 * 1024 + 1);
    large[1024 * 1024 + 1] = 0;
    assert(calendar_cache_write(path, large) == 0 && holds(""));
    large[1024 * 1024] = 0;
    save(large, 1);
    save(large, 0);
    large[1024 * 1024 - 1] = 'y'; /* only the last letter differs */
    save(large, 1);
    static const int sizes[] = {4095, 4096, 4097, 8192}; /* around the size of the pieces it compares */
    for (int i = 0; i < 4; ++i) {
        large[sizes[i]] = 0;
        save(large, 1);
        save(large, 0);
        large[sizes[i]] = 'x';
    }
    free(large);

    assert(calendar_cache_write(NULL, events) == 0 && calendar_cache_write(path, NULL) == 0);
    syncs = 0;
    assert(calendar_cache_clear(path) == 1 && access(path, F_OK) && syncs == 1 && !strcmp(synced[0], folder)); /* gone for good */
    assert(rmdir(folder) == 0); /* and no half-written copy is left */
    assert(calendar_cache_write(path, events) == 0);
    puts("Calendar cache checks passed");
    return 0;
}
