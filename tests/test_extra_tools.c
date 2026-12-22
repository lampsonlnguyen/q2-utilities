/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include "../src/extra_tools.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void show(ExtraTools *s,ToolKind kind,int64_t now,const struct tm *today,
                 char *a,char *b,char *c) {
    extra_display(s,kind,now,today,a,96,b,96,c,96);
}
static void press(ExtraTools *s,ToolKind kind,int code,int times,int64_t now) {
    while(times--) extra_action(s,kind,code,now,NULL);
}

/* Turns the From (2) or To (3) button until it shows the unit. */
static void pick(ExtraTools *s,int button,const char *unit) {
    for(int i=0;i<20 && strcmp(converter_unit(&s->converter,button==3),unit);++i)
        press(s,TOOL_CONVERTER,button,1,0);
    assert(!strcmp(converter_unit(&s->converter,button==3),unit));
}
static void test_units(void) {
    /* Known facts, not the factors in the code: every unit appears in at least one. */
    static const struct { const char *category,*value,*from; double result; const char *to; } facts[]={
        {"Length","1","km",1000,"m"},{"Length","1","mi",5280,"ft"},{"Length","1","ft",12,"in"},{"Length","1","yd",3,"ft"},
        {"Length","1","in",2.54,"cm"},{"Length","1","cm",10,"mm"},{"Length","1","m",100,"cm"},{"Length","1","nmi",1.852,"km"},
        {"Mass","1","kg",1000,"g"},{"Mass","1","g",1000,"mg"},{"Mass","1","lb",16,"oz"},{"Mass","1","lb",453.59237,"g"},
        {"Mass","1","st",14,"lb"},{"Mass","1","t",1000,"kg"},
        {"Temperature","0","C",32,"F"},{"Temperature","100","C",212,"F"},{"Temperature","-40","F",-40,"C"},{"Temperature","0","C",273.15,"K"},
        {"Temperature","-459.67","F",0,"K"},{"Temperature","0","K",-273.15,"C"},{"Temperature","98.6","F",37,"C"},
        {"Speed","36","km/h",10,"m/s"},{"Speed","1","mph",1.609344,"km/h"},{"Speed","1","knot",1.852,"km/h"},
        {"Area","1","m2",10000,"cm2"},{"Area","1","ft2",144,"in2"},{"Area","1","acre",43560,"ft2"},{"Area","1","mi2",640,"acre"},
        {"Area","1","km2",100,"ha"},{"Area","1","ha",10000,"m2"},{"Area","1","in2",6.4516,"cm2"},
        {"Volume","1","L",1000,"mL"},{"Volume","1","US gal",16,"US cup"},{"Volume","1","US gal",231*2.54*2.54*2.54/1000,"L"},
        {"Volume","1","US cup",8,"US fl oz"},{"Volume","1","US fl oz",2,"US tbsp"},{"Volume","1","US tbsp",3,"US tsp"},
        {"Volume","1","Imp gal",160,"Imp fl oz"},{"Volume","1","Imp gal",4.54609,"L"},
        {"Time","1","week",7,"day"},{"Time","1","day",24,"h"},{"Time","1","h",60,"min"},{"Time","1","min",60,"s"},{"Time","1","s",1000,"ms"},
        {"Data","1","kB",1000,"B"},{"Data","1","MB",1000,"kB"},{"Data","1","GB",1000,"MB"},{"Data","1","TB",1000,"GB"},
        {"Data","1","KiB",1024,"B"},{"Data","1","MiB",1024,"KiB"},{"Data","1","GiB",1024,"MiB"},{"Data","1","TiB",1024,"GiB"},
        {"Pressure","1","kPa",1000,"Pa"},{"Pressure","1","bar",100,"kPa"},{"Pressure","1","atm",101.325,"kPa"},
        {"Pressure","1","mmHg",133.322387415,"Pa"},{"Pressure","1","psi",6894.757293168,"Pa"},
        {"Energy","1","kJ",1000,"J"},{"Energy","1","kcal",4184,"J"},{"Energy","1","Wh",3600,"J"},{"Energy","1","kWh",1000,"Wh"},
        {"Power","1","kW",1000,"W"},{"Power","1","hp",745.699871582,"W"},
    };
    ExtraTools s;
    extra_init(&s,NULL);
    char seen[11][20][12]={{{0}}};
    for(size_t i=0;i<sizeof facts/sizeof facts[0];++i) {
        for(int k=0;k<11 && strcmp(converter_category(&s.converter),facts[i].category);++k) {
            press(&s,TOOL_CONVERTER,0,1,0);
            assert(s.converter.from==0 && s.converter.to==1);
        }
        assert(!strcmp(converter_category(&s.converter),facts[i].category));
        pick(&s,2,facts[i].from);
        pick(&s,3,facts[i].to);
        strcpy(seen[s.converter.kind][s.converter.from],facts[i].from);
        strcpy(seen[s.converter.kind][s.converter.to],facts[i].to);
        strcpy(s.converter.entry,facts[i].value);
        double there,back,want=facts[i].result,allow=(want<0?-want:want)*1e-9+1e-9;
        assert(converter_result(&s.converter,&there) && there>want-allow && there<want+allow);
        press(&s,TOOL_CONVERTER,1,1,0); /* swap, and convert the answer back */
        assert(!strcmp(converter_unit(&s.converter,true),facts[i].from));
        snprintf(s.converter.entry,sizeof s.converter.entry,"%.15g",there);
        double start=strtod(facts[i].value,NULL);
        assert(converter_result(&s.converter,&back) && back>start-1e-9 && back<start+1e-9);
    }
    /* No unit is missing above: going round each list meets only units that were used. */
    for(int k=0;k<11;++k) {
        int first=s.converter.from=0,count=0;
        do {
            assert(!strcmp(seen[s.converter.kind][s.converter.from],converter_unit(&s.converter,false)));
            press(&s,TOOL_CONVERTER,2,1,0);
        } while(s.converter.from!=first && ++count<20);
        assert(count<20);
        press(&s,TOOL_CONVERTER,0,1,0);
    }
    /* Nothing is colder than absolute zero. */
    static const struct { const char *unit,*coldest,*impossible; } cold[]={{"C","-273.15","-273.16"},{"F","-459.67","-459.68"},{"K","0","-0.01"}};
    while(strcmp(converter_category(&s.converter),"Temperature")) press(&s,TOOL_CONVERTER,0,1,0);
    char a[96],b[96],c[96];
    for(int i=0;i<3;++i) {
        double kelvin;
        pick(&s,2,cold[i].unit);
        pick(&s,3,"K");
        strcpy(s.converter.entry,cold[i].coldest);
        assert(converter_result(&s.converter,&kelvin) && kelvin>-1e-9 && kelvin<1e-9);
        strcpy(s.converter.entry,cold[i].impossible);
        assert(!converter_result(&s.converter,&kelvin));
        show(&s,TOOL_CONVERTER,0,NULL,a,b,c);
        assert(!strcmp(b,"Invalid temperature") && !strcmp(c,"Temperature"));
    }
    strcpy(s.converter.entry,"");
    assert(!converter_result(&s.converter,&(double){0}));
    strcpy(s.converter.entry,"1x");
    assert(!converter_result(&s.converter,&(double){0}));
}

