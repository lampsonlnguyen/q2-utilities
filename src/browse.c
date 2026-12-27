/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "browse.h"
#include "card_settle.h"
#include "weather_proxy.h"
#include "q2_lang.h"
#define Q2_APP_ID "utilities"
#include "q2_app_dir.h"
#include <errno.h>
#include <dirent.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/stat.h>
#include <poll.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#include <sys/wait.h>
#include <fcntl.h>

/* _GNU_SOURCE enables statx but newer build headers also redirect parsing
 * to C23 symbols unavailable in the firmware's glibc 2.28. Bind explicitly
 * to the older ABI on Q2. All current formats have C99 semantics. */
#if defined(__mips__) && defined(__GLIBC__)
extern int q2_sscanf(const char *, const char *, ...) __asm__("__isoc99_sscanf")
    __attribute__((format(scanf, 2, 3)));
extern int q2_fscanf(FILE *, const char *, ...) __asm__("__isoc99_fscanf")
    __attribute__((format(scanf, 2, 3)));
#else
#define q2_sscanf sscanf
#define q2_fscanf fscanf
#endif

#define SOCK "/tmp/q2-utilities.browse.sock"
static volatile sig_atomic_t stopped, menu_fd = -1; /* the menu service's socket, while it waits there */
/* Shut, the socket also ends a wait that begins only now. */
void browse_stop(int sig) { (void)sig; stopped = 1; if (menu_fd >= 0) shutdown(menu_fd, SHUT_RDWR); }

static const struct { const char *uri, *title; enum screen screen; } tools[] = {
    {"stopwatch", "Stopwatch", STOPWATCH},
    {"timer", "Timer", COUNTDOWN},
    {"world-clock", "World Clock", WORLD_CLOCK},
    {"calendar", "Calendar", CALENDAR},
    {"todo", "To-Do List", TODO},
    {"calculator", "Calculator", CALCULATOR},
    {"converter", "Unit Converter", CONVERTER},
    {"currency", "Currency Converter", CURRENCY},
    {"metronome", "Metronome", METRONOME},
    {"pomodoro", "Pomodoro", POMODORO},
    {"date", "Date Calculator", DATE_CALC},
    {"binary", "Binary Calculator", BINARY},
    {"engineering", "Engineering", ENGINEERING},
    {"counter", "Event Counter", EVENT_COUNTER},
    {"random", "Random Generator", RANDOMIZER},
};

bool menu_screen(const char *uri, enum screen *out)
{
    if(!strcmp(uri,"ringtone")) { *out=RINGTONE; return true; }
    for (unsigned i = 0; i < sizeof tools / sizeof tools[0]; ++i)
        if (!strcmp(uri, tools[i].uri)) {
            *out = tools[i].screen;
            return true;
        }
    return false;
}


#define CARD "/mnt/mmc"
#define SONG_FILE q2_app_path("alarm-song")
#define CLIP q2_app_path("alarm.mp3")
#define OLD_CLIP q2_app_path("alarm.wav") /* also today's, where FFmpeg makes no MP3 */
#define PREVIEW q2_app_path("preview.wav")
#define OFFSET q2_app_path("alarm-offset")
#define QUEUE q2_app_path("alarm.m3u")
#define PREVIEW_QUEUE q2_app_path("preview.m3u")
#define ERROR_LOG q2_app_path("ringtone-error.txt")
#define PLAY "/tmp/q2-utilities.play"
#define STATE "/tmp/q2-utilities.state"
#define DEADLINE "/tmp/q2-utilities.timer"
#define PATH_SIZE 512

/* statx is exported by the Q2's glibc 2.28, unlike stat.
 * Its fixed-width kernel ABI avoids legacy _STAT_VER and stat layouts. */
#if defined(__mips__) && defined(__GLIBC__)
static int file_info(const char *path, unsigned *mode, uint64_t *size)
{
    struct statx st;
    if (statx(AT_FDCWD, path, 0, STATX_TYPE | STATX_SIZE, &st)) return -1;
    if ((st.stx_mask & (STATX_TYPE | STATX_SIZE)) != (STATX_TYPE | STATX_SIZE)) return -1;
    *mode = st.stx_mode;
    *size = st.stx_size;
    return 0;
}
#else
static int file_info(const char *path, unsigned *mode, uint64_t *size)
{
    struct stat st;
    if (stat(path, &st)) return -1;
    *mode = st.st_mode;
    *size = (uint64_t)st.st_size;
    return 0;
}
#endif

