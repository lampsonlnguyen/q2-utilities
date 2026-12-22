#ifndef Q2_METRONOME_AUDIO_H
#define Q2_METRONOME_AUDIO_H
#include <stdint.h>
int metro_audio_open(const char *device, const char *volume);
int metro_audio_write(int16_t *samples, unsigned frames);
void metro_audio_close(void);
#include "extra_tools.h"
/* 1 when the device was opened for it. 0 when that is not possible now, or when what plays goes on: with the new volume if
 * it is this device. */
int metro_worker_start(const char *device, const char *volume);
bool metro_worker_alive(void);
void metro_worker_update(const MetronomeState *state);
void metro_worker_stop(void);
#endif