/* 0-9 and . are digits, n changes the sign, c clears, d deletes. */
static const char *keys(ExtraTools *s,const char *typed) {
    for(;*typed;++typed)
        press(s,TOOL_CONVERTER,*typed=='.'?14:*typed=='n'?15:*typed=='c'?16:*typed=='d'?17:4+*typed-'0',1,0);
    return s->converter.entry;
}
static void test_keypad(void) {
    static const struct { const char *typed,*entry; } cases[]={
        {"c","0"},{"c0","0"},{"c00","0"},{"c007","7"},{"c1234567890","1234567890"},{"c.5","0.5"},{"c1.2.3","1.23"},{"c0.0","0.0"},
        {"cn","-0"},{"cn5","-5"},{"c5n","-5"},{"c5nn","5"},{"c5n6","-56"},{"cn.5","-0.5"},
        {"c12d","1"},{"c1d","0"},{"cd","0"},{"c1dd","0"},{"c5nd","0"},{"c12nd","-1"},{"c1.d5","15"},{"cnd","0"},
        {"c123456789012345","123456789012345"},{"c1234567890123456","123456789012345"},{"c123456789012345n","-123456789012345"},
        {"c123456789012345n6","-123456789012345"},{"c12345678901234.","12345678901234."},{"c123456789012345.","123456789012345"},
    };
    ExtraTools s;
    extra_init(&s,NULL);
    assert(!strcmp(s.converter.entry,"10"));
    assert(!strcmp(keys(&s,"7"),"7")); /* the first digit replaces the example */
    assert(!strcmp(keys(&s,"8"),"78"));
    for(size_t i=0;i<sizeof cases/sizeof cases[0];++i) assert(!strcmp(keys(&s,cases[i].typed),cases[i].entry));
}

static void test_every_date(void) {
    /* The C library's calendar for every day within reach, from three starting days; then whole months. */
    static const struct tm starts[]={{.tm_year=100,.tm_mon=0,.tm_mday=1},{.tm_year=100,.tm_mon=1,.tm_mday=29},{.tm_year=126,.tm_mon=11,.tm_mday=31}};
    ExtraTools s;
    extra_init(&s,NULL);
    int y,m,d,w;
    for(int i=0;i<3;++i) {
        struct tm noon=starts[i];
        noon.tm_hour=12;
        const time_t start=timegm(&noon);
        for(int away=-9999;away<=9999;++away) {
            time_t then=start+(time_t)away*86400;
            struct tm day;
            assert(gmtime_r(&then,&day));
            s.date.days=away%7; s.date.weeks=away/7;
            assert(date_result(&s.date,&starts[i],&y,&m,&d,&w)==away);
            assert(y==day.tm_year+1900 && m==day.tm_mon+1 && d==day.tm_mday && w==day.tm_wday);
        }
    }
    static const struct { int y,m,d,months,days,ty,tm,td; } moves[]={
        {2026,1,31,1,0,2026,2,28},{2024,1,31,1,0,2024,2,29},{2024,2,29,12,0,2025,2,28},{2024,2,29,48,0,2028,2,29},{2026,3,31,-1,0,2026,2,28},
        {2026,12,22,1,10,2027,2,1},{2026,12,31,2,1,2027,3,1},{2026,1,15,-1,0,2025,12,15},{2026,6,30,1200,0,2126,6,30},{2026,6,30,-1200,0,1926,6,30}};
    for(size_t i=0;i<sizeof moves/sizeof moves[0];++i) {
        struct tm from={.tm_year=moves[i].y-1900,.tm_mon=moves[i].m-1,.tm_mday=moves[i].d};
        date_result(&(DateState){moves[i].months,0,moves[i].days},&from,&y,&m,&d,&w);
        assert(y==moves[i].ty && m==moves[i].tm && d==moves[i].td);
    }
    static const int limit[]={1200,999,9999};
    s.date=(DateState){0};
    for(int card=0;card<3;++card) {
        int *value=card==0?&s.date.months:card==1?&s.date.weeks:&s.date.days;
        extra_adjust(&s,TOOL_DATE,card,3); assert(*value==3);
        extra_adjust(&s,TOOL_DATE,card,-1000000); assert(*value==-limit[card]);
        extra_adjust(&s,TOOL_DATE,card,1000000); assert(*value==limit[card]);
    }
    date_result(&s.date,&starts[2],&y,&m,&d,&w); assert(y==2173 && m>=1 && m<=12);
    press(&s,TOOL_DATE,0,1,0);
    assert(!s.date.months && !s.date.weeks && !s.date.days);
}

