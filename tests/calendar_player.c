/* SPDX-License-Identifier: GPL-3.0-only
 * The app's Calendar sync, pairing, HTTPS and cache code as a program of its own, for test_calendar_with_helper.py.
 * Each line it reads is one press of a button; it answers with what the screen shows and the address to open.
 * A date is a day opened in Calendar; it answers with the number of its events and those of the first page.
 * Only the credential's safe and the file with the firmware's authorities are stand-ins.
 */
#define _GNU_SOURCE
#include <curl/curl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static CURLcode player_setopt(CURL *curl, CURLoption option, ...)
{
    va_list args;
    va_start(args, option);
    void *value = va_arg(args, void *);
    va_end(args);
    if (option == CURLOPT_CAINFO && !strcmp(value, "/etc/scrobble-ca.pem")) value = getenv("HELPER_CA");
    return (curl_easy_setopt)(curl, option, value);
}
#undef curl_easy_setopt
#define curl_easy_setopt player_setopt
#include "../src/calendar_http.c"
#include "../src/calendar_cache.c"
#include "../src/calendar_pair.c"
#include "../src/calendar_sync.c"
#include "../src/calendar_view.c"

static char safe[128];
int calendar_vault_get(char *token, unsigned capacity)
{
    snprintf(token, capacity, "%s", safe);
    return *safe != 0;
}
int calendar_vault_put(const char *token)
{
    snprintf(safe, sizeof safe, "%s", token);
    return 1;
}
int calendar_vault_delete(void)
{
    *safe = 0;
    return 1;
}

int main(int argc, char **argv)
{
    static const char *const shown[] = { "Unavailable", "Not Connected", "Working", "Synced", "Not Connected", "Authorize on Your Phone", "Connected" };
    static const char *const buttons[] = { [CAL_OP_SYNC] = "Sync Now\n", [CAL_OP_PAIR] = "Connect\n", [CAL_OP_STATUS] = "Status\n", [CAL_OP_DISCONNECT] = "Disconnect\n" };
    char line[32];
    if (argc != 3) return 2;
    while (fgets(line, sizeof line, stdin)) {
        static struct app app;
        if (sscanf(line, "%d-%d-%d", &app.year, &app.month, &app.calendar_day) == 3) {
            --app.month;
            calendar_load_view(&app, argv[2]);
            printf("%u", app.calendar_agenda_count);
            for (int i = 0; i < 6 && *app.calendar_agenda[i]; ++i) printf(" / %s", app.calendar_agenda[i]);
            puts("");
            fflush(stdout);
        }
        for (int op = 0; op < (int)(sizeof buttons / sizeof *buttons); ++op)
            if (!strcmp(line, buttons[op])) {
                enum calendar_sync_result result = CAL_SYNC_ERROR;
                if (calendar_operation_start(op, argv[1], argv[2]))
                    while ((result = calendar_sync_poll()) == CAL_SYNC_BUSY) usleep(1000);
                printf("%s|%s\n", shown[result + 1], calendar_pairing_url());
                fflush(stdout);
            }
    }
    return 0;
}
