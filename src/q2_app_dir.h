/* q2_app_dir.h: where this card app lives, with Q2 Pod's relocatable app folders.
 *
 * Q2 Pod 2.x can keep an app in /mnt/mmc/.q2/apps/<id>/ instead of /mnt/mmc/.<id>/ when its
 * q2app says relocatable=1, and it passes the folder in Q2_APP_DIR. Older firmware sets nothing.
 * See https://github.com/DiamondBond/q2-pod/blob/main/docs/apps.md#app-directory
 *
 * q2_app_dir()           this app's folder: Q2_APP_DIR when it holds our program (another app
 *                        that starts us passes its own) or is not there now, else the program's
 *                        folder, else the root's.
 * q2_app_path("state")   "<app dir>/state", from a ring of 16 buffers, so a few can be used in
 *                        one call (rename(q2_app_path("x.new"), q2_app_path("x"))).
 * q2_other_app_dir(id)   another app's folder by the firmware's rule: .q2/apps/<id> when its
 *                        program is there and its q2app says relocatable=1, else /mnt/mmc/.<id>.
 * q2_other_app_path(id, "state")  a file in it.
 * Q2_APP_DIR_NO_EXE skips the program's folder (host tests under a fake card root).
 * The rings are per thread. Header-only; define Q2_APP_ID ("example") before including it. */
#ifndef Q2_APP_DIR_H
#define Q2_APP_DIR_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#ifndef Q2_APP_ID
#error "define Q2_APP_ID before including q2_app_dir.h"
#endif
#if defined(HOST) && !defined(Q2_APP_DIR_NO_EXE)   /* these apps' host builds */
#define Q2_APP_DIR_NO_EXE
#endif
#ifndef Q2_CARD_ROOT
#define Q2_CARD_ROOT "/mnt/mmc"
#endif

static __attribute__((unused)) int q2_is_file_(const char *path) {
    struct stat st;
    return !stat(path, &st) && S_ISREG(st.st_mode);
}

/* Whether dir holds program q2-<id>. */
static __attribute__((unused)) int q2_holds_(const char *dir, const char *id) {
    char p[512];
    return snprintf(p, sizeof p, "%s/q2-%s", dir, id) < (int)sizeof p && q2_is_file_(p);
}

static __attribute__((unused)) const char *q2_app_dir(void) {
    static char dir[448];
    if (*dir) return dir;
    const char *env = getenv("Q2_APP_DIR");
    /* One that is not there cannot be judged: the card is out for a moment, and this answer is kept. */
    if (env && *env && strlen(env) < sizeof dir && (access(env, F_OK) || q2_holds_(env, Q2_APP_ID))) {
        snprintf(dir, sizeof dir, "%s", env);
    } else {
#if !defined(Q2_APP_DIR_NO_EXE) && (defined(__USE_XOPEN_EXTENDED) || defined(__USE_XOPEN2K) || !defined(__GLIBC__))
        ssize_t n = readlink("/proc/self/exe", dir, sizeof dir - 1);
#else   /* strict ISO C on glibc hides readlink: Q2_APP_DIR or the root's folder */
        long n = 0;
#endif
        char *slash = n > 0 ? (dir[n] = 0, strrchr(dir, '/')) : NULL;
        if (slash && !strcmp(slash + 1, "q2-" Q2_APP_ID) && slash > dir) *slash = 0;
        else snprintf(dir, sizeof dir, Q2_CARD_ROOT "/." Q2_APP_ID);
    }
    size_t l = strlen(dir);
    while (l > 1 && dir[l - 1] == '/') dir[--l] = 0;
    return dir;
}

static __attribute__((unused)) const char *q2_app_path(const char *name) {
    static __thread char ring[16][512];
    static __thread unsigned next;
    char *out = ring[next++ % 16];
    snprintf(out, sizeof ring[0], "%s/%s", q2_app_dir(), name);
    return out;
}

static __attribute__((unused)) const char *q2_other_app_dir(const char *id) {
    static __thread char ring[4][160];
    static __thread unsigned next;
    char *out = ring[next++ % 4];
    snprintf(out, sizeof ring[0], Q2_CARD_ROOT "/.q2/apps/%s", id);
    if (q2_holds_(out, id)) {
        char p[200], raw[512] = {0};
        snprintf(p, sizeof p, "%s/q2app", out);
        FILE *f = fopen(p, "r");
        size_t n = f ? fread(raw, 1, 510, f) : 0;
        if (f) fclose(f);
        raw[n] = 0;
        for (char *line = strtok(raw, "\n"); line; line = strtok(NULL, "\n"))
            if (!strcmp(line, "relocatable=1") || !strcmp(line, "relocatable=1\r")) return out;
    }
    snprintf(out, sizeof ring[0], Q2_CARD_ROOT "/.%s", id);
    return out;
}

/* "<another app's folder>/name", from its own ring of 8 buffers. */
static __attribute__((unused)) const char *q2_other_app_path(const char *id, const char *name) {
    static __thread char ring[8][256];
    static __thread unsigned next;
    char *out = ring[next++ % 8];
    snprintf(out, sizeof ring[0], "%s/%s", q2_other_app_dir(id), name);
    return out;
}

#endif