static void test_timers(void) {
    enum { MINUTE=60000 };
    char a[96],b[96],c[96];
    ExtraTools s;
    extra_init(&s,NULL);
    /* Focus: pausing keeps the time left, and a long sleep neither loops for long nor leaves it in the past. */
    press(&s,TOOL_POMODORO,0,1,1000);
    press(&s,TOOL_POMODORO,0,1,1000+90500);
    assert(s.pomo.remaining_ms==25*MINUTE-90500);
    press(&s,TOOL_POMODORO,0,1,5000000);
    assert(s.pomo.running && s.pomo.due_ms==5000000+25*MINUTE-90500);
    press(&s,TOOL_POMODORO,1,1,5000000);
    assert(!s.pomo.running && s.pomo.remaining_ms==25*MINUTE);
    press(&s,TOOL_POMODORO,0,1,0);
    extra_tick(&s,25*MINUTE-1);
    assert(s.pomo.phase==0 && s.pomo.sessions==0);
    extra_tick(&s,(25+5+25)*MINUTE); /* slept through a focus, a rest and a focus */
    assert(s.pomo.phase==1 && s.pomo.sessions==2 && s.pomo.due_ms==(25+5+25+5)*MINUTE);
    extra_tick(&s,1000LL*MINUTE);
    assert(s.pomo.running && s.pomo.sessions==6 && s.pomo.due_ms==(1000+5)*MINUTE);
    extra_init(&s,NULL);
    extra_adjust(&s,TOOL_POMODORO,0,-200);
    assert(s.pomo.work_minutes==1 && s.pomo.remaining_ms==MINUTE);
    extra_adjust(&s,TOOL_POMODORO,0,200);
    assert(s.pomo.work_minutes==99 && s.pomo.remaining_ms==99*MINUTE);
    extra_adjust(&s,TOOL_POMODORO,1,-200);
    assert(s.pomo.break_minutes==1 && s.pomo.remaining_ms==99*MINUTE); /* not the phase shown */
    press(&s,TOOL_POMODORO,2,1,0);
    assert(s.pomo.phase==1 && s.pomo.remaining_ms==MINUTE);
    extra_adjust(&s,TOOL_POMODORO,1,200);
    assert(s.pomo.break_minutes==60 && s.pomo.remaining_ms==60*MINUTE);
    /* One under way, or paused halfway, keeps its length. */
    press(&s,TOOL_POMODORO,0,1,1000);
    extra_adjust(&s,TOOL_POMODORO,1,-10);
    assert(s.pomo.running && s.pomo.due_ms==1000+60*MINUTE && s.pomo.break_minutes==50);
    press(&s,TOOL_POMODORO,0,1,1000+MINUTE);
    extra_adjust(&s,TOOL_POMODORO,1,-10);
    assert(!s.pomo.running && s.pomo.remaining_ms==59*MINUTE && s.pomo.break_minutes==40);
    press(&s,TOOL_POMODORO,1,1,0);
    assert(s.pomo.remaining_ms==40*MINUTE);
    /* What a file keeps comes back the same, moves on by the time gone by, and nothing else is believed. */
    char kept[128];
    ExtraTools t;
    press(&s,TOOL_POMODORO,2,1,0);
    press(&s,TOOL_POMODORO,0,1,5000);
    pomodoro_write(&s.pomo,kept,sizeof kept);
    extra_init(&t,NULL);
    assert(pomodoro_read(&t.pomo,kept,5000+10*MINUTE) && t.pomo.due_ms==s.pomo.due_ms && t.pomo.running && t.pomo.work_minutes==99 &&
           t.pomo.break_minutes==40 && t.pomo.sessions==s.pomo.sessions && !t.pomo.phase);
    assert(pomodoro_read(&t.pomo,kept,5000+100*MINUTE));
    extra_tick(&t,5000+100*MINUTE);
    assert(t.pomo.phase==1 && t.pomo.sessions==s.pomo.sessions+1 && t.pomo.due_ms==5000+139*MINUTE);
    assert(pomodoro_read(&t.pomo,kept,5000+160*MINUTE) && !t.pomo.running && !t.pomo.phase && t.pomo.remaining_ms==99*MINUTE);
    static const char *const broken[]={"","x","1 2 3","0 0 0 5 0 0 0","0 0 100 5 0 0 0","0 0 25 61 0 0 0","0 0 25 5 -1 0 0","0 0 25 5 0 2 0",
        "0 0 25 5 0 0 2","0 -1 25 5 0 0 0","0 5940001 25 5 0 0 0","-1 0 25 5 0 0 1","9999999999 0 25 5 0 0 1"};
    extra_init(&t,NULL);
    for(size_t i=0;i<sizeof broken/sizeof broken[0];++i) assert(!pomodoro_read(&t.pomo,broken[i],0) && t.pomo.remaining_ms==25*MINUTE);

    /* Countdown: 1 second to 23:59, and no change while it runs. */
    press(&s,TOOL_COUNTDOWN,4,1,0);
    assert(s.countdown.remaining_ms==5*MINUTE-10000);
    press(&s,TOOL_COUNTDOWN,5,2,0);
    assert(s.countdown.remaining_ms==5*MINUTE+10000);
    press(&s,TOOL_COUNTDOWN,2,10,0);
    assert(s.countdown.remaining_ms==1000);
    press(&s,TOOL_COUNTDOWN,3,2000,0);
    show(&s,TOOL_COUNTDOWN,0,NULL,a,b,c);
    assert(!strcmp(a,"23:59:00") && !strcmp(b,"Paused / ready"));
    press(&s,TOOL_COUNTDOWN,0,1,1000);
    for(int code=2;code<=5;++code) press(&s,TOOL_COUNTDOWN,code,1,1000);
    show(&s,TOOL_COUNTDOWN,1001,NULL,a,b,c);
    assert(!strcmp(a,"23:59:00") && !strcmp(b,"Countdown running")); /* part of a second counts as one */
    show(&s,TOOL_COUNTDOWN,2000,NULL,a,b,c);
    assert(!strcmp(a,"23:58:59"));
    press(&s,TOOL_COUNTDOWN,0,1,61000);
    assert(!s.countdown.running && s.countdown.remaining_ms==(23*60+58)*(int64_t)MINUTE);
    press(&s,TOOL_COUNTDOWN,0,1,0);
    extra_tick(&s,INT64_C(1)<<40);
    show(&s,TOOL_COUNTDOWN,INT64_C(1)<<40,NULL,a,b,c);
    assert(!strcmp(a,"00:00:00") && !strcmp(b,"Time elapsed"));
    press(&s,TOOL_COUNTDOWN,0,1,0);
    assert(!s.countdown.running); /* nothing left to start */
}