static bool audio_file(const char *path)
{
    const char *ext=strrchr(path,'.');
    const char *types[]={".mp3",".flac",".wav",".aac",".m4a",".ogg",".opus",".ape",".wma",".aiff",".alac",".dsf",".dff"};
    if(!ext) return false;
    for(unsigned i=0;i<sizeof types/sizeof types[0];i++)
        if(!strcasecmp(ext,types[i])) return true;
    return false;
}
static bool valid_path(const char *path, bool directory)
{
    char resolved[PATH_MAX];
    unsigned mode;
    uint64_t size;
    if(strlen(path)>=PATH_SIZE || strpbrk(path,"\r\n\t") ||
       !realpath(path,resolved) ||
       (strcmp(resolved,CARD) && strncmp(resolved,CARD "/",sizeof CARD)) ||
       file_info(resolved,&mode,&size)) return false;
    return directory?S_ISDIR(mode):S_ISREG(mode)&&audio_file(resolved);
}
/* Writes value beside path, as temp, ready to be renamed onto it. */
static bool stage(const char *path,const char *value,char temp[PATH_SIZE])
{
    if(snprintf(temp,PATH_SIZE,"%s.%ld.tmp",path,(long)getpid()) >= PATH_SIZE) return false;
    FILE *f=fopen(temp,"w");
    if(!f) return false;
    bool ok=fputs(value,f)>=0&&!fflush(f)&&!fsync(fileno(f));
    if(fclose(f)) ok=false;
    if(!ok) unlink(temp);
    return ok;
}
static bool put(const char *path,const char *value)
{
    char temp[PATH_SIZE];
    if(!stage(path,value,temp)) return false;
    if(!rename(temp,path)) { card_settle(path); return true; }
    unlink(temp);
    return false;
}
static bool selected_song(char *path,size_t size)
{
    FILE *f=fopen(SONG_FILE,"r");
    if(!f) return false;
    bool ok=fgets(path,(int)size,f)!=NULL;
    fclose(f);
    if(!ok) return false;
    path[strcspn(path,"\r\n")]=0;
    return valid_path(path,false);
}
static const char *base(const char *p)
{
    const char *s=strrchr(p,'/');
    return s?s+1:p;
}

/* What FFmpeg says, as text: what there is no room for is left out. */
struct log { char *text; size_t size, used; };
static void to_log(void *to,const unsigned char *part,size_t n)
{
    struct log *log=to;
    if(n>log->size-1-log->used) n=log->size-1-log->used;
    memcpy(log->text+log->used,part,n);
    log->text[log->used+=n]=0;
}
/* A song's sound, 16 bit samples, as the peaks of 320 parts of its length. */
struct wave { uint64_t bytes, samples; unsigned char low; unsigned peak, peaks[320]; };
static void to_wave(void *to,const unsigned char *part,size_t n)
{
    struct wave *w=to;
    for(size_t i=0;i<n;++i,++w->bytes) {
        if(w->bytes%2==0) { w->low=part[i]; continue; }
        unsigned bin=(unsigned)(w->bytes/2*320/w->samples);
        if(bin>=320) bin=319;
        int v=(int16_t)(w->low|((unsigned)part[i]<<8));
        unsigned mag=(unsigned)(v<0?-v:v);
        if(mag>w->peaks[bin]) w->peaks[bin]=mag;
        if(mag>w->peak) w->peak=mag;
    }
}
/* The stock Q2 ships ffmpeg 4.2; use argv, never a shell command. All of its output, or of its errors, goes to take. While a song
 * opens, app has the keys: Return ends it. */
