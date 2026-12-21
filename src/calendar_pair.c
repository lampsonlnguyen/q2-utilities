/* SPDX-License-Identifier: GPL-3.0-only */
#include "calendar_pair.h"
#include "calendar_http.h"
#include "calendar_vault.h"
#include <stdlib.h>
#include <string.h>

static void wipe(char *p,unsigned n)
{
    volatile char *v=p;
    while(n--) *v++=0;
}
/* The helper calls a pairing connected while it has a token. Whether Google still accepts that shows only when asking for events. */
static int sign_in_refused(const char *base)
{
    char token[128], *body=NULL;
    int refused=calendar_vault_get(token,sizeof token)==1 && calendar_request(base,"/events-native",token,0,&body)==401;
    wipe(token,sizeof token);
    free(body);
    return refused;
}
int calendar_pair_begin(const char *base,char *url,unsigned capacity)
{
    if(!url || !capacity) return -1;
    url[0]=0;
    char token[128], *body=NULL;
    int saved=calendar_vault_get(token,sizeof token);
    wipe(token,sizeof token);
    if(saved==1) {
        /* Left by a pairing that was never finished, or that the helper or Google no longer accepts.
         * One in use, or one the helper gave no clear answer about, stays. */
        int state=calendar_pair_status(base);
        if(state==2 && sign_in_refused(base)) state=3;
        if((state==1 || state==3) && calendar_pair_disconnect(base)==1) saved=0;
    }
    if(saved!=0) return -1;
    int status=calendar_request(base,"/pair-native",NULL,1,&body);
    int result=-1;
    if(status==200 && body) {
        char *line=strchr(body,'\n');
        if(line) {
            *line++=0;
            char *end=strchr(line,'\n');
            if(end && !end[1]) {
                *end=0;
                if(strlen(body)==43 && strspn(body,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")==43 &&
                   !strncmp(line,"https://",8) && strlen(line)<capacity &&
                   !strpbrk(line,"\r\n") && calendar_vault_put(body)==1) {
                    strcpy(url,line);
                    result=1;
                }
            }
        }
        wipe(body,43u < strlen(body) ? 43u : (unsigned)strlen(body));
    }
    free(body);
    return result;
}
int calendar_pair_status(const char *base)
{
    char token[128], *body=NULL;
    int saved=calendar_vault_get(token,sizeof token);
    int result=-1;
    if(saved==0) result=0;
    if(saved==1) {
        int status=calendar_request(base,"/status",token,0,&body);
        if(status==200 && body) {
            if(strstr(body,"\"connected\"")) result=2;
            else if(strstr(body,"\"pending\"")) result=1;
        } else if(status==401) result=3;
    }
    wipe(token,sizeof token);
    free(body);
    return result;
}
int calendar_pair_disconnect(const char *base)
{
    char token[128], *body=NULL;
    int saved=calendar_vault_get(token,sizeof token);
    int result=-1;
    if(saved==0) result=1;
    if(saved==1) {
        int status=calendar_request(base,"/disconnect",token,1,&body);
        if(status==200 && calendar_vault_delete()==1) result=1;
    }
    wipe(token,sizeof token);
    free(body);
    return result;
}
