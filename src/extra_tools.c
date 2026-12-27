/* SPDX-License-Identifier: GPL-3.0-only */
#include "extra_tools.h"
#include "card_settle.h"
#include "converter_units.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <unistd.h>

#define MINUTE_MS 60000LL
#define MAX_TIMER_MS (23LL*3600000LL+59LL*60000LL)
#define COUNTER_LIMIT 9999999

static int bounded(int value, int lo, int hi) {
    return value < lo ? lo : value > hi ? hi : value;
}
static int64_t bounded_ms(int64_t value) {
    return value < 1000 ? 1000 : value > MAX_TIMER_MS ? MAX_TIMER_MS : value;
}
static int64_t left_ms(int64_t due, int64_t now) {
    return due > now ? due - now : 0;
}
static void duration(char *out, size_t size, int64_t milliseconds) {
    int64_t total=(milliseconds+999)/1000;
    snprintf(out,size,"%02lld:%02lld:%02lld",
             (long long)(total/3600),(long long)(total/60%60),(long long)(total%60));
}
static bool counter_save(EventCounterState *s) {
    if(!s->path[0] || s->load_failed) return false;
    char temp[sizeof s->path+8];
    if(snprintf(temp,sizeof temp,"%s.tmp",s->path)>=(int)sizeof temp) return false;
    FILE *f=fopen(temp,"wb");
    if(!f) return false;
    bool ok=true;
    for(int i=0;i<4;i++)
        if(fprintf(f,"%d\n",s->values[i])<0) ok=false;
    if(fflush(f)!=0)ok=false;
    /* Keep the last good counts until the new file is on the card. */
    if(ok && fsync(fileno(f))!=0)ok=false;
    if(fclose(f)!=0)ok=false;
    if(ok && rename(temp,s->path)==0) {
        card_settle(s->path);
        return true;
    }
    unlink(temp);
    return false;
}
static uint32_t next_random(RandomState *s) {
    uint32_t x=s->seed;
    x^=x<<13;x^=x>>17;x^=x<<5;
    s->seed=x?x:0x51633e2du;
    return s->seed;
}
static int random_from(RandomState *s,int lo,int hi) {
    return lo+(int)(next_random(s)%(unsigned)(hi-lo+1));
}
static void random_roll(RandomState *s) {
    s->result=random_from(s,s->lo,s->hi);
}
void extra_init(ExtraTools *s, const char *task_path) {
    memset(s,0,sizeof *s);
    s->pomo.work_minutes=25;
    s->pomo.break_minutes=5;
    s->pomo.remaining_ms=25*MINUTE_MS;
    s->metro.bpm=120;
    s->metro.beats_per_bar=4;
    s->countdown.remaining_ms=5*MINUTE_MS;
    s->countdown.preset_ms=5*MINUTE_MS;
    strcpy(s->converter.entry,"10");
    s->converter.to=1;
    s->converter.fresh=true;
    s->random.seed=(uint32_t)time(NULL)^0x9e3779b9u;
    if(!s->random.seed)s->random.seed=1;
    s->random.lo=1;s->random.hi=100;s->random.dice=2;
    random_roll(&s->random); /* something to show at once */
    s->random.face[0]=random_from(&s->random,1,6);
    s->random.face[1]=random_from(&s->random,1,6);
    s->random.heads=random_from(&s->random,0,1);
    static const int start[ENG_MODES][3]={{48,190,0},{130,88,96},{200,280,0}}; /* 100 ohm 20 mA; 5 V 4.7k 10k; 3000 mAh 200 mA */
    memcpy(s->engineering.at,start,sizeof start);
    s->binary.base=2;
    s->binary.fresh=true;
    if(task_path) {
        const char *slash=strrchr(task_path,'/');
        if(slash) {
            size_t len=(size_t)(slash-task_path);
            if(len+14<sizeof s->counter.path) {
                memcpy(s->counter.path,task_path,len);
                strcpy(s->counter.path+len,"/counters.tsv");
            }
        }
    }
    FILE *f=s->counter.path[0]?fopen(s->counter.path,"rb"):NULL;
    if(f) {
        int v[4], count=0, got=0;
        for(;count<4 && (got=fscanf(f,"%d",&v[count]))==1;count++)
            if(v[count]<0||v[count]>COUNTER_LIMIT)break;
        int extra;
        do {extra=fgetc(f);} while(extra==' ' || extra=='\t' || extra=='\r' || extra=='\n');
        s->counter.load_failed=ferror(f)!=0;
        fclose(f);
        if(count==4 && extra==EOF)memcpy(s->counter.values,v,sizeof v);
        else if(count || got==1 || extra!=EOF)s->counter.load_failed=true; /* not empty, so there is something the next press must not write over */
    } else if(s->counter.path[0]) s->counter.load_failed=errno!=ENOENT;
}
void extra_enter(ExtraTools *s, ToolKind kind, int64_t now) {
    (void)now;
    if(kind==TOOL_METRONOME && s->metro.bpm==0)s->metro.bpm=120;
}
/* Classic metronome pendulum and tempo scale. No libm here: the Q2
 * cross build has no libm to link, so sine is a Taylor polynomial
 * (accurate to ~1e-4 over [-pi, pi]) and the log tempo scale is a
 * table of log-spaced marks, linearly interpolated. */
