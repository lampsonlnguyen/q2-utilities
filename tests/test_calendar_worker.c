/* SPDX-License-Identifier: GPL-3.0-only
 * Calendar's background work, from the button to what the screen is told: the app's sync, pairing, vault and cache code
 * together. Only the helper's answers and the vault's end of the socket are stand-ins.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <curl/curl.h>
#include <dirent.h>
#include <errno.h>
#include <glob.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "calendar_http.h"

#define ROOT "build/host/calendar-worker"
#define CACHE ROOT "/calendar.json"
#define BASE "https://helper.example"
#define DEVICE "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQ"
#define LINK BASE "/authorize?code=abc"
#define OLD "Q2CAL/1\n2026-12-21\t2026-12-21\t09:00-10:00\tOld\n"
#define NEW "Q2CAL/1\n2026-12-22\t2026-12-22\tAll day\tNew\n"

/* The vault: its credential, whether it is installed, has been stopped, and how many looks it takes until it listens. */
static char vault[128];
static int installed, stopped, asleep, socket_file, naps, far_end = -1, refuses, vault_user;
static int vault_socket(int domain, int type, int protocol)
{
    int pair[2];
    assert(!socketpair(domain, type, protocol, pair));
    far_end = pair[1];
    return pair[0];
}
static int vault_connect(int fd, const struct sockaddr *address, socklen_t size)
{
    (void)fd; (void)size;
    assert(!strcmp(((const struct sockaddr_un *)address)->sun_path, "/tmp/q2-vault.sock"));
    if (installed && !stopped && !asleep) return 0;
    close(far_end);
    return -1;
}
static int vault_peer(int fd, int level, int name, void *out, socklen_t *size)
{
    (void)fd; (void)level; (void)size;
    assert(name == SO_PEERCRED);
    ((struct ucred *)out)->uid = (uid_t)vault_user;
    return 0;
}
static ssize_t vault_recv(int fd, void *out, size_t size, int flags)
{
    if (far_end >= 0) { /* the whole request is there: answer it */
        char asked[256] = "", reply[256];
        size_t used = 0;
        for (ssize_t n; (n = read(far_end, asked + used, sizeof asked - 1 - used)) > 0;) used += (size_t)n;
        assert(!strncmp(asked, "Q2VAULT/1\n", 10));
        char *op = asked + 10, *body = strchr(op, '\n');
        *body++ = 0;
        if (refuses) snprintf(reply, sizeof reply, "Q2VAULT/1\nerror\n");
        else if (!strcmp(op, "get") && !*vault) snprintf(reply, sizeof reply, "Q2VAULT/1\nnone\n");
        else snprintf(reply, sizeof reply, "Q2VAULT/1\nok\n%s", strcmp(op, "get") ? "" : vault);
        if (!refuses && !strcmp(op, "put")) snprintf(vault, sizeof vault, "%s", body);
        if (!refuses && !strcmp(op, "delete")) vault[0] = 0;
        assert(write(far_end, reply, strlen(reply)) == (ssize_t)strlen(reply));
        close(far_end);
        far_end = -1;
    }
    return recv(fd, out, size, flags);
}
static int vault_access(const char *path, int mode)
{
    if (!strcmp(path, "/tmp/q2-vault.sock")) return socket_file && !asleep ? 0 : -1;
    if (!strcmp(path, "/tmp/q2-vault")) return installed && !stopped ? 0 : -1; /* its pid file */
    if (strstr(path, "q2-vault")) return installed ? 0 : -1;
    return access(path, mode);
}
static int nap(useconds_t us) { assert(us == 250000); ++naps; if (asleep > 0) --asleep; return 0; }