static void test_metronome(void) {
    char a[96],b[96],c[96];
    ExtraTools s;
    extra_init(&s,NULL);
    MetronomeState *m=&s.metro;
    press(&s,TOOL_METRONOME,3,1,0); assert(m->bpm==110);
    press(&s,TOOL_METRONOME,4,2,0); assert(m->bpm==130);
    press(&s,TOOL_METRONOME,1,1,0); assert(m->bpm==129);
    press(&s,TOOL_METRONOME,3,40,0); assert(m->bpm==30);
    press(&s,TOOL_METRONOME,4,40,0); assert(m->bpm==300);
    static const int beats[]={6,3,4};
    for(int i=0;i<3;++i) { press(&s,TOOL_METRONOME,5,1,0); assert(m->beats_per_bar==beats[i]); }
    /* Taps closer than 0.2 s or further apart than 2 s are not a tempo. */
    static const struct { int gap,bpm; } taps[]={{199,120},{200,300},{500,120},{1000,60},{2000,30},{2001,120}};
    for(size_t i=0;i<sizeof taps/sizeof taps[0];++i) {
        m->last_tap_ms=0; m->bpm=120;
        press(&s,TOOL_METRONOME,6,1,1000);
        assert(m->bpm==120);
        press(&s,TOOL_METRONOME,6,1,1000+taps[i].gap);
        assert(m->bpm==taps[i].bpm);
    }
    m->bpm=0;
    extra_enter(&s,TOOL_METRONOME,0); assert(m->bpm==120);
    m->bpm=90;
    extra_enter(&s,TOOL_METRONOME,0); assert(m->bpm==90);

    m->running=false; assert(metro_beat_index(m,5000)==-1);
    m->running=true; m->start_ms=1000;
    assert(metro_beat_index(m,999)==-1 && metro_beat_index(m,1000)==0);
    m->bpm=29; assert(metro_beat_index(m,5000)==-1);
    m->bpm=301; assert(metro_beat_index(m,5000)==-1);
    m->bpm=300; m->start_ms=0;
    assert(metro_beat_index(m,INT64_C(3650)*86400000)==INT64_C(3650)*1440*300); /* ten years */
    m->bpm=77;
    for(int64_t beat=0;beat<500;++beat) { /* the first millisecond of a beat, and the one before */
        int64_t at=(beat*60000+76)/77;
        assert(metro_beat_index(m,at)==beat && (!beat || metro_beat_index(m,at-1)==beat-1));
    }
    m->bpm=60; m->beats_per_bar=3;
    static const char *const shown[]={"60 BPM   1/3","60 BPM   2/3","60 BPM   3/3","60 BPM   1/3"};
    for(int i=0;i<4;++i) { show(&s,TOOL_METRONOME,i*1000,NULL,a,b,c); assert(!strcmp(a,shown[i])); }

    /* Known sines, at any point of the swing and after hours of it. */
    static const struct { int ms; double part; } swing[]={{0,0},{50,.587785},{83,.863923},{125,1},{200,.587785},{250,0},{300,-.587785},{375,-1},{450,-.587785},{500,0}};
    for(size_t i=0;i<sizeof swing/sizeof swing[0];++i)
        for(int64_t beat=0;beat<=20000;beat+=10000) {
            double off=metro_pendulum_angle_deg(120,beat*500+swing[i].ms)-24*swing[i].part;
            assert(off>-.05 && off<.05);
        }
    assert(metro_pendulum_angle_deg(-1,100)==0 && metro_pendulum_angle_deg(120,-1)==0);
    double sx,cy;
    metro_rod_dir(-30,&sx,&cy);
    assert(sx>-.501 && sx<-.499 && cy>.865 && cy<.867);
    metro_rod_dir(150,&sx,&cy);
    assert(sx>.499 && sx<.501 && cy>-.867 && cy<-.865);
    metro_rod_dir(-150,&sx,&cy);
    assert(sx>-.501 && sx<-.499 && cy>-.867 && cy<-.865);
    static const int marks[][2]={{60,100},{80,88},{100,78},{120,65},{140,56},{160,48},{180,44}};
    for(int i=0;i<7;++i) assert(metro_weight_dist(marks[i][0])==marks[i][1]);
    /* The accent is louder, and both clicks swing both ways and fade out. */
    int16_t click[2][METRO_CLICK_FRAMES*2];
    for(int accent=0;accent<2;++accent) {
        int top[2]={0},bottom=0,loudest=accent?12000:8000;
        metro_click_pcm(click[accent],accent);
        for(int i=0;i<METRO_CLICK_FRAMES;++i) {
            int level=click[accent][2*i],half=i>=METRO_CLICK_FRAMES/2;
            if(level>top[half]) top[half]=level;
            if(level<bottom) bottom=level;
        }
        assert(top[0]>loudest*9/10 && top[0]<=loudest && bottom<-loudest*9/10 && bottom>=-loudest);
        assert(top[1]>loudest*4/10 && top[1]<=loudest/2);
    }
    /* Down the rod without a jump, and no further than its ends. */
    assert(metro_weight_dist(30)==115 && metro_weight_dist(300)==40);
    assert(metro_weight_dist(50)==107.5 && metro_weight_dist(194)==42);
    for(int bpm=40;bpm<208;++bpm) {
        double down=metro_weight_dist(bpm)-metro_weight_dist(bpm+1);
        assert(down>0 && down<1);
    }
}

