/* SPDX-License-Identifier: GPL-3.0-only
 * Framebuffer and input integration after q2-groovebox by Diamond Bond,
 * which follows q2-fidget (Buddy).
 */
#include "app.h"
#include "calendar_sync.h"
#include "look.h"
#include <sys/prctl.h>
#include "browse.h"
#ifdef METRO_AUDIO
#include "metronome_audio.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define INPUT_SOCKET "/tmp/q2-utilities.input.sock"
#define Q2_APP_ID "utilities"
#include "q2_app_dir.h"   /* .utilities, or .q2/apps/utilities on Q2 Pod 2.x */
/* A path in the app folder that lasts (callers keep the pointer). */
static const char *kept_path(char buf[512], const char *name) {
    if (!*buf) snprintf(buf, 512, "%s/%s", q2_app_dir(), name);
    return buf;
}
static char task_file[512], calendar_file[512], calendar_server_file[512];
#define ERROR_FILE q2_app_path("launch-error.txt")
#define TASK_FILE kept_path(task_file, "tasks.tsv")

static volatile sig_atomic_t stopping;

static void stop(int sig)
{
    (void)sig;
    stopping = 1;
}

static int64_t monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int input_socket(void)
{
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_un address = { .sun_family = AF_UNIX, .sun_path = INPUT_SOCKET };
    unlink(INPUT_SOCKET);
    if (bind(fd, (struct sockaddr *)&address, sizeof address) == 0)
        return fd;
    close(fd);
    return -1;
}

static int launch_error(const char *message)
{
    FILE *file = fopen(ERROR_FILE, "w");
    if (file) {
        fprintf(file, "%s\n", message);
        fclose(file);
    }
    return 1;
}

/* The file's text, "" without one or when it is longer than size holds. */
static void read_text(const char *path, char *text, size_t size)
{
    size_t length=0;
    FILE *file=fopen(path, "r");
    if(file) {
        length=fread(text, 1, size, file);
        fclose(file);
    }
    text[length<size?length:0]='\0';
}

static void load_config(struct app *app, int hour)
{
    char config[16384], card[16385];
    read_text(LOOK_CONFIG, config, sizeof config);
    read_text(LOOK_CARD, card, sizeof card);
    app_theme(config, card, getenv("Q2_POPUP"), hour);
    app_wheel_config(app, config);
}