static int run_ffmpeg(char *const args[],struct app *app,int output,void (*take)(void *,const unsigned char *,size_t),void *to)
{
    int pipefd[2];
    if(pipe(pipefd)) return -1;
    pid_t parent=getpid(), child=fork();
    if(child==0) {
        /* A tool that Q2 Pod kills takes it along: it would hold the card until the song is over. */
        if(prctl(PR_SET_PDEATHSIG,SIGKILL,0,0,0) || getppid()!=parent) _exit(126);
        close(pipefd[0]);
        dup2(pipefd[1],output);
        close(pipefd[1]);
        /* No pictures: FFmpeg decodes a cover only to learn its size, and a very large one takes more memory than the Q2 has. */
        char *sound[48]={args[0],"-max_pixels","1"};
        for(int i=1;args[i] && i<45;++i) sound[i+2]=args[i];
        execv("/usr/bin/ffmpeg",sound);
        _exit(127);
    }
    close(pipefd[1]);
    if(child<0) { close(pipefd[0]); return -1; }
    unsigned char buf[4096];
    ssize_t n;
    int status=0;
    struct timespec begin, current;
    clock_gettime(CLOCK_MONOTONIC,&begin);
    bool exited=false;
    for(;;) {
        clock_gettime(CLOCK_MONOTONIC,&current);
        if(current.tv_sec-begin.tv_sec>=120) break;
        if(stopped) {
            /* Q2 Pod kills a tool three seconds after it asks it to close: two for what is nearly done, however many runs that takes. */
            static struct timespec closing;
            if(!closing.tv_sec) closing=current;
            if((current.tv_sec-closing.tv_sec)*1000+(current.tv_nsec-closing.tv_nsec)/1000000>=2000) break;
        }
        struct pollfd p[2]={{.fd=pipefd[0],.events=POLLIN},{.fd=app&&app->clip_keys?app->clip_keys:-1,.events=POLLIN}};
        if(poll(p,2,100)>0) {
            char key[64];
            if((p[1].revents&POLLIN) && recv(p[1].fd,key,sizeof key,MSG_DONTWAIT)==7 && !memcmp(key,"k u 170",7)) { app->quit=true; break; }
            if(p[0].revents && (n=read(pipefd[0],buf,sizeof buf))>0) take(to,buf,(size_t)n);
        }
        if(waitpid(child,&status,WNOHANG)==child) {
            exited=true;
            /* What it wrote last: the duration can be there. */
            while((n=read(pipefd[0],buf,sizeof buf))>0) take(to,buf,(size_t)n);
            break;
        }
    }
    if(!exited) { kill(child,SIGKILL); waitpid(child,&status,0); }
    close(pipefd[0]);
    return exited&&WIFEXITED(status)?WEXITSTATUS(status):-1;
}
static int ffmpeg(char *const args[],struct app *app,char *log,size_t size)
{
    struct log to={log,size,0};
    log[0]=0;
    return run_ffmpeg(args,app,STDERR_FILENO,to_log,&to);
}
/* The formats of audio_file() and those that songs with such names are often really in. FFmpeg goes by the contents and
 * knows some 300: playlists, which open other files, and video among them. */