static void test_random(void) {
    ExtraTools s;
    extra_init(&s,NULL);
    RandomState *r=&s.random;
    assert(r->seed && r->lo==1 && r->hi==100 && r->result>=1 && r->result<=100 && !r->before_count && r->dice==2);
    r->seed=1;
    static const int ranges[][2]={{1,100},{0,3},{7,7},{0,9999}};
    for(int i=0;i<4;++i) {
        r->lo=ranges[i][0]; r->hi=ranges[i][1];
        int low=r->hi,high=r->lo;
        for(int n=0;n<200000;++n) {
            int old=r->result,older=r->before[0];
            press(&s,TOOL_RANDOM,0,1,0);
            assert(r->result>=r->lo && r->result<=r->hi && r->before[0]==old && (n<1 || r->before[1]==older));
            if(r->result<low) low=r->result;
            if(r->result>high) high=r->result;
        }
        assert(low==r->lo && high==r->hi && r->before_count==4); /* both ends can come up */
    }
    extra_adjust(&s,TOOL_RANDOM,0,-20000); assert(r->lo==0);
    extra_adjust(&s,TOOL_RANDOM,1,20000); assert(r->hi==RANDOM_LIMIT);
    r->lo=1; r->hi=3;
    extra_adjust(&s,TOOL_RANDOM,0,9); assert(r->lo==3); /* never above the other end */
    extra_adjust(&s,TOOL_RANDOM,1,-1); assert(r->hi==3);
    int number=r->result;
    press(&s,TOOL_RANDOM,10+RANDOM_DICE,1,0); assert(r->kind==RANDOM_DICE);
    int faces[2][7]={{0}},pairs[7][7]={{0}};
    for(int n=0;n<36000;++n) {
        press(&s,TOOL_RANDOM,0,1,0);
        for(int i=0;i<2;++i) { assert(r->face[i]>=1 && r->face[i]<=6); ++faces[i][r->face[i]]; }
        ++pairs[r->face[0]][r->face[1]];
    }
    for(int i=1;i<=6;++i) {
        assert(faces[0][i]>5600 && faces[0][i]<6400 && faces[1][i]>5600 && faces[1][i]<6400);
        for(int j=1;j<=6;++j) assert(pairs[i][j]>800 && pairs[i][j]<1200); /* neither die follows the other */
    }
    press(&s,TOOL_RANDOM,1,1,0); assert(r->dice==1);
    press(&s,TOOL_RANDOM,1,1,0); assert(r->dice==2);
    press(&s,TOOL_RANDOM,10+RANDOM_COIN,1,0); assert(r->kind==RANDOM_COIN && !r->heads_count && !r->tails_count);
    press(&s,TOOL_RANDOM,0,10000,0);
    assert(r->heads_count+r->tails_count==10000 && r->heads_count>4800 && r->tails_count>4800);
    assert(r->result==number); /* the number is as it was */
    press(&s,TOOL_RANDOM,13,1,0); assert(r->kind==RANDOM_COIN);
    r->seed=0; press(&s,TOOL_RANDOM,0,1,0); assert(r->seed!=0); /* zero would stay zero */
}

static bool near(double a,double b) { return a>b*.999999 && a<b*1.000001; }
static void test_engineering(void) {
    ExtraTools s;
    extra_init(&s,NULL);
    EngineeringState *e=&s.engineering;
    static const struct { int fields; double start[3],low[3],high[3]; } modes[]={
        {2,{100,.02},{1,1e-4},{1e7,10}},{3,{5,4700,10000},{.1,1,1},{1000,1e7,1e7}},{2,{3000,200},{10,.1},{1e5,1e4}}};
    for(int mode=0;mode<3;++mode) {
        press(&s,TOOL_ENGINEERING,10+mode,1,0);
        assert(e->mode==mode && engineering_fields(e)==modes[mode].fields);
        for(int field=0;field<modes[mode].fields;++field) {
            assert(near(engineering_value(e,field),modes[mode].start[field]));
            extra_adjust(&s,TOOL_ENGINEERING,field,-10000);
            double last=engineering_value(e,field);
            assert(near(last,modes[mode].low[field])); /* never zero: some are divided by */
            for(int n=0;n<10000;++n) {
                int at=e->at[mode][field];
                extra_adjust(&s,TOOL_ENGINEERING,field,1);
                double value=engineering_value(e,field);
                if(e->at[mode][field]==at) break;
                assert(value>last && value<last*1.21); /* every step up, none a jump */
                last=value;
            }
            assert(near(last,modes[mode].high[field]));
        }
    }
    press(&s,TOOL_ENGINEERING,13,1,0); assert(e->mode==2);
}