static double metro_sin(double x)
{
    /* Reduce to [-pi, pi] without fmod, then reflect into [-pi/2,
     * pi/2], where the Taylor polynomial is accurate to ~2e-4. */
    const double pi = 3.141592653589793;
    while (x > pi) x -= 2.0 * pi;
    while (x < -pi) x += 2.0 * pi;
    if (x > pi / 2.0) x = pi - x;
    else if (x < -pi / 2.0) x = -pi - x;
    const double x2 = x * x;
    return x * (1.0 - x2 / 6.0 * (1.0 - x2 / 20.0 * (1.0 - x2 / 42.0)));
}
double metro_pendulum_angle_deg(int bpm, int64_t elapsed_ms)
{
    if (bpm <= 0 || elapsed_ms < 0) return 0.0;
    /* Beat period 60000/bpm ms; phase in [0,1) from integer cycles. */
    const double cycles = (double)elapsed_ms * (double)bpm / 60000.0;
    const double phase = cycles - (double)(int64_t)cycles;
    return METRO_PENDULUM_MAX_DEG *
           metro_sin(2.0 * 3.141592653589793 * phase);
}
double metro_weight_dist(int bpm)
{
    /* Log tempo scale, 40 BPM at the top of the rod to 208 at the
     * pivot end: the weight rides high for slow tempos, low for fast. */
    static const struct { int bpm; double dist; } marks[] = {
        {40, 115}, {60, 100}, {80, 88}, {100, 78}, {120, 65},
        {140, 56}, {160, 48}, {180, 44}, {208, 40},
    };
    if (bpm <= marks[0].bpm) return marks[0].dist;
    const int n = (int)(sizeof marks / sizeof marks[0]);
    if (bpm >= marks[n - 1].bpm) return marks[n - 1].dist;
    for (int i = 0; i + 1 < n; ++i) {
        if (bpm >= marks[i].bpm && bpm <= marks[i + 1].bpm) {
            double t = (double)(bpm - marks[i].bpm) /
                       (double)(marks[i + 1].bpm - marks[i].bpm);
            return marks[i].dist + t * (marks[i + 1].dist - marks[i].dist);
        }
    }
    return marks[n - 1].dist;
}
int metro_scale_y(int bpm, int pivot_y)
{
    return pivot_y - (int)(metro_weight_dist(bpm) + 0.5);
}
void metro_rod_dir(double angle_deg, double *sx, double *cy)
{
    const double pi = 3.141592653589793;
    const double rad = angle_deg * pi / 180.0;
    *sx = metro_sin(rad);
    *cy = metro_sin(pi / 2.0 - rad);
}
void extra_tick(ExtraTools *s, int64_t now) {
    if(s->countdown.running && now>=s->countdown.due_ms) {
        s->countdown.running=false;
        s->countdown.remaining_ms=0;
    }
    if(s->pomo.running && now>=s->pomo.due_ms) {
        /* Advance across elapsed intervals without spinning forever after
         * a long suspend. All timing uses Q2's monotonic clock. */
        for(int i=0;i<8 && s->pomo.running && now>=s->pomo.due_ms;i++) {
            if(s->pomo.phase==0)s->pomo.sessions++;
            s->pomo.phase^=1;
            int minutes=s->pomo.phase?s->pomo.break_minutes:s->pomo.work_minutes;
            s->pomo.due_ms+=minutes*MINUTE_MS;
        }
        if(now>=s->pomo.due_ms) {
            int minutes=s->pomo.phase?s->pomo.break_minutes:s->pomo.work_minutes;
            s->pomo.due_ms=now+minutes*MINUTE_MS;
        }
    }
}
/* Howard Hinnant civil-date algorithm; Gregorian, no local time/DST
 * arithmetic, for dates ranging 1900-2100. */