#define SONG_FORMATS "aac,ac3,aiff,ape,asf,au,caf,dsf,flac,iff,matroska,mov,mp3,mpegts,ogg,tta,w64,wav,wv"
#define SONG_INPUT "-format_whitelist",SONG_FORMATS,"-i"
static int song_length(const char *path,struct app *app)
{
    /* FFmpeg prints most songs' tags first and indents every line; Q2 Pod reads up to 64 KB of lyrics. */
    static char log[131072];
    char *args[]={"ffmpeg","-nostdin","-hide_banner",SONG_INPUT,(char *)path,NULL};
    /* Probing without an output file normally exits nonzero. A launch failure
     * or timeout, however, leaves no reliable duration. */
    if(ffmpeg(args,app,log,sizeof log)<0) return 0;
    /* Match the demuxer line, not a filename or a tag containing "Duration: ". */
    const char *p=log;
    const char prefix[]="  Duration: ";
    while(strncmp(p,prefix,sizeof prefix-1)) {
        p=strchr(p,'\n');
        if(!p) return 0;
        ++p;
    }
    p+=sizeof prefix-1;
    int parts[3];
    for(int i=0;i<3;++i) {
        if(strspn(p,"0123456789")!=2) return 0;
        parts[i]=(p[0]-'0')*10+p[1]-'0';
        p+=2;
        if(i<2 && *p++!=':') return 0;
    }
    if(parts[1]>=60 || parts[2]>=60) return 0;
    if(*p=='.') {
        ++p;
        size_t digits=strspn(p,"0123456789");
        if(!digits) return 0;
        p+=digits;
    }
    if(*p && *p!=',' && *p!='\r' && *p!='\n') return 0;
    int seconds=parts[0]*3600+parts[1]*60+parts[2];
    return seconds<=86400 ? seconds : 0;
}
/* FFmpeg closes its file without waiting for the card. */
static bool flushed(const char *path)
{
    FILE *f=fopen(path,"rb");
    if(!f) return false;
    bool ok=!fsync(fileno(f));
    fclose(f);
    return ok;
}
/* Without mp3 a WAV; with it an MP3 where FFmpeg can make one, and *mp3 says what it became. */
static bool make_clip(const char *song,int start,int length,const char *dest,bool *mp3,char *error,size_t error_size)
{
    char offset[24],duration[24],temp[PATH_SIZE];
    if(start<0||length<5||length>30) return false;
    snprintf(offset,sizeof offset,"%d",start);
    snprintf(duration,sizeof duration,"%d",length);
    /* Some FFmpeg builds ship libshine instead of libmp3lame, and the Q2's has neither.
     * Try both MP3 encoders, but never silently export a WAV as MP3. */
    char *encoders[]={"libmp3lame","libshine","pcm_s16le"};
    int i=mp3?0:2,result;
    unsigned mode;
    uint64_t size;
    char log[2048];
    do {
        /* -t goes by the song's own times, which can be damaged. -fs ends the clip at its size in any case: a second is
         * 12000 bytes of MP3 or 88200 of WAV, and headers and the last frame take less than 1000 more. */
        char most[16];
        snprintf(most,sizeof most,"%d",length*(i<2?12000:88200)+4000);
        if(snprintf(temp,sizeof temp,"%s.tmp.%s",dest,i<2?"mp3":"wav")>=(int)sizeof temp) return false;
        char *args[]={"ffmpeg","-nostdin","-v","error","-y","-ss",offset,SONG_INPUT,(char *)song,
                      "-t",duration,"-map","0:a:0","-vn","-ac","1","-ar","44100",
                      "-c:a",encoders[i],"-b:a","96k","-map_metadata","-1","-fs",most,temp,NULL};
        result=ffmpeg(args,NULL,log,sizeof log);
    } while(result!=0 && strstr(log,"Unknown encoder") && ++i<3);
    if(mp3) *mp3=i<2;
    /* Beyond the end of a damaged song FFmpeg succeeds and writes a header only. A second of sound is the least. */
    bool made=result==0 && !file_info(temp,&mode,&size) && S_ISREG(mode), sound=made && size>=(i<2?12000:88200);
    if(sound && (!mp3||flushed(temp)) && !rename(temp,dest)) return true;
    if(error&&error_size) {
        const char *reason=strstr(log,"Permission denied")?"Storage permission denied":
            strstr(log,"No space left")?"SD card full":
            result==127?"FFmpeg unavailable":result<0?"Audio conversion timed out":
            made&&!sound?"No sound in this part of the song":
            result==0?"Cannot save audio file":"Audio conversion failed";
        snprintf(error,error_size,"%s",reason);
        put(ERROR_LOG,log);
    }
    unlink(temp);
    return false;
}static int saved_offset(int *length)
{
    FILE *f=fopen(OFFSET,"r");
    int n=0,l=10;
    if(f) { if(q2_fscanf(f,"%d %d",&n,&l)<1) n=0; fclose(f); }
    if(length) *length=l<5?5:l>30?30:l;
    return n<0?0:n;
}
static bool line_is(const char *path,const char *line)
{
    char now[PATH_SIZE+2];
    FILE *f=fopen(path,"r");
    if(!f) return false;
    bool same=fgets(now,sizeof now,f)&&!strcmp(now,line);
    fclose(f);
    return same;
}
/* Written only when it changes: on a full card the alarm still rings. */
static bool list_song(const char *queue,const char *song)
{
    char list[PATH_SIZE+2];
    if(snprintf(list,sizeof list,"%s\n",song)>=(int)sizeof list) return false;
    return line_is(queue,list)||put(queue,list);
}
/* The clip that rings: where a cut-off save left both, the one that the alarm's list names. */
static const char *ringtone(void)
{
    const char *mp3=CLIP,*wav=OLD_CLIP;
    char list[PATH_SIZE+2];
    bool listed=snprintf(list,sizeof list,"%s\n",wav)<(int)sizeof list&&line_is(QUEUE,list);
    if(!access(wav,R_OK)&&(listed||access(mp3,R_OK))) return wav;
    return access(mp3,R_OK)?NULL:mp3;
}
static bool play_path(const char *song,const char *queue)
{
    char line[PATH_SIZE+32];
    if(access(song,R_OK)||!list_song(queue,song)) return false;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    snprintf(line,sizeof line,"%ld%09ld %s\n",(long)ts.tv_sec,ts.tv_nsec,queue);
    return put(PLAY,line);
}