/* 0-9 A-F digits; & | ^ ~ < > + - * / and =; c clears, d deletes, b changes the base. */
static unsigned binary(ExtraTools *s,const char *typed) {
    static const char ops[]="&|^~<>+-*/cdb=";
    for(;*typed;++typed) {
        const char *op=strchr(ops,*typed);
        press(s,TOOL_BINARY,op?BIN_AND+(int)(op-ops):*typed>='A'?*typed-'A'+10:*typed-'0',1,0);
    }
    return s->binary.value;
}
static void test_binary(void) {
    static const struct { int base; const char *typed; unsigned value; } sums[]={
        {2,"1010&110=",2},{2,"1010|110=",14},{2,"1010^110=",12},{2,"~",0xffff},{2,"101~",0xfffa},{2,"101<",10},{2,"101>",2},{2,"1111+1=",16},
        {2,"12345",1},{2,"11111111111111111",0xffff},{2,"101d",2},{2,"d",0},
        {10,"65535",65535},{10,"65536",6553},{10,"99999",9999},{10,"65535+1=",0},{10,"0-1=",65535},{10,"300*300=",90000&0xffff},{10,"100/7=",14},
        {10,"2+3*4=",20},{10,"2+-3=",0xffff},{10,"7+=",7},{10,"7+3==",10},{10,"7+3=5",5},{10,"7+3=+1=",11},{10,"5~&255=",250},{10,"5<6",6},{10,"1A2",12},
        {16,"FFFF",0xffff},{16,"FFFFF",0xffff},{16,"FF00&F0F0=",0xf000},{16,"2A6D^FFFF=",0xd592},{16,"2A6Dd",0x2a6},
    };
    ExtraTools s;
    for(size_t i=0;i<sizeof sums/sizeof sums[0];++i) {
        extra_init(&s,NULL);
        while(s.binary.base!=sums[i].base) binary(&s,"b");
        assert(binary(&s,sums[i].typed)==sums[i].value && !s.binary.error);
    }
    extra_init(&s,NULL);
    assert(binary(&s,"1010bb")==10 && s.binary.base==16 && binary(&s,"F")==15); /* the number stays, and typing starts another */
    assert(binary(&s,"b")==15 && s.binary.base==2);
    binary(&s,"1/0="); assert(s.binary.error && !s.binary.op);
    binary(&s,"+"); assert(!s.binary.error && !s.binary.op && !s.binary.value);
    binary(&s,"1/0+"); assert(s.binary.error && binary(&s,"1")==1 && !s.binary.error);
    binary(&s,"1+c"); assert(!s.binary.op && !s.binary.value && s.binary.base==2);
    uint32_t seed=1;
    for(int i=0;i<500000;++i) { /* any keys: 16 bits, and always a digit of the base */
        seed=seed*1664525+1013904223;
        press(&s,TOOL_BINARY,(int)(seed>>9)%(BIN_EQUALS+2),1,0);
        assert(s.binary.value<=0xffff && s.binary.held<=0xffff && (s.binary.base==2||s.binary.base==10||s.binary.base==16));
    }
}

static void test_counters(void) {
    char dir[]="/tmp/q2-extra-counters-XXXXXX",tasks[320],path[320];
    assert(mkdtemp(dir));
    snprintf(tasks,sizeof tasks,"%s/tasks.tsv",dir);
    snprintf(path,sizeof path,"%s/counters.tsv",dir);
    ExtraTools s;
    /* A damaged file counts as none: no part of it is used. */
    static const struct { const char *text; int ok; } files[]={
        {"1\n2\n3\n4\n",1},{"1 2 3 4",1},{"1\r\n2\r\n3\r\n4\r\n \t",1},{"0\n0\n0\n9999999\n",1},
        {"",0},{"1\n2\n3\n",0},{"1\n2\n3\n4\n5\n",0},{"1\n2\n3\n4x",0},{"1\n2\n3\n-4\n",0},{"1\n2\n3\n10000000\n",0},{"a\n2\n3\n4\n",0}};
    for(size_t i=0;i<sizeof files/sizeof files[0];++i) {
        FILE *f=fopen(path,"wb");
        assert(f && fputs(files[i].text,f)>=0 && fclose(f)==0);
        extra_init(&s,tasks);
        int want[4]={0};
        if(files[i].ok) assert(sscanf(files[i].text,"%d%d%d%d",&want[0],&want[1],&want[2],&want[3])==4);
        assert(!memcmp(s.counter.values,want,sizeof want));
    }
    extra_init(&s,tasks);
    press(&s,TOOL_COUNTER,1,1,0); assert(s.counter.values[0]==0); /* not below zero */
    press(&s,TOOL_COUNTER,13,1,0); assert(s.counter.selected==3);
    s.counter.values[3]=9999998;
    press(&s,TOOL_COUNTER,0,3,0); assert(s.counter.values[3]==9999999); /* the largest it reads back */
    extra_init(&s,tasks); assert(s.counter.values[3]==9999999);
    press(&s,TOOL_COUNTER,14,1,0); assert(s.counter.selected==0); /* there is no fifth */
    press(&s,TOOL_COUNTER,11,1,0); assert(s.counter.selected==1);
    press(&s,TOOL_COUNTER,0,3,0);
    press(&s,TOOL_COUNTER,1,1,0); assert(s.counter.values[1]==2);
    press(&s,TOOL_COUNTER,12,1,0);
    press(&s,TOOL_COUNTER,0,1,0);
    assert(!s.counter.save_error);
    extra_init(&s,tasks);
    static const int saved[4]={0,2,1,9999999};
    assert(!memcmp(s.counter.values,saved,sizeof saved)); /* every change was saved, the lowered one too */
    assert(unlink(path)==0 && rmdir(dir)==0);
    /* Without its folder, and without a folder at all, it counts and says that it could not save. */
    static const char *const nowhere[]={NULL,"","tasks.tsv"};
    for(int i=0;i<4;++i) {
        if(i<3) extra_init(&s,nowhere[i]);
        else { extra_init(&s,tasks); assert(s.counter.path[0]); }
        press(&s,TOOL_COUNTER,0,1,0);
        assert(s.counter.values[0]==1 && s.counter.save_error);
    }
    /* The longest folder that fits, and one letter more. */
    char deep[400];
    for(int length=305;length<=306;++length) {
        memset(deep,'d',sizeof deep);
        deep[0]='/';
        strcpy(deep+length,"/tasks.tsv");
        extra_init(&s,deep);
        assert(strlen(s.counter.path)<sizeof s.counter.path);
        assert((s.counter.path[0]!=0)==(length+14<320));
    }
}

