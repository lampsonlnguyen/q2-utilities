/* SPDX-License-Identifier: GPL-3.0-only */
#include "calendar_http.h"
#include <curl/curl.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

struct response { char *data; size_t size; };
static size_t receive(char *p, size_t size, size_t count, void *opaque)
{
    struct response *r = opaque;
    if (size && count > (1024u*1024u-r->size)/size) return 0;
    size_t n = size*count;
    char *next = realloc(r->data, r->size+n+1);
    if (!next) return 0;
    r->data = next;
    memcpy(next+r->size,p,n);
    /* Callers read text: a NUL in one event's title would hide every event after it. */
    for(size_t i=0;i<n;++i) if(!next[r->size+i]) next[r->size+i]=' ';
    r->size += n;
    next[r->size]=0;
    return n;
}

int calendar_cancelled;
static int progress(void *user, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
    (void)user; (void)a; (void)b; (void)c; (void)d;
    return __atomic_load_n(&calendar_cancelled, __ATOMIC_ACQUIRE);
}

/* Caller owns returned body. No credentials in URLs or diagnostic logs. */
int calendar_request(const char *base, const char *endpoint, const char *token,
                     int post, char **body)
{
    *body = NULL;
    if (__atomic_load_n(&calendar_cancelled, __ATOMIC_ACQUIRE)) return 0;
    if (!base || strncmp(base,"https://",8) || strpbrk(base,"?#\r\n") ||
        !endpoint || endpoint[0]!='/' || (token && strpbrk(token,"\r\n"))) return 0;
    char url[1024], auth[256];
    int n=snprintf(url,sizeof url,"%s%s",base,endpoint);
    if(n<0 || n>=(int)sizeof url) return 0;
    CURL *c=curl_easy_init();
    if(!c) return 0;
    struct response r={0};
    struct curl_slist *headers=NULL;
    if(token && *token) {
        n=snprintf(auth,sizeof auth,"Authorization: Bearer %s",token);
        if(n<0 || n>=(int)sizeof auth) { curl_easy_cleanup(c); return 0; }
        headers=curl_slist_append(NULL,auth);
        explicit_bzero(auth,sizeof auth);
        if(!headers) { curl_easy_cleanup(c); return 0; }
    }
    curl_easy_setopt(c,CURLOPT_URL,url);
    curl_easy_setopt(c,CURLOPT_HTTPHEADER,headers);
    /* The player's libcurl has no list of its own: without this it refuses every helper. */
    curl_easy_setopt(c,CURLOPT_CAINFO,"/etc/scrobble-ca.pem");
    curl_easy_setopt(c,CURLOPT_SSL_VERIFYPEER,1L);
    curl_easy_setopt(c,CURLOPT_SSL_VERIFYHOST,2L);
    curl_easy_setopt(c,CURLOPT_SSLVERSION,(long)CURL_SSLVERSION_TLSv1_2);
    curl_easy_setopt(c,CURLOPT_FOLLOWLOCATION,0L);
    curl_easy_setopt(c,CURLOPT_CONNECTTIMEOUT,8L);
    curl_easy_setopt(c,CURLOPT_TIMEOUT,30L);
    curl_easy_setopt(c,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(c,CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(c,CURLOPT_XFERINFOFUNCTION,progress);
    curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,receive);
    curl_easy_setopt(c,CURLOPT_WRITEDATA,&r);
    if(post) curl_easy_setopt(c,CURLOPT_POSTFIELDS,"");
    CURLcode err=curl_easy_perform(c);
    long status=0;
    curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&status);
    if(headers) explicit_bzero(headers->data,strlen(headers->data));
    curl_slist_free_all(headers);
    curl_easy_cleanup(c);
    if(err!=CURLE_OK) { free(r.data); return 0; }
    *body=r.data;
    return (int)status;
}
