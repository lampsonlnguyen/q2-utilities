#ifndef Q2_CALENDAR_SYNC_H
#define Q2_CALENDAR_SYNC_H
enum calendar_sync_result { CAL_SYNC_ERROR=-1, CAL_SYNC_IDLE=0, CAL_SYNC_BUSY=1, CAL_SYNC_OK=2, CAL_SYNC_AUTH=3, CAL_SYNC_PENDING=4, CAL_SYNC_CONNECTED=5 };
enum calendar_operation { CAL_OP_SYNC, CAL_OP_PAIR, CAL_OP_STATUS, CAL_OP_DISCONNECT };
/* 0 while another one is under way, but Disconnect takes its place. */
int calendar_operation_start(enum calendar_operation op,const char *base,const char *cache);
const char *calendar_pairing_url(void);
/* Single worker; start/poll/stop are called from the UI thread. Stop is for the end of the process: it leaves a request that hangs. */
int calendar_sync_start(const char *base, const char *cache);
enum calendar_sync_result calendar_sync_poll(void);
void calendar_sync_stop(void);
#endif
