/* SPDX-License-Identifier: GPL-3.0-only */
#include "calendar_sync.h"
#include "calendar_http.h"
#include "calendar_cache.h"
#include "calendar_vault.h"
#include "calendar_pair.h"
#include <pthread.h>
#include <curl/curl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static pthread_t thread;
static pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
static int active;
static enum calendar_operation operation; /* changed under the mutex while the worker runs */
static char pairing_url[512];
static enum calendar_sync_result result;
static char base_url[512], credential[128], cache_path[480];

/* In place of the events after a Disconnect that the owner did not stay for: whether it was done is not known. */
#define LEAVING "Q2CAL/0\n"
static void leave(void)
{
    calendar_cache_clear(cache_path); /* first: a full card may have no room for the mark */
    calendar_cache_write(cache_path,LEAVING);
}
static int leaving(void)
{
    char *saved=calendar_cache_read(cache_path);
    int yes=saved && !strcmp(saved,LEAVING);
    free(saved);
    return yes;
}

static enum calendar_sync_result perform(enum calendar_operation op)
{
    enum calendar_sync_result next=CAL_SYNC_ERROR;
    /* It comes before anything else that would use the pairing, or the events would be back at the next opening. */
    if((op==CAL_OP_SYNC || op==CAL_OP_PAIR) && leaving() && perform(CAL_OP_DISCONNECT)!=CAL_SYNC_AUTH) return next;
    if(op==CAL_OP_PAIR) {
        if(calendar_pair_begin(base_url,pairing_url,sizeof pairing_url)==1) next=CAL_SYNC_PENDING;
    } else if(op==CAL_OP_STATUS) {
        int status=calendar_pair_status(base_url);
        if(status==2) next=CAL_SYNC_CONNECTED;
        else if(status==1) next=CAL_SYNC_PENDING;
        else if(status==0 || status==3) next=CAL_SYNC_AUTH;
    } else if(op==CAL_OP_DISCONNECT) {
        if(calendar_pair_disconnect(base_url)==1) {
            if(calendar_cache_clear(cache_path)) next=CAL_SYNC_AUTH;
        }
    } else {
    char *body=NULL;
    int saved=calendar_vault_get(credential,sizeof credential);
    int status=saved==1 ? calendar_request(base_url,"/events-native",credential,0,&body) : 0;
    if(saved==0 || status==401 || status==403) next=CAL_SYNC_AUTH;
    else if(status==200 && body && !strncmp(body,"Q2CAL/1\n",8) &&
            calendar_cache_write(cache_path,body)) next=CAL_SYNC_OK;
    free(body);
    }
    return next;
}
static void *worker(void *unused)
{
    (void)unused;
    enum calendar_operation op;
    enum calendar_sync_result next;
    pthread_mutex_lock(&mutex);
    do {
        op=operation;
        __atomic_store_n(&calendar_cancelled,0,__ATOMIC_RELEASE);
        pthread_mutex_unlock(&mutex);
        next=perform(op);
        pthread_mutex_lock(&mutex);
    } while(op!=operation); /* Disconnect was asked for meanwhile */
    result=next;
    pthread_mutex_unlock(&mutex);
    return NULL;
}

enum calendar_sync_result calendar_sync_poll(void)
{
    pthread_mutex_lock(&mutex);
    enum calendar_sync_result current=result;
    pthread_mutex_unlock(&mutex);
    if(active && current!=CAL_SYNC_BUSY) {
        pthread_join(thread,NULL);
        active=0;
        memset(credential,0,sizeof credential);
        curl_global_cleanup();
    }
    return current;
}

int calendar_operation_start(enum calendar_operation op,const char *base, const char *cache)
{
    /* Disconnect takes the place of what is under way, and does not wait: the page may be left before a slow network lets that end. */
    pthread_mutex_lock(&mutex);
    int replaces=op==CAL_OP_DISCONNECT && result==CAL_SYNC_BUSY;
    if(replaces && operation!=op) {
        operation=op;
        __atomic_store_n(&calendar_cancelled,1,__ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&mutex);
    if(replaces) return 1;
    calendar_sync_poll();
    if(active || !base || !cache ||
       strlen(base)>=sizeof base_url ||
       strlen(cache)>=sizeof cache_path) return 0;
    if(curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK) return 0;
    operation=op;
    if(op==CAL_OP_PAIR) pairing_url[0]=0;
    /* As it comes from a computer: maybe with a text editor's mark before it, or a space after it. */
    strcpy(base_url,base+(strncmp(base,"\xef\xbb\xbf",3) ? 0 : 3));
    base_url[strcspn(base_url," \t")]=0;
    memset(credential,0,sizeof credential);
    strcpy(cache_path,cache);
    result=CAL_SYNC_BUSY;
    if(pthread_create(&thread,NULL,worker,NULL)) {
        memset(credential,0,sizeof credential);
        curl_global_cleanup();
        result=CAL_SYNC_ERROR;
        return 0;
    }
    active=1;
    return 1;
}

void calendar_sync_stop(void)
{
    /* The owner asked for this one, and may not come back. One that failed on the open page is over: that was said there. */
    int finish=operation==CAL_OP_DISCONNECT && calendar_sync_poll()==CAL_SYNC_BUSY;
    /* Two seconds for what is nearly done: a quick look brings the new list too. Then a network that hangs is given up. curl
     * does not notice while it looks up a name, 10 to 20 s when the name servers are silent, and Q2 Pod waits three seconds
     * for the tool: what has not ended half a second later ends with the process. */
    for(int i=0;calendar_sync_poll()==CAL_SYNC_BUSY && (finish || i<25);++i) {
        if(i==20) {
            /* The owner's events go now, not when the helper has answered: by then Q2 Pod may have ended the tool. */
            if(finish) leave();
            else __atomic_store_n(&calendar_cancelled,1,__ATOMIC_RELEASE);
        }
        nanosleep(&(struct timespec){.tv_nsec=100000000},NULL);
    }
    if(finish && calendar_sync_poll()==CAL_SYNC_ERROR) leave();
}

int calendar_sync_start(const char *base,const char *cache)
{
    return calendar_operation_start(CAL_OP_SYNC,base,cache);
}
const char *calendar_pairing_url(void)
{
    return calendar_sync_poll()==CAL_SYNC_PENDING ? pairing_url : "";
}