/* Stream the cache rather than retaining the entire event list in RAM. */
static void calendar_load_view(struct app *app,const char *path)
{
    memset(app->calendar_counts,0,sizeof app->calendar_counts);
    memset(app->calendar_agenda,0,sizeof app->calendar_agenda);
    app->calendar_agenda_count=0;
    FILE *file=fopen(path,"r");
    if(!file) return;
    char line[1024];
    if(!fgets(line,sizeof line,file) || strcmp(line,"Q2CAL/1\n")) {
        fclose(file);
        return;
    }
    int month_key=app->year*10000+(app->month+1)*100;
    unsigned skip=(unsigned)app->calendar_page*6;
    while(fgets(line,sizeof line,file)) {
        if(!strchr(line,'\n')) {
            int ch;
            while((ch=fgetc(file))!=EOF && ch!='\n') {}
            continue;
        }
        int y,m,d,ey,em,ed,offset=0;
        if(sscanf(line,"%4d-%2d-%2d\t%4d-%2d-%2d\t%n",&y,&m,&d,&ey,&em,&ed,&offset)!=6 || !offset) continue;
        if(y<1900 || y>9999 || ey<1900 || ey>9999 || m<1 || m>12 || em<1 || em>12 || d<1 || d>31 || ed<1 || ed>31) continue;
        int first=y*10000+m*100+d,last=ey*10000+em*100+ed;
        if(last<first) continue;
        char *label=line+offset,*title=strchr(label,'\t');
        if(!title) continue;
        *title++=0;
        title[strcspn(title,"\r\n")]=0;
        for(int day=1;day<=31;++day)
            if(first<=month_key+day && last>=month_key+day) ++app->calendar_counts[day];
        int key=month_key+app->calendar_day;
        if(app->calendar_day>0 && first<=key && last>=key) {
            unsigned index=app->calendar_agenda_count++;
            if(index>=skip && index-skip<6)
                snprintf(app->calendar_agenda[index-skip],sizeof app->calendar_agenda[0],"%.16s  %.138s",label,title);
        }
    }
    fclose(file);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--menu"))
        return menu_serve();
    const char *uri = getenv("Q2_URI");
    enum screen selected = HOME;
    if (uri && !menu_screen(uri, &selected))
        return 1;
    if(selected==CALENDAR) prctl(PR_SET_DUMPABLE,0,0,0,0);
    unlink(ERROR_FILE);
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);

    int fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fb < 0)
        return launch_error("Could not open /dev/fb0");
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    int result = 1;
    const char *error = "Could not read framebuffer settings";
    if (ioctl(fb, FBIOGET_VSCREENINFO, &var) || ioctl(fb, FBIOGET_FSCREENINFO, &fix))
        goto close_fb;
    error = "Unsupported framebuffer dimensions or pixel format";
    if (var.xres != HEIGHT || var.yres != WIDTH || var.xoffset ||
        var.bits_per_pixel != 32 || var.red.offset != 16 ||
        fix.line_length % 4 || fix.line_length < HEIGHT * 4)
        goto close_fb;
    unsigned stride = fix.line_length / 4, front = var.yoffset, visible = front;
    unsigned rows = fix.smem_len / fix.line_length;
    if (rows > var.yres_virtual)
        rows = var.yres_virtual;
    if (rows < WIDTH || front > rows - WIDTH)
        goto close_fb;
    bool can_pan = rows >= 2 * WIDTH && (front == 0 || front == WIDTH);
    error = "Could not map the framebuffer";
    uint32_t *memory = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (memory == MAP_FAILED)
        goto close_fb;

    error = "Could not bind the Q2 Pod input socket";
    int sock = input_socket();
    if (sock < 0)
        goto unmap;
    struct app app;
    app_init(&app, TASK_FILE);
    if (uri) {
        app.screen = selected;
        if(selected==RINGTONE) ringtone_load(&app,getenv("Q2_CONTEXT"));
        if (selected == CALENDAR) {
            time_t date = time(NULL);
            struct tm today = { .tm_year = 70, .tm_mday = 1 };
            struct tm local;
            if (localtime_r(&date, &local))
                today = local;
            app_open_calendar(&app, &today);
        }
    }

    #ifdef METRO_AUDIO
    if (selected == METRONOME) metro_worker_start(argc > 1 ? argv[1] : "plughw:0,0", argc > 2 ? argv[2] : "h");
    #endif
    char calendar_base[512]={0};
    const char *calendar_cache=kept_path(calendar_file,"calendar.json");
    FILE *calendar_config=fopen(kept_path(calendar_server_file,"calendar-server.txt"),"r");
    if(calendar_config) {
        if(fgets(calendar_base,sizeof calendar_base,calendar_config)) calendar_base[strcspn(calendar_base,"\r\n")]=0;
        fclose(calendar_config);
    }
    int view_year=-1,view_month=-1,view_day=-1,view_page=-1,view_status=-99;
    int64_t next_sync=0;
    app.calendar_auto=true;
    int theme_hour = -1;
    error = "Q2 Pod input socket stopped responding";
    while (!stopping && !app.quit) {
        time_t date = time(NULL);
        struct tm today = { .tm_year = 70, .tm_mday = 1 };
        struct tm local;
        if (localtime_r(&date, &local))
            today = local;
        if (theme_hour != today.tm_hour) {
            theme_hour = today.tm_hour;
            load_config(&app, theme_hour);
        }
        int64_t now = monotonic_ms();
        if(app.screen==CALENDAR || app.screen==CAL_SETTINGS || app.screen==CAL_AGENDA) {
            if(view_year!=app.year || view_month!=app.month || view_day!=app.calendar_day || view_page!=app.calendar_page || view_status!=app.calendar_status) {
                calendar_load_view(&app,calendar_cache);
                view_year=app.year; view_month=app.month; view_day=app.calendar_day; view_page=app.calendar_page; view_status=app.calendar_status;
            }
            int previous=app.calendar_status;
            int status=calendar_sync_poll();
            if(status!=CAL_SYNC_IDLE) app.calendar_status=status;
            if(status==CAL_SYNC_PENDING) snprintf(app.calendar_url,sizeof app.calendar_url,"%s",calendar_pairing_url());
            else if(status==CAL_SYNC_CONNECTED || status==CAL_SYNC_OK || status==CAL_SYNC_AUTH) app.calendar_url[0]=0;
            if(status==CAL_SYNC_OK && previous!=status) {
                size_t n=strftime(app.calendar_last,sizeof app.calendar_last,"Last Synced: %m/%d ",&today);
                app_time(app.calendar_last+n,sizeof app.calendar_last-n,today.tm_hour,today.tm_min);
            }
            if(status!=CAL_SYNC_BUSY && app.calendar_request) {
                int request=app.calendar_request;
                app.calendar_request=0;
                enum calendar_operation op=request==1?CAL_OP_PAIR:request==2?CAL_OP_STATUS:request==3?CAL_OP_SYNC:CAL_OP_DISCONNECT;
                app.calendar_status=calendar_base[0] && calendar_operation_start(op,calendar_base,calendar_cache)?CAL_SYNC_BUSY:CAL_SYNC_ERROR;
                next_sync=now+(request==1?5000:900000);
            } else if(status==CAL_SYNC_PENDING && calendar_base[0] && now>=next_sync) {
                calendar_operation_start(CAL_OP_STATUS,calendar_base,calendar_cache);
                next_sync=now+5000;
            } else if(status==CAL_SYNC_CONNECTED && calendar_base[0]) {
                calendar_sync_start(calendar_base,calendar_cache);
                next_sync=now+900000;
            } else if(status!=CAL_SYNC_BUSY && status!=CAL_SYNC_AUTH && app.calendar_auto && calendar_base[0] && now>=next_sync) {
                calendar_sync_start(calendar_base,calendar_cache);
                next_sync=now+900000;
            }
        }
#ifdef METRO_AUDIO
        metro_worker_update(&app.extra.metro);
#endif
        if (can_pan) {
            unsigned back = visible ? 0 : WIDTH;
            app_draw(&app, memory + back * stride, stride, now, date, &today);
            var.yoffset = back;
            if (ioctl(fb, FBIOPAN_DISPLAY, &var) == 0)
                visible = back;
            else
                can_pan = false;
        }
        if (!can_pan)
            app_draw(&app, memory + visible * stride, stride, now, date, &today);
        int timeout = app.screen == STOPWATCH && app.running ? 50 : 1000;
        if (app.screen == COUNTDOWN && app.extra.countdown.running) {
            /* The display shows whole seconds: redraw at the next boundary. */
            int64_t left = app.extra.countdown.due_ms - now;
            timeout = left <= 0 ? 1 : (int)((left - 1) % 1000 + 1);
        }
        if (app.screen == METRONOME && app.extra.metro.running) {
            /* Animate at 25 FPS; the pendulum phase uses monotonic time. */
            timeout = 40;
        }
        struct pollfd poll_input = {.fd = sock, .events = POLLIN};
        int events = poll(&poll_input, 1, timeout);
        if (events < 0 && errno != EINTR)
            break;
        if (events > 0 && !(poll_input.revents & POLLIN))
            break;
        if (events > 0 && (poll_input.revents & POLLIN)) {
            char msg[64];
            ssize_t n = recv(sock, msg, sizeof msg - 1, MSG_DONTWAIT);
            if (n > 0) {
                bool was_running=app.extra.countdown.running;
                int64_t old_due=app.extra.countdown.due_ms;
                msg[n] = '\0';
                app_input(&app, msg, monotonic_ms(), &today);
                if(selected==COUNTDOWN && (was_running!=app.extra.countdown.running || old_due!=app.extra.countdown.due_ms))
                    alarm_deadline(app.extra.countdown.running?app.extra.countdown.due_ms:0);
                if(selected==RINGTONE && app.clip_request) {
                    bool save=app.clip_request==2;
                    app.clip_status=2;
                    app_draw(&app,memory+visible*stride,stride,monotonic_ms(),date,&today);
                    bool ok=ringtone_apply(&app,save);
                    app.clip_request=0;
                    app.clip_status=ok?1:-1;
                    if(ok&&save) app.quit=true;
                }
                if (uri && (app.screen == HOME ||
                            ((selected == METRONOME || selected == CONVERTER) && app.screen != selected)))
                    app.quit = true;
            }
        }
    }
#ifdef METRO_AUDIO
    metro_worker_stop();
#endif
    calendar_sync_stop();
    result = (stopping || app.quit) ? 0 : 1;
    if (visible != front) {
        var.yoffset = front;
        ioctl(fb, FBIOPAN_DISPLAY, &var);
    }
    close(sock);
    unlink(INPUT_SOCKET);
unmap:
    munmap(memory, fix.smem_len);
close_fb:
    close(fb);
    return result ? launch_error(error) : 0;
}