bool ringtone_load(struct app *app,const char *context)
{
    char song[PATH_SIZE];
    if(context && *context) {
        if(!valid_path(context,false)) return false;
        snprintf(song,sizeof song,"%s",context);
    } else if(!selected_song(song,sizeof song)) return false;
    snprintf(app->clip_path,sizeof app->clip_path,"%s",song);
    snprintf(app->clip_title,sizeof app->clip_title,"%.255s",base(song));
    int duration=song_length(song,app);
    if(duration<5||duration>86400) return false;
    app->clip_duration=duration;
    char old[PATH_SIZE];
    app->clip_length=10;
    app->clip_start=selected_song(old,sizeof old)&&!strcmp(old,song)?saved_offset(&app->clip_length):0;
    if(app->clip_length>duration) app->clip_length=duration;
    if(app->clip_start>duration-app->clip_length) app->clip_start=duration-app->clip_length;
    /* Downsample on-device to 1 kHz mono PCM; stream into 320 peak bins. FFmpeg's own filter for that takes about as
     * long as decoding the song: a short one will do for bars.
     * -fs stops at 16 MB, after 2 h 13 min, or a very long song would run into the two minutes FFmpeg has: later bars stay empty. */
    char *args[]={"ffmpeg","-nostdin","-v","quiet","-y",SONG_INPUT,song,
        "-map","0:a:0","-vn","-ac","1","-af","aresample=1000:filter_size=1","-ar","1000","-fs","16000000","-f","s16le","pipe:1",NULL};
    struct wave wave={.samples=(uint64_t)duration*1000,.peak=1};
    if(run_ffmpeg(args,app,STDOUT_FILENO,to_wave,&wave)!=0) { app->clip_status=-1; return true; }
    for(int i=0;i<320;i++) app->clip_wave[i]=(unsigned char)(wave.peaks[i]*255/wave.peak);
    app->clip_wave_ready=wave.bytes>1;
    return true;
}
bool ringtone_apply(struct app *app,bool save)
{
    char value[48],song[PATH_SIZE]="",offset[PATH_SIZE]="";
    snprintf(app->clip_error,sizeof app->clip_error,"%s",save?"Couldn't save the ringtone":"Couldn't play the preview"); /* where nothing better is known */
    if(!valid_path(app->clip_path,false)||app->clip_start<0||app->clip_length<5||
       app->clip_length>30||app->clip_start>app->clip_duration-app->clip_length) return false;
    if(!save) {
        /* The last preview goes first: renaming over it would mean waiting until all of the new one is on the card. */
        unlink(PREVIEW);
        card_settle(PREVIEW);
        if(!make_clip(app->clip_path,app->clip_start,app->clip_length,PREVIEW,NULL,app->clip_error,sizeof app->clip_error)) return false;
        if(!play_path(PREVIEW,PREVIEW_QUEUE)) return false;
        app->clip_error[0]=0;
        return true;
    }
    /* Write everything before replacing anything: a failed encoding or a full card
     * leaves the old ringtone, its song and its start as they were. */
    const char *candidate=q2_app_path("alarm.pending");
    bool mp3=true;
    if(!make_clip(app->clip_path,app->clip_start,app->clip_length,candidate,&mp3,app->clip_error,sizeof app->clip_error)) return false;
    const char *clip=mp3?CLIP:OLD_CLIP,*other=mp3?OLD_CLIP:CLIP,*now=ringtone();
    /* The list must always name a clip that is there: beside one in the other format, list the new one last. */
    bool beside=now&&!strcmp(now,other);
    snprintf(value,sizeof value,"%d %d",app->clip_start,app->clip_length);
    if(!stage(SONG_FILE,app->clip_path,song)||!stage(OFFSET,value,offset)||
       (!beside&&!list_song(QUEUE,clip))||rename(candidate,clip)||(beside&&!list_song(QUEUE,clip))) {
        if(beside&&access(candidate,F_OK)) unlink(clip); /* only one that this save put there */
        unlink(song); unlink(offset); unlink(candidate);
        return false;
    }
    /* The new clip plays from here on: a song or start that cannot follow it is
     * removed, never left describing the clip it replaced. */
    if(rename(song,SONG_FILE)) { unlink(song); unlink(SONG_FILE); }
    if(rename(offset,OFFSET)) { unlink(offset); unlink(OFFSET); }
    unlink(other);
    unlink(ERROR_LOG);
    card_settle(clip); card_settle(SONG_FILE); card_settle(OFFSET);
    app->clip_error[0]=0;
    return true;
}
bool alarm_play(void)
{
    const char *clip=ringtone();
    return clip&&play_path(clip,QUEUE);
}
void alarm_deadline(int64_t due)
{
    char text[48];
    snprintf(text,sizeof text,"%lld\n",(long long)due);
    if(due<=0) unlink(DEADLINE); else put(DEADLINE,text);
    /* The service sleeps until the time it knows. A call without a question makes it look; this page never waits for it. */
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    struct sockaddr_un addr={ .sun_family=AF_UNIX, .sun_path=SOCK };
    if(fd<0) return;
    (void)!connect(fd,(struct sockaddr *)&addr,sizeof addr);
    close(fd);
}
#define LOOK_AGAIN 30000 /* ms: also without a call, as one may not get through */
static bool starting; /* the menu service looks for the first time */
/* Rings when it is time. How long the service may sleep then, in ms. */
static int alarm_poll(void)
{
    FILE *f=fopen(DEADLINE,"r");
    if(!f) { bool none=errno==ENOENT; unlink(STATE); return none?LOOK_AGAIN:250; } /* or no file or memory is left for now */
    long long due=0;
    int ok=q2_fscanf(f,"%lld",&due);
    fclose(f);
    if(ok!=1 || due<=0) { unlink(DEADLINE); unlink(STATE); return LOOK_AGAIN; }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    int64_t now=(int64_t)ts.tv_sec*1000+ts.tv_nsec/1000000;
    if(now>=due) {
        unlink(DEADLINE);
        /* One that came due while no service ran, as while a computer had the card, is old news after a minute.
         * A service that runs can only be late itself, as with a slow card. */
        if(!starting||now-due<=60000) alarm_play();
        unlink(STATE);
        return LOOK_AGAIN;
    }
    /* Until the player knows to stay awake, retry soon, or sooner if the alarm is due. */
    int wait=LOOK_AGAIN;
    if(access(STATE,F_OK) && !put(STATE,"hold=1\n")) wait=250;
    return due-now<wait?(int)(due-now):wait;
}
static void escaped(FILE *out,const char *s)
{
    for(;*s;s++) {
        unsigned char c=(unsigned char)*s;
        if(c=='%'||c=='\t'||c=='\r'||c=='\n') fprintf(out,"%%%02X",c);
        else fputc(c,out);
    }
}
/* Avoid atoi/strtol: newer glibc inlines atoi through __isoc23_strtol.
 * Protocol escapes are exactly two hex digits, so parse them directly. */
