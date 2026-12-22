/* SPDX-License-Identifier: GPL-3.0-only
 * Disconnecting Google Calendar leaves no event text on the card, not even in the half-written copy
 * a power cut or a killed app leaves behind, which the next sync removes as well. The real sync and
 * cache code runs on a scratch folder.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int cut;            /* the power goes while the copy is being written out */
static const char *stuck;  /* a file with this in its name cannot be deleted */

static int test_fsync(int fd)
{
    if (cut) raise(SIGKILL);
    return fsync(fd);
}
static int test_unlink(const char *path)
{
    if (stuck && strstr(path, stuck)) {
        errno = EIO;
        return -1;
    }
    return unlink(path);
}
#define fsync test_fsync
#define unlink test_unlink
#include "../src/calendar_cache.c"
#include "../src/calendar_sync.c"
#undef unlink

#define EVENTS "Q2CAL/1\n2026-12-21\t2026-12-21\t09:00-10:00\tPrivate appointment\n"

static int helper; /* what the helper and vault answer to Disconnect */
int calendar_pair_begin(const char *base, char *url, unsigned size) { (void)base; (void)url; (void)size; return -1; }
int calendar_pair_status(const char *base) { (void)base; return -1; }
int calendar_pair_disconnect(const char *base) { (void)base; return helper; }
int calendar_vault_get(char *token, unsigned size) { snprintf(token, size, "credential"); return 1; }
int calendar_cancelled; /* calendar_http.c's */
int calendar_request(const char *base, const char *endpoint, const char *token, int post, char **body)
{
    (void)base; (void)token;
    assert(!strcmp(endpoint, "/events-native") && !post);
    *body = strdup(EVENTS);
    return 200;
}

static char folder[] = "/tmp/q2-calendar-XXXXXX", cache[64];

static enum calendar_sync_result run(enum calendar_operation op)
{
    assert(calendar_operation_start(op, "https://helper.test", cache));
    enum calendar_sync_result result;
    while ((result = calendar_sync_poll()) == CAL_SYNC_BUSY) usleep(1000);
    return result;
}
static void write_file(const char *name, const char *text)
{
    char path[320];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    FILE *file = fopen(path, "w");
    assert(file && fputs(text, file) >= 0 && !fclose(file));
}
/* The names in the folder, in order, and how many of the files hold event text. */
static int look(char *names, size_t size)
{
    struct dirent **list;
    int count = scandir(folder, &list, NULL, alphasort), private = 0;
    assert(count >= 2);
    names[0] = 0;
    for (int i = 0; i < count; ++i) {
        if (list[i]->d_name[0] != '.') {
            char path[320], text[256] = "";
            snprintf(path, sizeof path, "%s/%s", folder, list[i]->d_name);
            FILE *file = fopen(path, "r");
            assert(file);
            text[fread(text, 1, sizeof text - 1, file)] = 0;
            fclose(file);
            private += strstr(text, "Private appointment") != NULL;
            snprintf(names + strlen(names), size - strlen(names), "%s ", list[i]->d_name);
        }
        free(list[i]);
    }
    free(list);
    return private;
}
/* A real save of changed events, killed after the text is written and before it takes the cache's name. */
static void interrupted_save(void)
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        cut = 1;
        calendar_cache_write(cache, EVENTS "2026-01-03\t2026-01-03\tAll day\tMoved\n");
        _exit(0);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
}

int main(void)
{
    char names[1024];
    assert(mkdtemp(folder));
    snprintf(cache, sizeof cache, "%s/calendar.json", folder);
    static const char kept[] = "calendar-server.txt calendar.json.old.txt calendar.jsonx.abcdef tasks.tsv ";
    write_file("calendar-server.txt", "https://helper.test\n");
    write_file("calendar.json.old.txt", "mine");
    write_file("calendar.jsonx.abcdef", "mine");
    write_file("tasks.tsv", "0\tMine\n");

    assert(run(CAL_OP_SYNC) == CAL_SYNC_OK);
    assert(look(names, sizeof names) == 1);
    interrupted_save();
    write_file("calendar.json.a1B2c3", EVENTS);
    assert(look(names, sizeof names) == 3); /* the cache and two leftovers */

    /* A sync removes them, also when it brings nothing new. One that cannot be deleted does not stop it. */
    stuck = "calendar.json.a1B2c3";
    assert(run(CAL_OP_SYNC) == CAL_SYNC_OK && look(names, sizeof names) == 2);
    stuck = NULL;
    assert(run(CAL_OP_SYNC) == CAL_SYNC_OK && look(names, sizeof names) == 1);
    write_file("calendar.json.a1B2c3", EVENTS);
    write_file("calendar.json", "Q2CAL/1\n");
    assert(run(CAL_OP_SYNC) == CAL_SYNC_OK && look(names, sizeof names) == 1);
    assert(!strcmp(names, "calendar-server.txt calendar.json calendar.json.old.txt calendar.jsonx.abcdef tasks.tsv "));

    interrupted_save();
    write_file("calendar.json.a1B2c3", EVENTS);
    assert(look(names, sizeof names) == 3);

    /* Still connected: nothing is thrown away. */
    helper = -1;
    assert(run(CAL_OP_DISCONNECT) == CAL_SYNC_ERROR);
    assert(look(names, sizeof names) == 3);

    /* A copy that cannot be deleted is not reported as disconnected. */
    helper = 1;
    char pattern[80];
    glob_t left;
    snprintf(pattern, sizeof pattern, "%s.??????", cache);
    assert(!glob(pattern, 0, NULL, &left) && left.gl_pathc == 2);
    stuck = left.gl_pathv[0];
    assert(run(CAL_OP_DISCONNECT) == CAL_SYNC_ERROR);
    assert(look(names, sizeof names) == 1); /* the others are gone all the same */
    stuck = NULL;
    globfree(&left);

    assert(run(CAL_OP_DISCONNECT) == CAL_SYNC_AUTH);
    assert(look(names, sizeof names) == 0);
    assert(!strcmp(names, kept));

    /* With nothing saved, and with only the cache, as before. */
    assert(run(CAL_OP_DISCONNECT) == CAL_SYNC_AUTH);
    assert(run(CAL_OP_SYNC) == CAL_SYNC_OK);
    stuck = "calendar.json";
    assert(run(CAL_OP_DISCONNECT) == CAL_SYNC_ERROR);
    stuck = NULL;
    assert(run(CAL_OP_DISCONNECT) == CAL_SYNC_AUTH);
    assert(look(names, sizeof names) == 0 && !strcmp(names, kept));

    /* A name too long to search for is refused, not cut short. */
    char longest[600];
    memset(longest, 'a', sizeof longest - 1);
    longest[0] = '/';
    longest[sizeof longest - 1] = 0;
    assert(!calendar_cache_clear(longest));

    static const char *const mine[] = {"calendar-server.txt", "calendar.json.old.txt", "calendar.jsonx.abcdef", "tasks.tsv"};
    for (unsigned i = 0; i < sizeof mine / sizeof mine[0]; ++i) {
        char path[320];
        snprintf(path, sizeof path, "%s/%s", folder, mine[i]);
        assert(!unlink(path));
    }
    assert(!rmdir(folder));
    puts("Calendar disconnect checks passed");
    return 0;
}
