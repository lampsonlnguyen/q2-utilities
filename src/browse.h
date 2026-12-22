/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef UTILITIES_BROWSE_H
#define UTILITIES_BROWSE_H
#include "app.h"
bool menu_screen(const char *uri, enum screen *out);
int menu_serve(void);
void browse_stop(int sig); /* a signal handler: the menu ends, and so does an FFmpeg that takes much longer */
bool alarm_play(void);
bool ringtone_saved(void);
bool ringtone_load(struct app *app,const char *context);
bool ringtone_apply(struct app *app,bool save);
void alarm_deadline(int64_t due);
#endif