static int hex_digit(unsigned char c)
{
    if(c>='0' && c<='9') return c-'0';
    if(c>='a' && c<='f') return c-'a'+10;
    if(c>='A' && c<='F') return c-'A'+10;
    return -1;
}
static bool decode(char *s)
{
    char *w=s;
    for(char *p=s;*p;p++) {
        if(*p=='%') {
            if(!p[1]||!p[2]) return false;
            int hi=hex_digit((unsigned char)p[1]);
            int lo=hex_digit((unsigned char)p[2]);
            if(hi<0||lo<0||(hi==0&&lo==0)) return false;
            int n=hi*16+lo;
            *w++=(char)n; p+=2;
        } else *w++=*p;
    }
    *w=0;
    return true;
}
static void row(FILE *out,const char *kind,const char *uri,const char *title,const char *sub,const char *ctx)
{
    const char *fields[]={kind,uri,title,sub,ctx,""};
    for(int i=0;i<6;i++) { if(i) fputc('\t',out); escaped(out,fields[i]); }
    fputc('\n',out);
}
static void header(FILE *out,const char *id,const char *message,const char *cursor)
{
    fprintf(out,"Q2SPOT/1\n%s\tok\t",id);
    escaped(out,message); fputc('\t',out); escaped(out,cursor); fputc('\n',out);
}
bool ringtone_saved(void)
{
    return access(CLIP,R_OK)==0||access(OLD_CLIP,R_OK)==0;
}
static void sound_menu(FILE *out,const char *id)
{
    char path[PATH_SIZE];
    header(out,id,"","");
    bool saved=ringtone_saved();
    row(out,"info","",q2l_text("Timer Ringtone"),saved?q2l_text("Saved"):q2l_text("None"),"");
    if(saved && selected_song(path,sizeof path)) row(out,"info","",q2l_text("Song"),base(path),"");
    row(out,"list","folder",q2l_text("Choose Song"),"",CARD);
    if(saved && selected_song(path,sizeof path)) row(out,"screen","ringtone",q2l_text("Edit Ringtone"),"","");
    if(saved) {
        row(out,"action","preview",q2l_text("Preview Ringtone"),"","");
        row(out,"list","clear",q2l_text("Clear Ringtone"),"","");
    }
}
/* Read only one directory. Bound memory to 48 names, and page by a stable
 * lexicographic cursor rather than loading the entire music collection. */
