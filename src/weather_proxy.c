/* SPDX-License-Identifier: GPL-3.0-only */
/* Keep the Weather runtime isolated from the timer/ringtone/menu service. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "weather_proxy.h"
#include "q2_lang.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#define Q2_APP_ID "utilities"
#include "q2_app_dir.h"
#include "weather_log.h"

#define WEATHER_SOCK "/tmp/q2-utilities-weather.browse.sock"
#define WEATHER_BIN "/tmp/q2-utilities-weather.bin"
static pid_t child;
static char response[33792];

static void note(const char *message, int detail)
{
    char detail_text[96];
    snprintf(detail_text, sizeof detail_text, "%s (%d)", message, detail);
    weather_write_log("Worker", detail_text);
}

static const char *socket_path(void)
{
#ifdef HOST_TEST
    static char path[108];
    const char *root = getenv("WEATHER_ROOT");
    if (root && snprintf(path, sizeof path, "%s%s", root, WEATHER_SOCK) < (int)sizeof path)
        return path;
#endif
    return WEATHER_SOCK;
}

static const char *binary_path(void)
{
#ifdef HOST_TEST
    const char *p = getenv("WEATHER_HELPER");
    if (p && *p) return p;
#endif
    return WEATHER_BIN;
}

void weather_browse_tick(void)
{
    if (child <= 0) return;
    int status;
    pid_t ended = waitpid(child, &status, WNOHANG);
    if (ended == child) {
        if (WIFSIGNALED(status)) note("terminated by signal", WTERMSIG(status));
        else if (WIFEXITED(status) && WEXITSTATUS(status)) note("exited", WEXITSTATUS(status));
        child = 0;
        unlink(socket_path());
    } else if (ended < 0 && errno == ECHILD) {
        child = 0;
        unlink(socket_path());
    }
}

static void pause_short(void)
{
    struct timespec delay = { .tv_nsec = 50000000 };
    nanosleep(&delay, NULL);
}

void weather_browse_stop(void)
{
    if (child > 0) {
        kill(child, SIGTERM);
        for (int i = 0; child > 0 && i < 30; ++i) {
            weather_browse_tick();
            if (child > 0) pause_short();
        }
        if (child > 0) {
            kill(child, SIGKILL);
            while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
            child = 0;
        }
    }
    unlink(socket_path());
}

static int connect_weather(void)
{
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", socket_path());
    struct timeval timeout = { .tv_sec = 2 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(fd); return -1;
    }
    return fd;
}

static int open_weather(int client)
{
    weather_browse_tick();
    if (!child) {
        const char *bin = binary_path();
        pid_t parent = getpid();
        unlink(socket_path());
        child = fork();
        if (!child) {
            close(client);
            if (prctl(PR_SET_PDEATHSIG, SIGTERM, 0, 0, 0) != 0 || getppid() != parent)
                _exit(126);
            execl(bin, bin, (char *)NULL);
            _exit(127);
        }
        if (child < 0) { note("fork failed", errno); child = 0; return -1; }
    }
    for (int i = 0; i < 30; ++i) {
        int fd = connect_weather();
        if (fd >= 0) return fd;
        /* It runs but takes no more connections, or this service is asked to end. Each try would wait two seconds,
         * and the timer's alarm with it. One that is only starting refuses at once. */
        if (errno == EAGAIN || errno == EINTR) break;
        weather_browse_tick();
        if (!child) break;
        pause_short();
    }
    return -1;
}

static int send_bytes(int fd, const char *data, size_t size)
{
    while (size) {
        ssize_t n = send(fd, data, size, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        data += n; size -= (size_t)n;
    }
    return 0;
}

void weather_browse_reply(int client, const char *request)
{
    int fd = open_weather(client);
    if (fd >= 0) {
        size_t used = 0;
        if (!send_bytes(fd, request, strlen(request)) && !shutdown(fd, SHUT_WR)) {
            while (used < sizeof response - 1) {
                ssize_t n = read(fd, response + used, sizeof response - 1 - used);
                if (n == 0) {
                    close(fd);
                    if (used > 9 && !memcmp(response, "Q2SPOT/1\n", 9)) {
                        int sent = send_bytes(client, response, used);
                        if (sent) note("reply send failed", (int)used);
                        return;
                    }
                    fd = -1;
                    break;
                }
                if (n < 0) break; /* EINTR too: this service is asked to end, and Q2 Pod waits three seconds for that */
                used += (size_t)n;
            }
        }
        if (fd >= 0) close(fd);
    }
    note("no complete Weather reply", 0);
    /* An action is never replayed automatically. Report a normal protocol error,
     * leaving the Utilities menu service and other tools alive. */
    char id[24] = "0", error[320];
    if (!strncmp(request, "Q2SPOT/1\n", 9)) {
        size_t len = strspn(request + 9, "0123456789");
        if (len && len < sizeof id) {
            memcpy(id, request + 9, len);
            id[len] = 0;
        }
    }
    int n = snprintf(error, sizeof error,
                     "Q2SPOT/1\n%s\terror\t%s\t\n", id, q2l_text("Weather unavailable - try again"));
    if (n > 0 && n < (int)sizeof error) send_bytes(client, error, (size_t)n);
}
