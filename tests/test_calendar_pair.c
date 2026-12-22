/* SPDX-License-Identifier: GPL-3.0-only
 * Connecting, checking and disconnecting Google Calendar against a stand-in helper and vault:
 * which requests are sent, with which credential, and what the vault holds afterwards.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "calendar_http.h"
#include "calendar_pair.h"
#include "calendar_vault.h"

#define BASE "https://helper.example"
#define OLD "old-old-old-old-old-old-old-old-old-old-old"
#define NEW "new_new-new_new-new_new-new_new-new_new-new"
#define LINK "https://helper.example/authorize?code=abc"

static char vault[128];                    /* the saved credential, "" for none */
static int vault_down, keeps, refuses_put; /* unreachable; will not delete; will not save */
static int status_code, events_code, disconnect_code, pair_code;
static const char *status_body, *pair_body;
static char asked[128]; /* the requests, in order */

int calendar_vault_get(char *token, unsigned capacity)
{
    token[0] = 0;
    if (vault_down) return -1;
    snprintf(token, capacity, "%s", vault);
    return *vault != 0;
}
int calendar_vault_put(const char *token)
{
    if (vault_down || refuses_put) return -1;
    snprintf(vault, sizeof vault, "%s", token);
    return 1;
}
int calendar_vault_delete(void)
{
    if (vault_down || keeps) return -1;
    vault[0] = 0;
    return 1;
}
int calendar_request(const char *base, const char *endpoint, const char *token, int post, char **body)
{
    int code;
    const char *text = NULL;
    assert(!strcmp(base, BASE));
    strcat(strcat(asked, endpoint), " ");
    if (!strcmp(endpoint, "/pair-native")) {
        assert(post && !token); /* the old credential is not shown to a new pairing */
        code = pair_code;
        text = pair_body;
    } else {
        assert(token && !strcmp(token, vault));
        if (!strcmp(endpoint, "/status")) {
            assert(!post);
            code = status_code;
            text = status_body;
        } else if (!strcmp(endpoint, "/events-native")) {
            assert(!post);
            code = events_code;
            text = "Q2CAL/1\n";
        } else {
            assert(post && !strcmp(endpoint, "/disconnect"));
            code = disconnect_code;
        }
    }
    *body = text ? strdup(text) : NULL;
    return code;
}

/* A helper that works, and a Q2 with this credential. */
static void given(const char *credential, int code, const char *body)
{
    snprintf(vault, sizeof vault, "%s", credential);
    vault_down = keeps = refuses_put = 0;
    status_code = code;
    status_body = body;
    events_code = disconnect_code = pair_code = 200;
    pair_body = NEW "\n" LINK "\n";
}
static char url[64];
static int connect_now(void)
{
    asked[0] = 0;
    strcpy(url, "stale");
    return calendar_pair_begin(BASE, url, sizeof url);
}
static void connects(const char *requests)
{
    assert(connect_now() == 1 && !strcmp(asked, requests));
    assert(!strcmp(url, LINK) && !strcmp(vault, NEW));
}
static void refused(const char *requests, const char *credential)
{
    assert(connect_now() == -1 && !strcmp(asked, requests));
    assert(!*url && !strcmp(vault, credential));
}

int main(void)
{
    static const char connected[] = "{\"status\":\"connected\"}\n", pending[] = "{\"status\":\"pending\"}\n";

    given("", 401, NULL);
    connects("/pair-native ");

    /* A credential the helper does not know, or whose pairing was never finished, is given up. */
    given(OLD, 401, "<title>401 Unauthorized</title>");
    connects("/status /disconnect /pair-native ");
    given(OLD, 200, pending);
    connects("/status /disconnect /pair-native ");
    connects("/status /disconnect /pair-native "); /* Connect pressed twice: the last link counts */

    /* One in use is not. */
    given(OLD, 200, connected);
    refused("/status /events-native ", OLD);

    /* One that Google no longer accepts is: the helper calls it connected, and answers 401 when asked for events. */
    given(OLD, 200, connected);
    events_code = 401;
    connects("/status /events-native /disconnect /pair-native ");

    /* Nor is one the helper gave no clear answer about. */
    static const int unclear[] = { 0, 301, 400, 403, 404, 429, 500, 502, 503 };
    for (unsigned i = 0; i < sizeof unclear / sizeof *unclear; ++i) {
        given(OLD, unclear[i], pending);
        refused("/status ", OLD);
        given(OLD, 200, connected);
        events_code = unclear[i];
        refused("/status /events-native ", OLD);
    }
    given(OLD, 200, NULL);
    refused("/status ", OLD);
    given(OLD, 200, "<title>Sign in to the network</title>");
    refused("/status ", OLD);

    /* The helper has to have let go of it, and the vault too, before another takes its place. */
    static const int kept[] = { 0, 401, 500, 502 };
    for (unsigned i = 0; i < sizeof kept / sizeof *kept; ++i) {
        given(OLD, 401, NULL);
        disconnect_code = kept[i];
        refused("/status /disconnect ", OLD);
        given(OLD, 200, connected);
        events_code = 401;
        disconnect_code = kept[i];
        refused("/status /events-native /disconnect ", OLD);
    }
    given(OLD, 401, NULL);
    keeps = 1;
    refused("/status /disconnect ", OLD);
    given(OLD, 401, NULL);
    vault_down = 1;
    refused("", OLD);

    /* No new pairing after all: nothing is saved, and the next press starts clean. */
    given(OLD, 401, NULL);
    pair_code = 429;
    refused("/status /disconnect /pair-native ", "");
    pair_code = 200;
    connects("/pair-native ");

    /* A pairing is used only when all of it is right. */
    static const char *const wrong[] = {
        NULL, "", NEW, NEW "\n", NEW "\n" LINK, NEW "\n" LINK "\nmore\n", NEW "x\n" LINK "\n",
        NEW "!\n" LINK "\n",
        "short\n" LINK "\n", "new new new new new new new new new new new\n" LINK "\n",
        NEW "\nhttp://helper.example/authorize\n", NEW "\n" LINK "\r\n",
        NEW "\nhttps://helper.example/a/link/longer/than/the/screen/has/room/for\n",
    };
    for (unsigned i = 0; i < sizeof wrong / sizeof *wrong; ++i) {
        given("", 401, NULL);
        pair_body = wrong[i];
        refused("/pair-native ", "");
    }
    given("", 401, NULL);
    refuses_put = 1;
    refused("/pair-native ", "");
    assert(calendar_pair_begin(BASE, NULL, 9) == -1 && calendar_pair_begin(BASE, url, 0) == -1);

    /* The other two operations. */
    given("", 200, connected);
    assert(calendar_pair_status(BASE) == 0 && calendar_pair_disconnect(BASE) == 1);
    given(OLD, 200, connected);
    assert(calendar_pair_status(BASE) == 2);
    status_body = pending;
    assert(calendar_pair_status(BASE) == 1);
    status_code = 401;
    assert(calendar_pair_status(BASE) == 3);
    status_code = 502;
    assert(calendar_pair_status(BASE) == -1);
    disconnect_code = 502;
    assert(calendar_pair_disconnect(BASE) == -1 && !strcmp(vault, OLD));
    disconnect_code = 200;
    assert(calendar_pair_disconnect(BASE) == 1 && !*vault);
    vault_down = 1;
    assert(calendar_pair_status(BASE) == -1 && calendar_pair_disconnect(BASE) == -1);
    puts("Calendar pairing checks passed");
    return 0;
}