static void folder(FILE *out,const char *id,const char *path,const char *cursor)
{
    struct entry { char name[PATH_SIZE]; bool dir; } entries[48]; /* 255 letters can be 765 bytes: dirent's own size is no limit */
    unsigned n=0; bool more=false;
    if(!valid_path(path,true)) { header(out,id,"",""); row(out,"info","",q2l_text("Folder unavailable"),"",""); return; }
    DIR *d=opendir(path);
    if(!d) { header(out,id,"",""); row(out,"info","",q2l_text("Folder unavailable"),"",""); return; }
    struct dirent *e;
    while((e=readdir(d))) {
        if(e->d_name[0]=='.'||strcmp(e->d_name,cursor)<=0||strpbrk(e->d_name,"\r\n\t")) continue;
        char full[PATH_SIZE];
        if(snprintf(full,sizeof full,"%s/%s",path,e->d_name)>=(int)sizeof full) continue;
        unsigned i=0;
        while(i<n&&strcmp(entries[i].name,e->d_name)<0) i++;
        /* Each look at a file can make the card read the folder from its start, and the alarm waits meanwhile: none for
         * what comes after this page, or is no song by its name. */
        if((i>=48&&more)||(e->d_type==DT_REG&&!audio_file(e->d_name))) continue;
        bool dir=e->d_type!=DT_REG&&valid_path(full,true);
        if(!dir&&!valid_path(full,false)) continue;
        if(i>=48) { more=true; continue; }
        if(n==48) more=true; else n++;
        memmove(entries+i+1,entries+i,(n-i-1)*sizeof entries[0]);
        snprintf(entries[i].name,sizeof entries[i].name,"%s",e->d_name);
        entries[i].dir=dir;
    }
    closedir(d);
    header(out,id,"",more&&n?entries[n-1].name:"");
    for(unsigned i=0;i<n;i++) {
        char full[PATH_SIZE];
        if(snprintf(full,sizeof full,"%s/%s",path,entries[i].name)>=(int)sizeof full) continue;
        row(out,entries[i].dir?"list":"screen",entries[i].dir?"folder":"ringtone",entries[i].name,"",full);
    }
    if(!n) row(out,"info","",q2l_text("No Songs"),"","");
}

