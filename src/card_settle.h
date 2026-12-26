/* SPDX-License-Identifier: MIT */
#ifndef Q2_CARD_SETTLE_H
#define Q2_CARD_SETTLE_H

#include <fcntl.h>
#include <libgen.h>
#include <stdio.h>
#include <unistd.h>

/* After a file was renamed over the one before: FAT and exFAT write the new name some 30 seconds later, and a power cut
 * until then brings the old file back, or none. Write it now: the file, then its folder. */
static inline void card_settle(const char *path) {
    char folder[512];
    snprintf(folder, sizeof folder, "%s", path);
    for (int i = 0; i < 2; ++i) {
        int fd = open(i ? dirname(folder) : path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        fsync(fd);
        close(fd);
    }
}

#endif