static int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y-=m<=2;
    const int era=(y>=0?y:y-399)/400;
    const unsigned yoe=(unsigned)(y-era*400);
    const int mp=(int)m+(m>2?-3:9);
    const unsigned doy=(153u*(unsigned)mp+2)/5+d-1;
    const unsigned yrc=yoe*365+yoe/4-yoe/100+doy;
    return (int64_t)era*146097+(int64_t)yrc-719468;
}
static void civil_from_days(int64_t days, int *y, unsigned *m, unsigned *d) {
    days+=719468;
    const int era=(int)((days>=0?days:days-146096)/146097);
    const unsigned doe=(unsigned)(days-(int64_t)era*146097);
    const unsigned yoe=(doe-doe/1460+doe/36524-doe/146096)/365;
    int year=(int)yoe+era*400;
    const unsigned doy=doe-(365*yoe+yoe/4-yoe/100);
    const unsigned mp=(5*doy+2)/153;
    *d=doy-(153*mp+2)/5+1;
    *m=(unsigned)((int)mp+(mp<10?3:-9));
    year+=*m<=2;
    *y=year;
}
static void pomodoro_action(PomodoroState *s, int code, int64_t now) {
    int minutes=s->phase?s->break_minutes:s->work_minutes;
    if(code==0) {
        if(s->running) {
            s->remaining_ms=left_ms(s->due_ms,now);
            s->running=false;
        } else {
            if(s->remaining_ms<1000)s->remaining_ms=(int64_t)minutes*MINUTE_MS;
            s->due_ms=now+s->remaining_ms;s->running=true;
        }
    } else if(code==1) {
        s->running=false;s->remaining_ms=(int64_t)minutes*MINUTE_MS;
    } else if(code==2) {
        s->running=false;s->phase^=1;
        s->remaining_ms=(int64_t)(s->phase?s->break_minutes:s->work_minutes)*MINUTE_MS;
    }
}
/* A session under way keeps its length: a change counts from the next one. */
static int pomodoro_adjust(PomodoroState *s,int card,int steps) {
    int *minutes=card?&s->break_minutes:&s->work_minutes,old=*minutes;
    *minutes=bounded(old+steps,1,card?60:99);
    if(s->phase==card && !s->running && s->remaining_ms==old*MINUTE_MS) s->remaining_ms=*minutes*MINUTE_MS;
    return *minutes-old;
}
void pomodoro_write(const PomodoroState *s,char *text,size_t size) {
    snprintf(text,size,"%lld %lld %d %d %d %d %d\n",(long long)s->due_ms,(long long)s->remaining_ms,
             s->work_minutes,s->break_minutes,s->sessions,s->phase,s->running);
}
bool pomodoro_read(PomodoroState *s,const char *text,int64_t now) {
    long long due,remaining;
    int work,rest,sessions,phase,running;
    if(sscanf(text,"%lld %lld %d %d %d %d %d",&due,&remaining,&work,&rest,&sessions,&phase,&running)!=7) return false;
    if(work<1||work>99||rest<1||rest>60||sessions<0||sessions>COUNTER_LIMIT||phase<0||phase>1||running<0||running>1||
       remaining<0||remaining>99*MINUTE_MS||(running&&(due<0||due-now>99*MINUTE_MS))) return false;
    *s=(PomodoroState){due,remaining,work,rest,sessions,phase,running};
    if(running && now-due>60*MINUTE_MS) { /* left behind long ago */
        s->running=false;s->phase=s->sessions=0;
        s->remaining_ms=work*MINUTE_MS;
    }
    return true;
}
void metro_click_pcm(int16_t *stereo, bool accent)
{
    unsigned period = accent ? 24 : 40;
    int amplitude = accent ? 12000 : 8000;
    for (unsigned i = 0; i < METRO_CLICK_FRAMES; ++i) {
        unsigned phase = i % period;
        int wave = phase < period / 2 ? (int)(4 * phase) - (int)period
                                      : (int)(3 * period) - (int)(4 * phase);
        int envelope = (int)(METRO_CLICK_FRAMES - i);
        int sample = wave * amplitude / (int)period;
        sample = sample * envelope / (int)METRO_CLICK_FRAMES;
        if (i < 24)
            sample = sample * (int)i / 24;
        stereo[2 * i] = stereo[2 * i + 1] = (int16_t)sample;
    }
}
int64_t metro_beat_index(const MetronomeState *m, int64_t now)
{
    if (!m->running || m->bpm < 30 || m->bpm > 300 || now < m->start_ms)
        return -1;
    int64_t elapsed = now - m->start_ms;
    return (elapsed / 60000) * m->bpm + (elapsed % 60000) * m->bpm / 60000;
}
void metronome_turn(MetronomeState *s,int steps,int64_t now) {
    int bpm=bounded(s->bpm+steps,30,300);
    if(s->running && now>s->start_ms) s->start_ms=now-((now-s->start_ms)*s->bpm+bpm/2)/bpm;
    s->bpm=bpm;
    s->turns++;
}
static void metronome_action(MetronomeState *s,int code,int64_t now) {
    if(code>=0 && code<=6) ++s->restarts; /* all except Mute start the bar again */
    if(code==7) s->muted=!s->muted;
    if(code==0) {s->running=!s->running;s->start_ms=now;}
    if(code==1||code==2||code==3||code==4) {
        int delta=code==1?-1:code==2?1:code==3?-10:10;
        s->bpm=bounded(s->bpm+delta,30,300);s->start_ms=now;
    }
    if(code==5) {s->beats_per_bar=s->beats_per_bar==3?4:s->beats_per_bar==4?6:3;s->start_ms=now;}
    if(code==6) {
        if(s->last_tap_ms>0 && now>s->last_tap_ms) {
            int64_t elapsed=now-s->last_tap_ms;
            if(elapsed>=200 && elapsed<=2000)
                s->bpm=bounded((int)(60000/elapsed),30,300);
        }
        s->last_tap_ms=now;s->start_ms=now;
    }
}
static void countdown_action(CountdownState *s,int code,int64_t now) {
    if(code==0) {
        if(s->running){s->remaining_ms=left_ms(s->due_ms,now);s->running=false;}
        else if(s->remaining_ms>0){s->due_ms=now+s->remaining_ms;s->running=true;}
    }
    if(code==1) {s->running=false;s->remaining_ms=s->preset_ms;}
    if(code>=2 && code<=5 && !s->running) {
        int64_t delta=code==2?-MINUTE_MS:code==3?MINUTE_MS:
                      code==4?-10000:10000;
        s->remaining_ms=bounded_ms(s->remaining_ms+delta);
        s->preset_ms=s->remaining_ms;
    }
}
const char *converter_category(const ConverterState *s) { return categories[s->kind].name; }
const char *converter_unit(const ConverterState *s,bool target) {
    return categories[s->kind].units[target?s->to:s->from].name;
}
bool converter_result(const ConverterState *s,double *out) {
    const Unit *units=categories[s->kind].units,*from=&units[s->from],*to=&units[s->to];
    char *end;
    double value=strtod(s->entry,&end);
    if(end==s->entry || *end) return false;
    if(units==fuel) { /* the further a liter goes, the less a way takes */
        if(value<=0) return false;
        double per_liter=from->scale<0?-from->scale/value:value*from->scale;
        *out=to->scale<0?-to->scale/per_liter:per_liter/to->scale;
        return true;
    }
    double base=value*from->scale+from->offset;
    if(units==temperature && base<-.000000001) return false;
    *out=from==to?value:(base-to->offset)/to->scale;
    if(units==temperature && *out<1e-9 && *out>-1e-9) *out=0; /* 32 F is 0 C, not nearly */
    return true;
}
const char *converter_limit(const ConverterState *s) {
    return categories[s->kind].units==fuel?"Must be above 0":"Below absolute zero";
}
void converter_key(ConverterState *s,int code) {
    if(code==18) { for(int i=0;i<3;i++) converter_key(s,4); return; }
    if(code==1) {
        int old=s->from;s->from=s->to;s->to=old;
    } else if(code==16) {
        strcpy(s->entry,"0");s->fresh=true;
    } else if(code==17) {
        size_t n=strlen(s->entry);
        if(n>1)s->entry[n-1]=0;
        else strcpy(s->entry,"0");
        if(!strcmp(s->entry,"-"))strcpy(s->entry,"0");
        s->fresh=false;
    } else if(code==15) {
        if(s->entry[0]=='-')memmove(s->entry,s->entry+1,strlen(s->entry));
        else if(strlen(s->entry)<sizeof s->entry-1) {
            memmove(s->entry+1,s->entry,strlen(s->entry)+1);s->entry[0]='-';
        }
        s->fresh=false;
    } else if(code>=4 && code<=14) {
        char ch=code==14?'.':(char)('0'+code-4);
        if(s->fresh){strcpy(s->entry,"0");s->fresh=false;}
        size_t n=strlen(s->entry);
        if(ch=='.' && strchr(s->entry,'.'))return;
        if(ch!='.' && (!strcmp(s->entry,"0")||!strcmp(s->entry,"-0"))) {
            s->entry[n-1]=ch;return;
        }
        if(n<15){s->entry[n]=ch;s->entry[n+1]=0;}
    }
}
static void random_action(RandomState *s,int code) {
    if(code==1) s->dice=3-s->dice;
    if(code>=10 && code<10+RANDOM_KINDS) s->kind=code-10;
    if(code!=0) return;
    if(s->kind==RANDOM_NUMBER) {
        memmove(s->before+1,s->before,sizeof s->before-sizeof s->before[0]);
        s->before[0]=s->result;
        if(s->before_count<4) s->before_count++;
        random_roll(s);
    } else if(s->kind==RANDOM_DICE) {
        for(int i=0;i<2;i++) s->face[i]=random_from(s,1,6);
    } else {
        s->heads=random_from(s,0,1);
        int *count=s->heads?&s->heads_count:&s->tails_count;
        if(*count<COUNTER_LIMIT) ++*count;
    }
}
int64_t date_result(const DateState *s,const struct tm *today,int *year,int *month,int *day,int *weekday) {
    int64_t from=days_from_civil(today->tm_year+1900,(unsigned)today->tm_mon+1,(unsigned)today->tm_mday);
    int at=(today->tm_year+1900)*12+today->tm_mon+s->months, y=at/12, m=at%12+1;
    unsigned last=(unsigned)(days_from_civil(m==12?y+1:y,m==12?1:(unsigned)m+1,1)-days_from_civil(y,(unsigned)m,1));
    unsigned d=(unsigned)today->tm_mday>last?last:(unsigned)today->tm_mday; /* 31 January + 1 month is February's last day */
    int64_t to=days_from_civil(y,(unsigned)m,d)+s->weeks*7+s->days;
    unsigned mm,dd;
    civil_from_days(to,year,&mm,&dd);
    *month=(int)mm;*day=(int)dd;
    *weekday=(int)(((to+4)%7+7)%7);
    return to-from;
}
/* Resistors turn through the E24 series, the rest through every value of two figures. */
static const int e24[]={10,11,12,13,15,16,18,20,22,24,27,30,33,36,39,43,47,51,56,62,68,75,82,91};
static const struct { bool resistor; double divide; int last; } scales[ENG_MODES][3]={
    {{true,10,168},{false,1e5,450}},                /* 1 ohm to 10 M, 100 uA to 10 A */
    {{false,100,360},{true,10,168},{true,10,168}},  /* 0.1 V to 1 kV */
    {{false,1,360},{false,100,450}},                /* 10 mAh to 100 Ah, 0.1 mA to 10 A */
};
int engineering_fields(const EngineeringState *s) { return s->mode==ENG_DIVIDER?3:2; }
double engineering_value(const EngineeringState *s,int field) {
    int at=s->at[s->mode][field],per=scales[s->mode][field].resistor?24:90;
    double value=per==24?e24[at%24]:10+at%90;
    for(int i=at/per;i>0;i--) value*=10;
    return value/scales[s->mode][field].divide;
}
static unsigned binary_apply(BinaryState *s) {
    unsigned a=s->held,b=s->value;
    switch(s->op) {
    case BIN_AND: return a&b;
    case BIN_OR: return a|b;
    case BIN_XOR: return a^b;
    case BIN_ADD: return a+b;
    case BIN_SUB: return a-b;
    case BIN_MUL: return a*b;
    default:
        if(!b) { s->error=true; return 0; }
        return a/b;
    }
}
static void binary_action(BinaryState *s,int code) {
    if(code==BIN_BASE) { s->base=s->base==2?10:s->base==10?16:2; s->fresh=true; return; }
    if(code==BIN_CLEAR || s->error) {
        *s=(BinaryState){.base=s->base,.fresh=true};
        if(code==BIN_CLEAR || code>=BIN_AND) return;
    }
    if(code>=0 && code<s->base) {
        if(s->fresh) s->value=0;
        if(s->value*(unsigned)s->base+(unsigned)code<=0xffff) s->value=s->value*(unsigned)s->base+(unsigned)code;
        s->operand=true;s->fresh=false;
    } else if(code==BIN_DELETE) {
        s->value/=(unsigned)s->base;
        s->operand=true;s->fresh=false;
    } else if(code==BIN_NOT || code==BIN_LEFT || code==BIN_RIGHT) {
        s->value=(code==BIN_NOT?~s->value:code==BIN_LEFT?s->value<<1:s->value>>1)&0xffff;
        s->operand=s->fresh=true;
    } else if(code>=BIN_AND) {
        if(s->op && !s->operand && code==BIN_EQUALS) return;
        if(s->op && s->operand) s->value=binary_apply(s)&0xffff;
        s->held=s->value;
        s->op=s->error || code==BIN_EQUALS?0:code;
        s->operand=false;s->fresh=true;
    }
}
/* The lists go round: the last unit is one step before the first. */
static int around(int at,int count) {
    at%=count;
    return at<0?at+count:at;
}
static void converter_adjust(ConverterState *s,int card,int steps) {
    if(card==0) {
        s->kind=around(s->kind+steps,CATEGORY_COUNT);
        s->from=0;s->to=1;
    } else {
        int *unit=card==1?&s->from:&s->to;
        *unit=around(*unit+steps,categories[s->kind].count);
    }
}
static const int date_limit[]={1200,999,9999}; /* months, weeks, days */
static int adjust_bounded(int *value,int steps,int low,int high) {
    int old=*value;
    *value=bounded(old+steps,low,high);
    return *value-old;
}
int extra_adjust(ExtraTools *s,ToolKind kind,int card,int steps) {
    if(kind==TOOL_CONVERTER) { converter_adjust(&s->converter,card,steps); return steps; }
    if(kind==TOOL_POMODORO) return pomodoro_adjust(&s->pomo,card,steps);
    if(kind==TOOL_RANDOM && card==0) return adjust_bounded(&s->random.lo,steps,0,s->random.hi);
    if(kind==TOOL_RANDOM) return adjust_bounded(&s->random.hi,steps,s->random.lo,RANDOM_LIMIT);
    if(kind==TOOL_DATE) {
        int *value=card==0?&s->date.months:card==1?&s->date.weeks:&s->date.days;
        return adjust_bounded(value,steps,-date_limit[card],date_limit[card]);
    } else if(kind==TOOL_ENGINEERING) {
        EngineeringState *e=&s->engineering;
        return adjust_bounded(&e->at[e->mode][card],steps,0,scales[e->mode][card].last);
    }
    return 0;
}
bool extra_write(const ExtraTools *s,ToolKind kind,char *text,size_t size) {
    const ConverterState *c=&s->converter;
    const EngineeringState *e=&s->engineering;
    const BinaryState *b=&s->binary;
    const RandomState *r=&s->random;
    if(kind==TOOL_CONVERTER) snprintf(text,size,"%d %d %d %d %s\n",c->kind,c->from,c->to,c->fresh,c->entry);
    else if(kind==TOOL_ENGINEERING) snprintf(text,size,"%d %d %d %d\n",e->mode,e->at[e->mode][0],e->at[e->mode][1],e->at[e->mode][2]);
    else if(kind==TOOL_DATE) snprintf(text,size,"%d %d %d\n",s->date.months,s->date.weeks,s->date.days);
    else if(kind==TOOL_METRONOME) snprintf(text,size,"%d %d %d\n",s->metro.bpm,s->metro.beats_per_bar,s->metro.muted);
    else if(kind==TOOL_RANDOM)
        snprintf(text,size,"%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",r->kind,r->lo,r->hi,r->result,r->dice,r->face[0],r->face[1],
                 r->heads,r->heads_count,r->tails_count,r->before_count,r->before[0],r->before[1],r->before[2],r->before[3]);
    else if(kind==TOOL_BINARY && !b->error) snprintf(text,size,"%d %u %u %d %d %d\n",b->base,b->value,b->held,b->op,b->operand,b->fresh);
    else return false;
    return true;
}
/* Exactly so many whole numbers, each from 0 to its last (NULL: any). */
static bool numbers(const char *text,int *value,const int *last,int count) {
    for(int i=0;i<count;i++) {
        char *end;
        long n=strtol(text,&end,10);
        if(end==text || n!=(int)n || (last && (n<0 || n>last[i]))) return false;
        value[i]=(int)n;text=end;
    }
    return !*text;
}
bool converter_read(ConverterState *s,const char *text) {
    int fresh,at=0;
    char *end;
    if(sscanf(text,"%d %n",&fresh,&at)!=1 || !at || fresh<0 || fresh>1) return false;
    text+=at;
    size_t length=strlen(text);
    if(!length || length>16 || text[strspn(text,"-.0123456789")]) return false;
    strtod(text,&end);
    if(*end) return false;
    s->fresh=fresh;
    strcpy(s->entry,text);
    return true;
}
bool extra_read(ExtraTools *s,ToolKind kind,const char *text) {
    int v[15],at=0;
    if(kind==TOOL_CONVERTER) {
        ConverterState c={0};
        if(sscanf(text,"%d %d %d %n",&c.kind,&c.from,&c.to,&at)!=3 || !at || c.kind<0 || c.kind>=CATEGORY_COUNT ||
           c.from<0 || c.from>=categories[c.kind].count || c.to<0 || c.to>=categories[c.kind].count ||
           !converter_read(&c,text+at)) return false;
        s->converter=c;
    } else if(kind==TOOL_ENGINEERING) {
        if(!numbers(text,v,NULL,4) || v[0]<0 || v[0]>=ENG_MODES) return false;
        for(int i=0;i<3;i++) if(v[1+i]<0 || v[1+i]>scales[v[0]][i].last) return false;
        s->engineering.mode=v[0];
        memcpy(s->engineering.at[v[0]],v+1,sizeof s->engineering.at[0]);
    } else if(kind==TOOL_DATE) {
        if(!numbers(text,v,NULL,3)) return false;
        for(int i=0;i<3;i++) if(v[i]<-date_limit[i] || v[i]>date_limit[i]) return false;
        s->date=(DateState){v[0],v[1],v[2]};
    } else if(kind==TOOL_METRONOME) {
        if(!numbers(text,v,(const int[]){300,6,1},3) || v[0]<30 || (v[1]!=3 && v[1]!=4 && v[1]!=6)) return false;
        s->metro.bpm=v[0];s->metro.beats_per_bar=v[1];s->metro.muted=v[2];
    } else if(kind==TOOL_RANDOM) {
        static const int last[15]={RANDOM_KINDS-1,RANDOM_LIMIT,RANDOM_LIMIT,RANDOM_LIMIT,2,6,6,1,COUNTER_LIMIT,COUNTER_LIMIT,4,
                                   RANDOM_LIMIT,RANDOM_LIMIT,RANDOM_LIMIT,RANDOM_LIMIT};
        if(!numbers(text,v,last,15) || v[1]>v[2] || !v[4] || !v[5] || !v[6]) return false;
        s->random=(RandomState){.seed=s->random.seed,.kind=v[0],.lo=v[1],.hi=v[2],.result=v[3],.dice=v[4],.face={v[5],v[6]},.heads=v[7],
                                .heads_count=v[8],.tails_count=v[9],.before_count=v[10],.before={v[11],v[12],v[13],v[14]}};
    } else if(kind==TOOL_BINARY) {
        if(!numbers(text,v,(const int[]){16,0xffff,0xffff,BIN_DIV,1,1},6) || (v[0]!=2 && v[0]!=10 && v[0]!=16) ||
           (v[3] && (v[3]<BIN_AND || (v[3]>BIN_XOR && v[3]<BIN_ADD)))) return false;
        s->binary=(BinaryState){.base=v[0],.value=(unsigned)v[1],.held=(unsigned)v[2],.op=v[3],.operand=v[4],.fresh=v[5]};
    } else return false;
    return true;
}
void extra_action(ExtraTools *s,ToolKind kind,int code,int64_t now,const struct tm *today) {
    extra_tick(s,now);
    (void)today;
    switch(kind) {
    case TOOL_POMODORO: pomodoro_action(&s->pomo,code,now);break;
    case TOOL_METRONOME: metronome_action(&s->metro,code,now);break;
    case TOOL_COUNTDOWN: countdown_action(&s->countdown,code,now);break;
    case TOOL_CONVERTER: converter_key(&s->converter,code);break;
    case TOOL_RANDOM: random_action(&s->random,code);break;
    case TOOL_DATE: if(code==0) s->date=(DateState){0}; break;
    case TOOL_ENGINEERING: if(code>=10 && code<10+ENG_MODES) s->engineering.mode=code-10; break;
    case TOOL_BINARY: binary_action(&s->binary,code);break;
    case TOOL_COUNTER: {
        EventCounterState *e=&s->counter;
        if(code==0 && e->values[e->selected]<COUNTER_LIMIT)e->values[e->selected]++;
        if(code==1 && e->values[e->selected]>0)e->values[e->selected]--;
        if(code==2)e->values[e->selected]=0;
        if(code>=10 && code<14)e->selected=code-10;
        if(code>=0 && code<=2)e->unsaved=true;
        break;
    }
    default:break;
    }
}
bool extra_save(ExtraTools *s) {
    EventCounterState *e=&s->counter;
    bool failed=e->save_error;
    if(!e->unsaved) return false;
    e->unsaved=false;
    /* Retry a transient write failure without counting the press twice. */
    e->save_error=!counter_save(e) && !counter_save(e);
    return e->save_error!=failed;
}
int extra_button_count(ToolKind kind) {
    switch(kind) {
    case TOOL_METRONOME:return 8;
    case TOOL_COUNTDOWN:return 6;
    default:return 0;
    }
}
const char *extra_button_label(const ExtraTools *s,ToolKind kind,int code) {
    static const char *const metro[]={"Start","-1","+1","-10","+10","Beats","Tap","Mute"};
    static const char *const count[]={"Start","Reset","-1 min","+1 min","-10 sec","+10 sec"};
    if(code<0||code>=extra_button_count(kind))return "";
    if(kind==TOOL_METRONOME && code==7)return s->metro.muted?"Unmute":"Mute";
    if(kind==TOOL_METRONOME && code==0)return s->metro.running?"Stop":"Start";
    if(kind==TOOL_COUNTDOWN && code==0)return s->countdown.running?"Pause":"Start";
    switch(kind) {
    case TOOL_METRONOME:return metro[code];
    case TOOL_COUNTDOWN:return count[code];
    default:return "";
    }
}
void extra_display(const ExtraTools *s,ToolKind kind,int64_t now,
                   const struct tm *today,char *a,size_t na,char *b,size_t nb,char *c,size_t nc) {
    (void)today;
    if(na)a[0]=0;
    if(nb)b[0]=0;
    if(nc)c[0]=0;
    switch(kind) {
    case TOOL_METRONOME: {
        const MetronomeState *m=&s->metro;
        int beat=1;
        int64_t index=metro_beat_index(m,now);
        if(index>=0 && m->beats_per_bar>0)
            beat=(int)(index%m->beats_per_bar)+1;
        snprintf(a,na,"%d/%d%s",beat,m->beats_per_bar,m->muted?"   Muted":"");
        snprintf(b,nb,"%s",m->running?"VISUAL BEAT ACTIVE":"Stopped");
        break;
    }
    case TOOL_COUNTDOWN: {
        const CountdownState *t=&s->countdown;
        duration(a,na,t->running?left_ms(t->due_ms,now):t->remaining_ms);
        snprintf(b,nb,"%s",t->running?"Countdown running":
                 t->remaining_ms==0?"Time elapsed":"Paused / ready");
        snprintf(c,nc,"Keeps time while Utilities stays open");
        break;
    }
    default:break;
    }
}
