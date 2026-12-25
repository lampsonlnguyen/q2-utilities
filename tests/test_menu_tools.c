/* SPDX-License-Identifier: GPL-3.0-only
 * The menu and the tools are two programs, each with its own list of names: every row of the menu opens the tool that has
 * the row's name on its title bar, and all 15 are there.
 */
#define _GNU_SOURCE
#include "../src/app.c"
#include "../src/browse.c"
#include <assert.h>

/* The Weather program's rows are not asked for here. */
void weather_browse_reply(int fd, const char *request) { (void)fd; (void)request; }
void weather_browse_tick(void) { }
void weather_browse_stop(void) { }

int main(void)
{
    static struct app app;
    static const char request[] = "Q2SPOT/1\n7\tmenu\t\t\n";
    char menu[8192];
    int pair[2], rows = 0;
    size_t used = 0;
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair) && write(pair[0], request, sizeof request - 1) == sizeof request - 1 && !shutdown(pair[0], SHUT_WR));
    reply(pair[1]);
    close(pair[1]);
    for (ssize_t n; (n = read(pair[0], menu + used, sizeof menu - 1 - used)) > 0;) used += (size_t)n;
    menu[used] = 0;
    close(pair[0]);

    app_init(&app, "build/host/no-such-folder/tasks.tsv");
    unsigned opened = 0;
    char *rest = menu;
    for (char *row; (row = strsep(&rest, "\n"));) {
        const char *kind = strsep(&row, "\t"), *uri = strsep(&row, "\t"), *title = strsep(&row, "\t");
        enum screen screen;
        if (strcmp(kind, "screen")) continue;
        assert(menu_screen(uri, &screen));
        app_open_tool(&app, screen);
        if (strcmp(title, titles[app.screen])) fprintf(stderr, "%s opens %s\n", title, titles[app.screen]);
        assert(!strcmp(title, titles[app.screen]) && !(opened & 1u << app.screen));
        opened |= 1u << app.screen;
        ++rows;
    }
    assert(rows == 15);
    puts("Menu and tool names agree");
    return 0;
}
