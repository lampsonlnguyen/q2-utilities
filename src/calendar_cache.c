/* SPDX-License-Identifier: GPL-3.0-only */
#include "calendar_cache.h"
#include "card_settle.h"
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* 1 when the file holds exactly this text. */
static int holds(const char *path, const char *body, size_t len)
{
    FILE *f=fopen(path,"rb");
    if(!f) return 0;
    char part[4096];
    size_t n;
    while((n=fread(part,1,sizeof part,f))>0 && n<=len && !memcmp(part,body,n)) { body+=n; len-=n; }
    int same=!n && !len && !ferror(f);
    fclose(f);
    return same;
}

/* The copies that interrupted saves left behind. 1 when none is there any more. */
static int remove_leftovers(const char *path)
{
    char pattern[512];
    int n=snprintf(pattern,sizeof pattern,"%s.??????",path);
    if(n<0 || n>=(int)sizeof pattern) return 0;
    int ok=1;
    glob_t left={0};
    int found=glob(pattern,0,NULL,&left);
    for(size_t i=0;found==0 && i<left.gl_pathc;++i)
        if(unlink(left.gl_pathv[i])) ok=0;
    globfree(&left);
    return ok && (found==0 || found==GLOB_NOMATCH);
}

int calendar_cache_write(const char *path, const char *body)
{
    if (!path || !body || strlen(body)>1024u*1024u) return 0;
    remove_leftovers(path); /* one that stays does not stop the sync */
    /* Most syncs bring the events already saved: spare the card the write. */
    if(holds(path,body,strlen(body))) return 1;
    char tmp[512];
    int n=snprintf(tmp,sizeof tmp,"%s.XXXXXX",path);
    if(n<0 || n>=(int)sizeof tmp) return 0;
    int fd=mkstemp(tmp);
    if(fd<0) return 0;
    FILE *f=fdopen(fd,"w");
    if(!f) { close(fd); unlink(tmp); return 0; }
    size_t len=strlen(body);
    int ok=fwrite(body,1,len,f)==len;
    if(fflush(f) || fsync(fd)) ok=0;
    if(fclose(f)) ok=0;
    if(ok && rename(tmp,path)==0) { card_settle(path); return 1; }
    unlink(tmp);
    return 0;
}

int calendar_cache_clear(const char *path)
{
    int ok=unlink(path)==0 || access(path,F_OK)!=0;
    ok=remove_leftovers(path) && ok;
    card_settle(path); /* until then, a power cut brings the events back */
    return ok;
}

char *calendar_cache_read(const char *path)
{
    FILE *f=fopen(path,"rb");
    if(!f) return NULL;
    char *body=NULL;
    if(fseek(f,0,SEEK_END)==0) {
        long n=ftell(f);
        if(n>=0 && n<=1024*1024 && fseek(f,0,SEEK_SET)==0) {
            body=malloc((size_t)n+1);
            if(body) {
                if(fread(body,1,(size_t)n,f)!=(size_t)n) { free(body); body=NULL; }
                else body[n]=0;
            }
        }
    }
    fclose(f);
    return body;
}