/* The helper: one answer for each address; a request can be held up. */
static int status_code, events_code, pair_code, disconnect_code;
static const char *status_body, *events_body, *pair_body;
static char asked[128];
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
int calendar_cancelled; /* calendar_http.c's */
static int hangs_ms, others_ms; /* how long the network hangs, unless the app gives up; all but /disconnect hang this much longer */
static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}
int calendar_request(const char *base, const char *endpoint, const char *token, int post, char **body)
{
    int pair = !strcmp(endpoint, "/pair-native");
    pthread_mutex_lock(&gate);
    pthread_mutex_unlock(&gate);
    *body = NULL;
    /* By the clock, not by counting naps: on a busy computer each of them takes longer. */
    for (long long end = now_ms() + hangs_ms + (strcmp(endpoint, "/disconnect") ? others_ms : 0); now_ms() < end;) {
        if (__atomic_load_n(&calendar_cancelled, __ATOMIC_ACQUIRE)) return 0;
        nanosleep(&(struct timespec){ .tv_nsec = 10000000 }, NULL);
    }
    assert(!strcmp(base, BASE) && post == (pair || !strcmp(endpoint, "/disconnect")));
    assert(pair ? !token : !strcmp(token, vault));
    strcat(strcat(asked, endpoint), " ");
    const char *text = pair ? pair_body : !strcmp(endpoint, "/status") ? status_body : !strcmp(endpoint, "/events-native") ? events_body : NULL;
    *body = text ? strdup(text) : NULL;
    return pair ? pair_code : !strcmp(endpoint, "/status") ? status_code : post ? disconnect_code : events_code;
}
static int curl_users, no_curl, no_thread, card_full;
static CURLcode curl_start(long flags) { (void)flags; if (no_curl) return CURLE_FAILED_INIT; ++curl_users; return CURLE_OK; }
static void curl_stop(void) { --curl_users; }
static int launch(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) { return no_thread ? EAGAIN : pthread_create(t, a, fn, arg); }
static int card_sync(int fd) { return card_full ? (errno = ENOSPC, -1) : fsync(fd); }
static __attribute__((unused)) int no_dumps(int option, ...) { (void)option; return 0; }

#undef curl_global_init
#define curl_global_init curl_start
#define curl_global_cleanup curl_stop
#define pthread_create launch
#define fsync card_sync
#define socket vault_socket
#define connect vault_connect
#define getsockopt vault_peer
#define recv vault_recv
#define access vault_access
#define usleep nap
#define prctl no_dumps
#include "../src/calendar_vault.c"
#include "../src/calendar_cache.c"
#include "../src/calendar_pair.c"
#include "../src/calendar_sync.c"
#undef access

