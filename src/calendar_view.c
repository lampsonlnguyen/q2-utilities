/* SPDX-License-Identifier: GPL-3.0-only */
#include "app.h"
#include <stdio.h>
#include <string.h>

/* Stream the cache rather than retaining the entire event list in RAM. */
void calendar_load_view(struct app *app,const char *path)
{
    memset(app->calendar_counts,0,sizeof app->calendar_counts);
    memset(app->calendar_agenda,0,sizeof app->calendar_agenda);
    app->calendar_agenda_count=0;
    FILE *file=fopen(path,"r");
    char line[1024];
    app->calendar_saved=file && fgets(line,sizeof line,file) && !strcmp(line,"Q2CAL/1\n");
    if(!app->calendar_saved) {
        if(file) fclose(file);
        app->calendar_page=0;
        if(app->screen==CAL_AGENDA) app->focus=0;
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
        /* Clip the inclusive span before counting. Most events touch only one day. */
        int from=first>month_key ? first-month_key : 1;
        int to=last<month_key+31 ? last-month_key : 31;
        for(int day=from;day<=to;++day) ++app->calendar_counts[day];
        int key=month_key+app->calendar_day;
        if(app->calendar_day>0 && first<=key && last>=key) {
            unsigned index=app->calendar_agenda_count++;
            /* Keep page one until we reach the requested page. A shorter snapshot
             * can then fall back without reopening the file or holding another page. */
            if(index<6 || (index>=skip && index-skip<6))
                snprintf(app->calendar_agenda[index%6],sizeof app->calendar_agenda[0],"%.16s  %.138s",label,title);
        }
    }
    fclose(file);
    if(skip>=app->calendar_agenda_count) app->calendar_page=0;
    /* Only an interior page has two buttons. Don't move focus on the month grid. */
    if(app->screen==CAL_AGENDA && (!app->calendar_page || app->calendar_agenda_count<=skip+6))
        app->focus=0;
}