static void test_labels(void) {
    static const int buttons[TOOL_COUNT]={[TOOL_METRONOME]=8,[TOOL_CONVERTER]=18,[TOOL_COUNTDOWN]=6};
    ExtraTools s;
    extra_init(&s,NULL);
    for(int kind=0;kind<TOOL_COUNT;++kind) {
        assert(extra_button_count(kind)==buttons[kind]);
        assert(!*extra_button_label(&s,kind,-1) && !*extra_button_label(&s,kind,buttons[kind]));
        for(int i=0;i<buttons[kind];++i) {
            const char *label=extra_button_label(&s,kind,i);
            assert(*label);
            for(int j=0;j<i;++j) assert(strcmp(label,extra_button_label(&s,kind,j)));
        }
    }
    assert(extra_button_count(TOOL_COUNT)==0 && !*extra_button_label(&s,TOOL_COUNT,0));
    static const struct { ToolKind kind; const char *off,*on; } start[]={{TOOL_COUNTDOWN,"Start","Pause"},{TOOL_METRONOME,"Start","Stop"}};
    for(int i=0;i<2;++i) {
        assert(!strcmp(extra_button_label(&s,start[i].kind,0),start[i].off));
        press(&s,start[i].kind,0,1,0);
        assert(!strcmp(extra_button_label(&s,start[i].kind,0),start[i].on));
    }
    assert(!strcmp(extra_button_label(&s,TOOL_METRONOME,7),"Mute"));
    press(&s,TOOL_METRONOME,7,1,0);
    assert(!strcmp(extra_button_label(&s,TOOL_METRONOME,7),"Unmute"));
}
int main(void) {
    test_units();
    test_keypad();
    test_every_date();
    test_timers();
    test_metronome();
    test_random();
    test_engineering();
    test_binary();
    test_counters();
    test_labels();
    char dir[]="/tmp/q2-extra-suite-XXXXXX";
    assert(mkdtemp(dir));
    char tasks[320],counters[320];
    snprintf(tasks,sizeof tasks,"%s/tasks.tsv",dir);
    snprintf(counters,sizeof counters,"%s/counters.tsv",dir);
    ExtraTools s;
    extra_init(&s,tasks);
    assert(s.pomo.work_minutes==25 && s.pomo.break_minutes==5);
    assert(s.metro.bpm==120 && s.countdown.remaining_ms==300000);
    char a[96],b[96],c[96];
    const struct tm leap={.tm_year=124,.tm_mon=1,.tm_mday=29};
    extra_action(&s,TOOL_POMODORO,0,1000,&leap); /* start 25 minutes */
    extra_tick(&s,1501000);
    assert(s.pomo.sessions==1 && s.pomo.phase==1);
    extra_action(&s,TOOL_POMODORO,0,1502000,&leap); /* pause */
    assert(!s.pomo.running);
    extra_action(&s,TOOL_POMODORO,2,1503000,&leap); /* back to focus */
    assert(s.pomo.phase==0 && s.pomo.remaining_ms==25*60000);

    extra_action(&s,TOOL_COUNTDOWN,3,3000,&leap);
    assert(s.countdown.remaining_ms==360000);
    extra_action(&s,TOOL_COUNTDOWN,0,4000,&leap);
    extra_tick(&s,364000);
    assert(!s.countdown.running && s.countdown.remaining_ms==0);
    extra_action(&s,TOOL_COUNTDOWN,1,365000,&leap);
    assert(s.countdown.remaining_ms==360000);

    extra_action(&s,TOOL_METRONOME,2,1000,&leap);
    assert(s.metro.bpm==121);
    show(&s,TOOL_METRONOME,1000,&leap,a,b,c);
    assert(!strcmp(a,"121 BPM   1/4"));
    extra_action(&s,TOOL_METRONOME,7,1000,&leap);
    show(&s,TOOL_METRONOME,1000,&leap,a,b,c);
    assert(strstr(a,"Muted")); /* not told by the button's label alone */
    extra_action(&s,TOOL_METRONOME,7,1000,&leap);
    extra_action(&s,TOOL_METRONOME,5,2000,&leap);
    assert(s.metro.beats_per_bar==6);
    extra_action(&s,TOOL_METRONOME,6,3000,&leap);
    extra_action(&s,TOOL_METRONOME,6,3500,&leap);
    assert(s.metro.bpm==120);
    extra_action(&s,TOOL_METRONOME,0,3600,&leap);
    int16_t regular[METRO_CLICK_FRAMES * 2], accent[METRO_CLICK_FRAMES * 2];
    metro_click_pcm(regular,false);
    metro_click_pcm(accent,true);
    assert(regular[0]==0 && accent[0]==0);
    assert(memcmp(regular,accent,sizeof regular)!=0);
    for(unsigned i=0;i<METRO_CLICK_FRAMES;i++) {
        assert(regular[2*i]==regular[2*i+1]);
        assert(accent[2*i]==accent[2*i+1]);
    }
    assert(abs(regular[METRO_CLICK_FRAMES*2-1])<20);
    assert(metro_beat_index(&s.metro,3600)==0);
    assert(metro_beat_index(&s.metro,4099)==0);
    assert(metro_beat_index(&s.metro,4100)==1);
    assert(metro_beat_index(&s.metro,6600)==6);
    extra_action(&s,TOOL_METRONOME,7,4100,&leap);
    assert(s.metro.muted);
    extra_action(&s,TOOL_METRONOME,7,4100,&leap);
    assert(!s.metro.muted);
    show(&s,TOOL_METRONOME,4100,&leap,a,b,c);
    assert(strstr(a,"BPM") && strstr(b,"ACTIVE"));

    /* Classic metronome: the pendulum angle follows beat phase, and
     * the weight rides the log tempo scale (high for slow, low for
     * fast). At 120 BPM the beat is 500 ms: centre at 0 ms, right
     * extreme at 125 ms, centre at 250 ms, left extreme at 375 ms. */
    assert(metro_pendulum_angle_deg(120,0)==0.0);
    double angle=metro_pendulum_angle_deg(120,125);
    assert(angle>23.0 && angle<25.0);
    angle=metro_pendulum_angle_deg(120,250);
    assert(angle>-1.0 && angle<1.0);
    angle=metro_pendulum_angle_deg(120,375);
    assert(angle>-25.0 && angle<-23.0);
    assert(metro_pendulum_angle_deg(60,250)>23.0);
    assert(metro_pendulum_angle_deg(0,100)==0.0);
    assert(metro_weight_dist(40)==115.0);
    assert(metro_weight_dist(208)==40.0);
    assert(metro_weight_dist(60)>metro_weight_dist(120));
    assert(metro_weight_dist(120)>metro_weight_dist(180));
    assert(metro_weight_dist(120)>63.0 && metro_weight_dist(120)<67.0);
    assert(metro_scale_y(120,192)==127);
    assert(metro_scale_y(40,192)==77);
    assert(metro_scale_y(208,192)==152);
    double sx,cy;
    metro_rod_dir(0.0,&sx,&cy);
    assert(sx==0.0 && cy>0.99 && cy<1.01);
    metro_rod_dir(90.0,&sx,&cy);
    assert(sx>0.99 && sx<1.01 && cy>-0.01 && cy<0.01);

    show(&s,TOOL_CONVERTER,0,&leap,a,b,c);
    assert(strstr(a,"km") && strstr(b,"mi"));
    extra_action(&s,TOOL_CONVERTER,0,0,&leap);
    show(&s,TOOL_CONVERTER,0,&leap,a,b,c);
    assert(strstr(a,"kg") && strstr(b,"lb"));
    /* Decimal keypad, selectable units, swap, and affine temperatures. */
    extra_action(&s,TOOL_CONVERTER,16,0,&leap);
    extra_action(&s,TOOL_CONVERTER,5,0,&leap);
    extra_action(&s,TOOL_CONVERTER,14,0,&leap);
    extra_action(&s,TOOL_CONVERTER,9,0,&leap);
    assert(!strcmp(s.converter.entry,"1.5"));
    double result;
    assert(converter_result(&s.converter,&result) && result>3.3069 && result<3.3070);
    extra_action(&s,TOOL_CONVERTER,0,0,&leap);
    strcpy(s.converter.entry,"-40");
    assert(converter_result(&s.converter,&result) && result>-40.000001 && result<-39.999999);
    extra_action(&s,TOOL_CONVERTER,3,0,&leap);
    assert(converter_result(&s.converter,&result) && result>233.14999 && result<233.15001);
    strcpy(s.converter.entry,"-274");
    assert(!converter_result(&s.converter,&result));
    extra_action(&s,TOOL_CONVERTER,1,0,&leap);
    strcpy(s.converter.entry,"273.15");
    assert(converter_result(&s.converter,&result) && result==0);
    s.converter.kind=5;s.converter.from=1;s.converter.to=0;
    strcpy(s.converter.entry,"1");
    assert(converter_result(&s.converter,&result) && result>3.78541 && result<3.78542);
    s.converter.kind=7;s.converter.from=1;s.converter.to=0;
    assert(converter_result(&s.converter,&result) && result>1.048575 && result<1.048577);

    extra_action(&s,TOOL_COUNTER,0,0,&leap);
    extra_action(&s,TOOL_COUNTER,0,0,&leap);
    assert(s.counter.values[0]==2 && !s.counter.save_error);
    extra_action(&s,TOOL_COUNTER,11,0,&leap);
    extra_action(&s,TOOL_COUNTER,0,0,&leap);
    assert(s.counter.values[1]==1);
    ExtraTools second;
    extra_init(&second,tasks);
    assert(second.counter.values[0]==2 && second.counter.values[1]==1);
    extra_action(&second,TOOL_COUNTER,2,0,&leap);
    assert(second.counter.values[0]==0);
    assert(unlink(counters)==0);
    assert(rmdir(dir)==0);
    puts("Nine offline tools: timers, converters, RNG, Gregorian dates, engineering, binary sums and SD counters passed");
    return 0;
}
