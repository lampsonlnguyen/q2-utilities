#ifndef Q2_CALENDAR_CACHE_H
#define Q2_CALENDAR_CACHE_H
int calendar_cache_write(const char *path, const char *body);
/* Deletes the cache and the copies interrupted writes left beside it. 1 when none is left. */
int calendar_cache_clear(const char *path);
/* Caller frees result. */
char *calendar_cache_read(const char *path);
#endif