static void saved(const char *text)
{
    FILE *f = fopen(CACHE, "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}
/* The card holds this list, or none for NULL, and nothing half-written next to it. */
static int holds_only(const char *text)
{
    char now[256] = "";
    int files = 0;
    DIR *d = opendir(ROOT);
    for (struct dirent *e; (e = readdir(d));) files += e->d_name[0] != '.';
    closedir(d);
    FILE *f = fopen(CACHE, "r");
    if (f) { now[fread(now, 1, sizeof now - 1, f)] = 0; fclose(f); }
    return files == (text != NULL) && !strcmp(now, text ? text : "");
}
static void given(const char *credential)
{
    snprintf(vault, sizeof vault, "%s", credential);
    installed = socket_file = 1;
    stopped = asleep = naps = refuses = vault_user = no_curl = no_thread = card_full = 0;
    status_code = events_code = pair_code = disconnect_code = 200;
    status_body = "{\"status\":\"connected\"}\n";
    events_body = NEW;
    pair_body = DEVICE "\n" LINK "\n";
    saved(OLD);
}
static enum calendar_sync_result ended(void)
{
    enum calendar_sync_result r;
    while ((r = calendar_sync_poll()) == CAL_SYNC_BUSY) nanosleep(&(struct timespec){ .tv_nsec = 200000 }, NULL);
    for (size_t i = 0; i < sizeof credential; ++i) assert(!credential[i]); /* nothing of it stays in memory */
    assert(!curl_users);
    return r;
}
static enum calendar_sync_result does(enum calendar_operation op, const char *requests)
{
    asked[0] = 0;
    assert(calendar_operation_start(op, BASE, CACHE));
    enum calendar_sync_result r = ended();
    if (strcmp(asked, requests)) fprintf(stderr, "asked: %s\n", asked);
    assert(!strcmp(asked, requests) && calendar_sync_poll() == r);
    return r;
}

/* Only a good list replaces the one on the card, and only a clear refusal says "Not Connected". */
static void check_sync(void)
{
    given(DEVICE);
    assert(does(CAL_OP_SYNC, "/events-native ") == CAL_SYNC_OK && holds_only(NEW));
    static const int refused[] = { 401, 403 }, failed[] = { 0, 301, 404, 413, 429, 500, 502 };
    for (unsigned i = 0; i < sizeof refused / sizeof *refused; ++i) {
        given(DEVICE);
        events_code = refused[i];
        assert(does(CAL_OP_SYNC, "/events-native ") == CAL_SYNC_AUTH && holds_only(OLD) && !strcmp(vault, DEVICE));
    }
    for (unsigned i = 0; i < sizeof failed / sizeof *failed; ++i) {
        given(DEVICE);
        events_code = failed[i];
        assert(does(CAL_OP_SYNC, "/events-native ") == CAL_SYNC_ERROR && holds_only(OLD));
    }
    /* A hotel's sign-in page, an empty answer, another version of the list. */
    static const char *const wrong[] = { "<html>Welcome to our Wi-Fi</html>", "", NULL, "Q2CAL/2\n", "Q2CAL/1" };
    for (unsigned i = 0; i < sizeof wrong / sizeof *wrong; ++i) {
        given(DEVICE);
        events_body = wrong[i];
        assert(does(CAL_OP_SYNC, "/events-native ") == CAL_SYNC_ERROR && holds_only(OLD));
    }
    given(DEVICE);
    card_full = 1;
    assert(does(CAL_OP_SYNC, "/events-native ") == CAL_SYNC_ERROR && holds_only(OLD));
    /* A calendar without events is a list too. */
    given(DEVICE);
    events_body = "Q2CAL/1\n";
    assert(does(CAL_OP_SYNC, "/events-native ") == CAL_SYNC_OK && holds_only("Q2CAL/1\n"));
    given("");
    assert(does(CAL_OP_SYNC, "") == CAL_SYNC_AUTH && holds_only(OLD));
}

/* The vault may start after the app: it is waited for, but only where it is installed. */
static void check_vault(void)
{
    given(DEVICE);
    asleep = 19;
    assert(does(CAL_OP_SYNC, "/events-native ") == CAL_SYNC_OK && naps == 19);
    given(DEVICE);
    asleep = 1000;
    assert(does(CAL_OP_SYNC, "") == CAL_SYNC_ERROR && naps == 20 && holds_only(OLD)); /* not "Not Connected" */
    given(DEVICE);
    installed = 0;
    assert(does(CAL_OP_SYNC, "") == CAL_SYNC_ERROR && !naps);
    given(DEVICE);
    stopped = 1; /* as Q2 Pod does without Wi-Fi: nobody would start it while Calendar waits */
    socket_file = 0;
    assert(does(CAL_OP_SYNC, "") == CAL_SYNC_ERROR && !naps && holds_only(OLD));
    given(DEVICE);
    refuses = 1; /* it listens, but gives no usable answer: asking again would not help */
    assert(does(CAL_OP_SYNC, "") == CAL_SYNC_ERROR && !naps);
}
/* The vault runs as root and ends when nobody uses it. Any other app can take its place in /tmp meanwhile: it is told nothing. */
static void not_a_word(void)
{
    char letter;
    assert(read(far_end, &letter, 1) == 0);
    close(far_end);
    far_end = -1;
}
static void check_false_vault(void)
{
    char token[128];
    given(DEVICE);
    vault_user = 1000;
    assert(calendar_vault_put(DEVICE) == -1);
    not_a_word();
    assert(calendar_vault_get(token, sizeof token) == -1 && !*token);
    not_a_word();
    assert(calendar_vault_delete() == -1);
    not_a_word();
    assert(does(CAL_OP_SYNC, "") == CAL_SYNC_ERROR && holds_only(OLD)); /* not "Not Connected" */
    not_a_word();
    assert(does(CAL_OP_PAIR, "") == CAL_SYNC_ERROR && !*calendar_pairing_url());
    not_a_word();
}

static void check_pairing(void)
{
    given("");
    assert(does(CAL_OP_PAIR, "/pair-native ") == CAL_SYNC_PENDING);
    assert(!strcmp(calendar_pairing_url(), LINK) && !strcmp(vault, DEVICE));
    status_body = "{\"status\":\"pending\"}\n";
    assert(does(CAL_OP_STATUS, "/status ") == CAL_SYNC_PENDING && !strcmp(calendar_pairing_url(), LINK));
    status_code = 502;
    assert(does(CAL_OP_STATUS, "/status ") == CAL_SYNC_ERROR && !*calendar_pairing_url());
    status_code = 401; /* its ten minutes are over */
    assert(does(CAL_OP_STATUS, "/status ") == CAL_SYNC_AUTH && !*calendar_pairing_url());
    status_code = 200;
    status_body = "{\"status\":\"connected\"}\n";
    assert(does(CAL_OP_STATUS, "/status ") == CAL_SYNC_CONNECTED && !*calendar_pairing_url());
    given("");
    assert(does(CAL_OP_STATUS, "") == CAL_SYNC_AUTH);

    /* A pairing that fails shows no link, not even the one before it. */
    pair_code = 429;
    assert(does(CAL_OP_PAIR, "/pair-native ") == CAL_SYNC_ERROR && !*calendar_pairing_url() && !*pairing_url && !*vault);

    given(DEVICE);
    assert(does(CAL_OP_DISCONNECT, "/disconnect ") == CAL_SYNC_AUTH && !*vault && holds_only(NULL));
    given(DEVICE);
    disconnect_code = 502;
    assert(does(CAL_OP_DISCONNECT, "/disconnect ") == CAL_SYNC_ERROR && !strcmp(vault, DEVICE) && holds_only(OLD));
}

/* One operation at a time, and none that cannot start leaves the screen on "Working". */
static void check_start(void)
{
    char long_text[600];
    memset(long_text, 'x', sizeof long_text);
    long_text[sizeof long_text - 1] = 0;
    given(DEVICE);
    asked[0] = 0;
    assert(!calendar_sync_start(NULL, CACHE) && !calendar_sync_start(BASE, NULL));
    assert(!calendar_sync_start(long_text, CACHE) && !calendar_sync_start(BASE, long_text));
    long_text[sizeof base_url] = 0; /* one too long to be kept whole */
    assert(!calendar_sync_start(long_text, CACHE));
    long_text[sizeof cache_path] = 0;
    assert(!calendar_sync_start(BASE, long_text));
    no_curl = 1;
    assert(!calendar_sync_start(BASE, CACHE));
    no_curl = 0;
    no_thread = 1;
    assert(!calendar_sync_start(BASE, CACHE) && ended() == CAL_SYNC_ERROR && !*asked);
    no_thread = 0;

    pthread_mutex_lock(&gate);
    assert(calendar_sync_start(BASE, CACHE) && calendar_sync_poll() == CAL_SYNC_BUSY);
    assert(!calendar_operation_start(CAL_OP_STATUS, BASE, CACHE) && !*calendar_pairing_url());
    pthread_mutex_unlock(&gate);
    assert(ended() == CAL_SYNC_OK && !strcmp(asked, "/events-native ") && holds_only(NEW));

    /* Leaving the app waits for what is nearly done, so a quick look brings the new list too. */
    given(DEVICE);
    assert(calendar_sync_start(BASE, CACHE));
    calendar_sync_stop();
    assert(holds_only(NEW) && !curl_users && !active);
    calendar_sync_stop();
    assert(ended() == CAL_SYNC_OK);
    /* Also for what takes a second. */
    given(DEVICE);
    hangs_ms = 1000;
    assert(calendar_sync_start(BASE, CACHE));
    calendar_sync_stop();
    assert(holds_only(NEW) && !active);

    /* It does not wait for a network that hangs: the old list and the pairing stay. */
    given(DEVICE);
    hangs_ms = 6000;
    assert(calendar_sync_start(BASE, CACHE));
    calendar_sync_stop();
    assert(holds_only(OLD) && !strcmp(vault, DEVICE) && !curl_users && !active);
    /* Nor for a silent name server, which giving up does not end: the worker is left behind, and changes nothing when it wakes. */
    given(DEVICE);
    pthread_mutex_lock(&gate);
    assert(calendar_sync_start(BASE, CACHE));
    alarm(3); /* Q2 Pod kills a tool that is not gone by then */
    calendar_sync_stop();
    alarm(0);
    assert(calendar_sync_poll() == CAL_SYNC_BUSY);
    pthread_mutex_unlock(&gate);
    assert(ended() == CAL_SYNC_ERROR && holds_only(OLD) && !strcmp(vault, DEVICE));
    /* The next one is not given up. */
    hangs_ms = 0;
    assert(does(CAL_OP_SYNC, "/events-native ") == CAL_SYNC_OK && holds_only(NEW));
    /* Disconnect is finished, however long it takes: the owner asked for it. */
    given(DEVICE);
    hangs_ms = 3000; /* longer than any other is waited for */
    assert(calendar_operation_start(CAL_OP_DISCONNECT, BASE, CACHE));
    calendar_sync_stop();
    hangs_ms = 0;
    assert(!*vault && holds_only(NULL) && !curl_users && !active);
    /* Where the helper takes longer than Q2 Pod waits for the tool, at least no events stay on the card. */
    given(DEVICE);
    int status;
    pid_t tool = fork();
    if (!tool) {
        hangs_ms = 6000;
        assert(calendar_operation_start(CAL_OP_DISCONNECT, BASE, CACHE));
        alarm(3);
        calendar_sync_stop();
        _exit(0);
    }
    assert(waitpid(tool, &status, 0) == tool && WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM && holds_only(LEAVING));
    /* The Q2 is still connected then. The next opening finishes it, however often that takes, before it asks for anything else. */
    disconnect_code = 502;
    assert(does(CAL_OP_SYNC, "/disconnect ") == CAL_SYNC_ERROR && !strcmp(vault, DEVICE) && holds_only(LEAVING));
    assert(does(CAL_OP_PAIR, "/disconnect ") == CAL_SYNC_ERROR && !strcmp(vault, DEVICE) && holds_only(LEAVING));
    disconnect_code = 200;
    assert(does(CAL_OP_SYNC, "/disconnect ") == CAL_SYNC_AUTH && !*vault && holds_only(NULL));
    given(DEVICE);
    saved(LEAVING);
    assert(does(CAL_OP_PAIR, "/disconnect /pair-native ") == CAL_SYNC_PENDING && holds_only(NULL));
    /* The helper had finished it, or another opening did. */
    given("");
    saved(LEAVING);
    assert(does(CAL_OP_SYNC, "") == CAL_SYNC_AUTH && holds_only(NULL));
    /* One that fails once the page is left is said nowhere, so it is not over either. */
    given(DEVICE);
    disconnect_code = 502;
    hangs_ms = 300;
    assert(calendar_operation_start(CAL_OP_DISCONNECT, BASE, CACHE));
    calendar_sync_stop();
    hangs_ms = 0;
    assert(!strcmp(vault, DEVICE) && holds_only(LEAVING));
    /* A card without room for the mark: the events go all the same. */
    given(DEVICE);
    disconnect_code = 502;
    hangs_ms = 300;
    card_full = 1;
    assert(calendar_operation_start(CAL_OP_DISCONNECT, BASE, CACHE));
    calendar_sync_stop();
    hangs_ms = card_full = 0;
    assert(holds_only(NULL));
    /* On an open page a Disconnect that fails keeps them, as the Q2 is still connected. */
    given(DEVICE);
    disconnect_code = 502;
    assert(does(CAL_OP_DISCONNECT, "/disconnect ") == CAL_SYNC_ERROR && holds_only(OLD));
    calendar_sync_stop(); /* the page said so before it was left */
    assert(holds_only(OLD));
}

/* Disconnect does not wait for what is under way, and leaving the app at once does not lose it. */
static void check_disconnect(void)
{
    static const enum calendar_operation under_way[] = { CAL_OP_SYNC, CAL_OP_PAIR, CAL_OP_STATUS, CAL_OP_DISCONNECT };
    for (unsigned i = 0; i < 4; ++i) {
        given(DEVICE);
        asked[0] = 0;
        hangs_ms = 1000;
        others_ms = 9000; /* never done before Disconnect is pressed */
        assert(calendar_operation_start(under_way[i], BASE, CACHE));
        nanosleep(&(struct timespec){ .tv_nsec = 100000000 }, NULL);
        const long long pressed = now_ms();
        assert(calendar_operation_start(CAL_OP_DISCONNECT, BASE, CACHE) && calendar_sync_poll() == CAL_SYNC_BUSY);
        assert(calendar_operation_start(CAL_OP_DISCONNECT, BASE, CACHE)); /* pressed again: the first one goes on */
        calendar_sync_stop();
        const long long took = now_ms() - pressed;
        hangs_ms = others_ms = 0;
        assert(!strcmp(asked, "/disconnect ") && !*vault && holds_only(NULL) && ended() == CAL_SYNC_AUTH);
        assert(took < 1900);
    }
    /* A list or a new link that comes nevertheless goes with the rest. */
    for (int pair = 0; pair < 2; ++pair) {
        given(pair ? "" : DEVICE);
        asked[0] = 0;
        pthread_mutex_lock(&gate);
        assert(calendar_operation_start(pair ? CAL_OP_PAIR : CAL_OP_SYNC, BASE, CACHE));
        nanosleep(&(struct timespec){ .tv_nsec = 100000000 }, NULL); /* it asks */
        assert(calendar_operation_start(CAL_OP_DISCONNECT, BASE, CACHE));
        pthread_mutex_unlock(&gate);
        assert(ended() == CAL_SYNC_AUTH && !*vault && holds_only(NULL) && !*calendar_pairing_url());
        assert(!strcmp(asked, pair ? "/pair-native /disconnect " : "/events-native /disconnect "));
    }
    /* At any moment, also before the other one has begun or as it ends. */
    for (int i = 0; i < 300; ++i) {
        given(DEVICE);
        asked[0] = 0;
        assert(calendar_sync_start(BASE, CACHE));
        nanosleep(&(struct timespec){ .tv_nsec = i * 1000 }, NULL);
        assert(calendar_operation_start(CAL_OP_DISCONNECT, BASE, CACHE));
        assert(ended() == CAL_SYNC_AUTH && !*vault && holds_only(NULL));
    }
}

/* The helper's address as it was typed on a computer. */
static void check_address(void)
{
    static const char *const same[] = { BASE, BASE " ", BASE "\t", "\xef\xbb\xbf" BASE, "\xef\xbb\xbf" BASE " \t " };
    for (unsigned i = 0; i < sizeof same / sizeof *same; ++i) {
        given(DEVICE);
        asked[0] = 0;
        assert(calendar_sync_start(same[i], CACHE) && ended() == CAL_SYNC_OK && !strcmp(asked, "/events-native ") && holds_only(NEW));
    }
    static const char *const kept[] = { "https://helper.example/q2/calendar", "https://helper.example/", "\xef\xbb", "x", "" };
    installed = 0; /* nothing is asked */
    for (unsigned i = 0; i < sizeof kept / sizeof *kept; ++i) {
        assert(calendar_sync_start(kept[i], CACHE) && ended() != CAL_SYNC_BUSY && !strcmp(base_url, kept[i]));
    }
    assert(calendar_sync_start("\xef\xbb\xbf ", CACHE) && ended() != CAL_SYNC_BUSY && !*base_url);
}

int main(void)
{
    assert(!system("rm -rf " ROOT " && mkdir -p " ROOT));
    check_sync();
    check_vault();
    check_false_vault();
    check_pairing();
    check_start();
    check_disconnect();
    check_address();
    puts("Calendar worker checks passed");
    return 0;
}
