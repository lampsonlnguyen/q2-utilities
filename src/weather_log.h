/* SPDX-License-Identifier: MIT */
#ifndef Q2_WEATHER_LOG_H
#define Q2_WEATHER_LOG_H
#include <stdio.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The menu proxy and Weather worker share one card log. Never wait on another
 * writer for diagnostics. Closing the file flushes the record and drops the lock. */
static void weather_write_log(const char *category, const char *detail) {
#if defined(HOST) || defined(HOST_TEST)
    const char *path = "build/weather.log";
#else
    const char *path = q2_app_path("weather/weather.log");
#endif
    char line[256];
    int n = snprintf(line, sizeof line, "%ld %.32s: %.160s\n", (long)time(NULL), category,
                     detail ? detail : "");
    if (n <= 0 || (size_t)n >= sizeof line) return;
    FILE *f = fopen(path, "ab");
    if (!f) return;
    int fd = fileno(f);
    struct stat st;
    if (!flock(fd, LOCK_EX | LOCK_NB) && !fstat(fd, &st) &&
        (st.st_size <= 64 * 1024 - n || !ftruncate(fd, 0)))
        fwrite(line, 1, (size_t)n, f);
    fclose(f);
}
#endif
