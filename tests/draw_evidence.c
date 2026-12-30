#include "app.h"
#include <time.h>
#include <stdio.h>
static struct app a;
static uint32_t pixels[WIDTH * HEIGHT];
static const struct tm day = {.tm_year=126,.tm_mon=11,.tm_mday=21,.tm_hour=10};
int main(void)
{
    const enum screen tools[] = { STOPWATCH,CALENDAR,TODO,CALCULATOR,WORLD_CLOCK,POMODORO,METRONOME,
        COUNTDOWN,CONVERTER,RANDOMIZER,DATE_CALC,ENGINEERING,EVENT_COUNTER,BINARY,CURRENCY,RINGTONE };
    app_theme("", "", NULL, 12);
    double elapsed=0;
    unsigned count=0;
    for(unsigned i=0;i<sizeof tools/sizeof tools[0];i++){
        app_init(&a,"build/host/none/tasks.tsv");
        app_open_tool(&a,tools[i]);
        app_draw(&a,pixels,HEIGHT,5000,1797849000,&day);
        clock_t start=clock();
        for(int j=0;j<200;j++)
            app_draw(&a,pixels,HEIGHT,5000,1797849000,&day);
        elapsed+=(double)(clock()-start)/CLOCKS_PER_SEC;
        count+=200;
    }
    printf("%.3f\n",elapsed*1000000/count);
    return 0;
}
