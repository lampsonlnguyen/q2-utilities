/* SPDX-License-Identifier: GPL-3.0-only */
/* The calendar credential must not outlive its use in memory, and no other app may read this one's memory: every Q2
 * app runs as the same user. Runs the real vault and request code with stand-ins for the vault's socket and for curl. */
#define _GNU_SOURCE
#include <assert.h>
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#undef curl_easy_setopt
#undef curl_easy_getinfo

#define SECRET "0123456789abcdefghijklmnopqrstuvwxyzABCDEFG"

static const char *vault_says;
static const char *reply_buffer;
static size_t reply_size;
static int vault_end, vault_calls;

static int holds_secret(const char *p, size_t n) { return memmem(p, n, SECRET, 16) != NULL; }

static int fake_socket(void)
{
    int fd[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
    assert(write(fd[1], vault_says, strlen(vault_says)) == (ssize_t)strlen(vault_says));
    assert(shutdown(fd[1], SHUT_WR) == 0);
    vault_end = fd[1];
    reply_buffer = NULL;
    return fd[0];
}
static int fake_connect(const struct sockaddr *vault)
{
    assert(vault->sa_family == AF_UNIX);
    assert(prctl(PR_GET_DUMPABLE) == 0); /* before the credential can arrive */
    return 0;
}
static int fake_peer(struct ucred *peer)
{
    peer->uid = 0;
    return 0;
}
static ssize_t spy_recv(int fd, char *p, size_t n)
{
    if (!reply_buffer) {
        reply_buffer = p;
        reply_size = n;
    }
    return recv(fd, p, n, 0);
}
static int spy_close(int fd)
{
    assert(reply_buffer && !holds_secret(reply_buffer, reply_size));
    ++vault_calls;
    close(vault_end);
    return close(fd);
}
#define socket(a, b, c) fake_socket()
#define connect(a, address, c) fake_connect(address)
#define getsockopt(a, b, c, peer, e) fake_peer(peer)
#define recv(fd, p, n, flags) spy_recv(fd, p, n)
#define close(fd) spy_close(fd)
#include "../src/calendar_vault.c"
#undef socket
#undef connect
#undef getsockopt
#undef recv
#undef close
#include "../src/calendar_http.c"

static const char *header_source;
static struct curl_slist *sent;
static CURLcode outcome;
static int performed, freed;
static long quiet = 1; /* curl's default */
static int leaves; /* the owner leaves Calendar during the request */
static curl_xferinfo_callback asks_on;

CURL *curl_easy_init(void) { return (CURL *)&performed; }
void curl_easy_cleanup(CURL *c) { (void)c; }
struct curl_slist *curl_slist_append(struct curl_slist *list, const char *text)
{
    assert(!list);
    header_source = text;
    struct curl_slist *node = calloc(1, sizeof *node);
    assert(node && (node->data = strdup(text)));
    return node;
}
void curl_slist_free_all(struct curl_slist *list)
{
    if (!list)
        return;
    assert(!holds_secret(list->data, strlen("Authorization: Bearer " SECRET)));
    ++freed;
    free(list->data);
    free(list);
}
CURLcode curl_easy_setopt(CURL *c, CURLoption option, ...)
{
    (void)c;
    va_list args;
    va_start(args, option);
    if (option == CURLOPT_HTTPHEADER)
        sent = va_arg(args, struct curl_slist *);
    if (option == CURLOPT_NOPROGRESS)
        quiet = va_arg(args, long);
    if (option == CURLOPT_XFERINFOFUNCTION)
        asks_on = va_arg(args, curl_xferinfo_callback);
    va_end(args);
    return CURLE_OK;
}
CURLcode curl_easy_perform(CURL *c)
{
    (void)c;
    ++performed;
    if (sent) {
        assert(!strcmp(sent->data, "Authorization: Bearer " SECRET)); /* curl still needs it here */
        assert(!holds_secret(header_source, strlen("Authorization: Bearer " SECRET)));
    }
    assert(!quiet && !asks_on(NULL, 0, 0, 0, 0));
    if (leaves) {
        __atomic_store_n(&calendar_cancelled, 1, __ATOMIC_RELEASE);
        return asks_on(NULL, 0, 0, 0, 0) ? CURLE_ABORTED_BY_CALLBACK : outcome;
    }
    return outcome;
}
CURLcode curl_easy_getinfo(CURL *c, CURLINFO info, ...)
{
    (void)c;
    va_list args;
    va_start(args, info);
    *va_arg(args, long *) = 200;
    va_end(args);
    return CURLE_OK;
}

int main(void)
{
    char token[128], small[8], *body;

    /* One start path is not enough: Calendar also opens from the app's own menu. */
    assert(prctl(PR_SET_DUMPABLE, 1) == 0);
    vault_says = "Q2VAULT/1\nok\n" SECRET;
    assert(calendar_vault_get(token, sizeof token) == 1 && !strcmp(token, SECRET));
    assert(prctl(PR_GET_DUMPABLE) == 0);
    assert(calendar_vault_get(small, sizeof small) == -1); /* refused, and not left behind either */
    vault_says = "Q2VAULT/1\nerror " SECRET "\n";
    assert(calendar_vault_get(token, sizeof token) == -1);
    vault_says = "Q2VAULT/1\nnone\n";
    assert(calendar_vault_get(token, sizeof token) == 0 && !*token);
    assert(vault_calls == 4);

    assert(prctl(PR_SET_DUMPABLE, 1) == 0);
    vault_says = "Q2VAULT/1\nok\n";
    assert(calendar_vault_put(SECRET) == -1); /* it cannot be read back from this vault */
    assert(prctl(PR_GET_DUMPABLE) == 0);

    assert(calendar_request("https://helper.test", "/status", SECRET, 0, &body) == 200);
    assert(performed == 1 && freed == 1);
    outcome = CURLE_COULDNT_CONNECT;
    assert(calendar_request("https://helper.test", "/status", SECRET, 0, &body) == 0);
    assert(performed == 2 && freed == 2);
    outcome = CURLE_OK;
    assert(calendar_request("https://helper.test", "/pair-native", NULL, 1, &body) == 200);
    assert(performed == 3 && freed == 2 && !sent);

    /* An address that does not begin with https:// is not even asked. */
    static const char *const wrong[] = { "http://helper.test", "HTTPS://helper.test", "helper.test", " https://helper.test", "" };
    for (int i = 0; i < 5; ++i) assert(calendar_request(wrong[i], "/status", SECRET, 0, &body) == 0 && !body && performed == 3 && freed == 2);

    leaves = 1; /* given up, and nothing of the credential stays behind */
    assert(calendar_request("https://helper.test", "/status", SECRET, 0, &body) == 0 && !body);
    assert(performed == 4 && freed == 3);
    assert(calendar_request("https://helper.test", "/events-native", SECRET, 0, &body) == 0 && !body);
    assert(performed == 4 && freed == 3); /* not even asked */

    puts("Calendar credential checks passed");
    return 0;
}