static void reply(int fd)
{
    char request[8193], id[24], op[24];
    size_t used = 0;
    struct timeval timeout = { .tv_sec = 2 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    while (used < sizeof request - 1) {
        ssize_t n = read(fd, request + used, sizeof request - 1 - used);
        if (n < 0) return;
        if (!n) break;
        used += (size_t)n;
    }
    request[used] = 0;
    if (strncmp(request, "Q2SPOT/1\n", 9) ||
        q2_sscanf(request + 9, "%23[0-9]\t%23[^\t\r\n]", id, op) != 2)
        return;
    /* run could not copy the files of the app's old folder. What a tool saves now would take their place,
     * so none opens. The service ends after this answer, and Q2 Pod's Retry runs run again. */
    if (getenv("Q2_IMPORT_FAILED")) {
        dprintf(fd, "Q2SPOT/1\n%s\terror\tCannot copy your old data - card full?\t\n", id);
        stopped = 1;
        return;
    }
    if (!strcmp(op,"weather") || !strncmp(op,"wx-",3) || !strcmp(op,"search")) {
        weather_browse_reply(fd, request); return;
    }
    int copy = dup(fd);
    FILE *out = fdopen(copy, "w");
    if (!out) { close(copy); return; } /* one that stays open keeps Q2 Pod waiting for the rest of the reply */
    if (!strcmp(op, "menu")) {
        fprintf(out, "Q2SPOT/1\n%s\tok\t\t\n", id);
        for (unsigned i = 0; i < sizeof tools / sizeof tools[0]; ++i) {
            row(out,"screen",tools[i].uri,q2l_text(tools[i].title),"","");
        }
        row(out,"list","weather",q2l_text("Weather"),"","");
        row(out,"list","sound",q2l_text("Ringtone Editor"),"","");
    } else if(!strcmp(op,"timer")) {
        header(out,id,"","");
        row(out,"screen","timer",q2l_text("Set Timer"),"","");
        row(out,"list","sound",q2l_text("Ringtone Editor"),"","");
    } else if(!strcmp(op,"sound")) {
        sound_menu(out,id);
    } else if(!strcmp(op,"preview")) {
        header(out,id,alarm_play()?q2l_text("Playing"):q2l_text("No Ringtone"),"");
    } else if(!strcmp(op,"clear")) {
        /* its own page: the press that clears is a second one */
        header(out,id,"","");
        bool saved=ringtone_saved();
        row(out,"info","",q2l_text("Timer Ringtone"),saved?q2l_text("Saved"):q2l_text("None"),"");
        if(saved) row(out,"action","clearnow",q2l_text("Clear Ringtone"),"","");
    } else if(!strcmp(op,"clearnow")) {
        unlink(SONG_FILE); unlink(CLIP); unlink(OLD_CLIP); unlink(OFFSET);
        card_settle(CLIP);
        header(out,id,q2l_text(ringtone_saved()?"Couldn't clear the ringtone":"Cleared"),"");
    } else if(!strcmp(op,"folder")) {
        char *arg=request+9;
        arg=strchr(arg,'\t');
        if(arg) arg=strchr(arg+1,'\t');
        if(arg) {
            arg++;
            char *end=strpbrk(arg,"\r\n");
            if(end) *end=0;
            char *cursor=strchr(arg,'\t');
            if(cursor) *cursor++=0;
            if(!cursor) cursor="";
            if(decode(arg)&&(!*cursor||decode(cursor))) {
                folder(out,id,arg,cursor);
            } else header(out,id,q2l_text("Folder unavailable"),"");
        } else header(out,id,q2l_text("Folder unavailable"),"");
    } else {
        fprintf(out, "Q2SPOT/1\n%s\tunsupported\t\t\n", id);
    }
    fclose(out);
}

int menu_serve(void)
{
    /* Read once, into memory: the card can go, and a new language restarts the Q2. */
    q2l_init_menu(getenv("Q2_LANG_DATA") ? getenv("Q2_LANG_DATA") : "/mnt/data", q2_app_path("lang"));
    struct sigaction sa = { .sa_handler = browse_stop };
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 1;
    struct sockaddr_un addr = { .sun_family = AF_UNIX, .sun_path = SOCK };
#ifdef HOST_TEST
    const char *root = getenv("WEATHER_ROOT");
    if (root && snprintf(addr.sun_path, sizeof addr.sun_path, "%s%s", root, SOCK) >= (int)sizeof addr.sun_path) {
        close(fd); return 1;
    }
#endif
    unlink(addr.sun_path);
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) || listen(fd, 4)) {
        close(fd);
        unlink(addr.sun_path);
        return 1;
    }
    starting = true;
    menu_fd = fd;
    while (!stopped) {
        int wait = LOOK_AGAIN;
 #ifdef HOST_TEST
        if (!getenv("WEATHER_ROOT")) wait = alarm_poll();
 #else
        wait = alarm_poll();
 #endif
        starting = false;
        weather_browse_tick();
        struct pollfd waitfd={.fd=fd,.events=POLLIN};
        if(poll(&waitfd,1,wait)<=0) continue;
        int client = accept(fd, NULL, NULL);
        if (client < 0) {
            if (errno == EINTR) continue;
            /* None left for now. Not the end of the service: the timer's alarm needs it. */
            if (errno == EMFILE || errno == ENFILE || errno == ENOMEM || errno == ENOBUFS) { poll(NULL, 0, 200); continue; }
            break;
        }
        reply(client);
        close(client);
    }
    weather_browse_stop();
    menu_fd = -1;
    close(fd);
    unlink(addr.sun_path);
    return 0;
}
