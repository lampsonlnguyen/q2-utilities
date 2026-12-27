/* SPDX-License-Identifier: GPL-3.0-only
 * Q2 ALSA handover conventions adapted from DiamondBond/q2-groovebox.
 */
#include <alsa/asoundlib.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "extra_tools.h"
#include "metronome_audio.h"
#include <pthread.h>

static snd_pcm_t *pcm;
static int jack;
static int gain = 100; /* shared with the worker, atomic */

static void dac_set(unsigned long request, int value)
{
    int fd = open("/dev/shanling_dac", O_RDWR | O_CLOEXEC);
    if (fd >= 0) {
        ioctl(fd, request, &value);
        close(fd);
    }
}

/* "40" is left to this app. "h40", or the jack's "h", is not: the DAC sets its own level. */
static void set_gain(const char *volume)
{
    int percent = volume && *volume && *volume != 'h' ? atoi(volume) : 100;
    __atomic_store_n(&gain, percent < 0 ? 0 : percent > 100 ? 100 : percent, __ATOMIC_RELEASE);
}

int metro_audio_open(const char *device, const char *volume)
{
    char usb[32], line[256];
    if (!device || !*device || pcm) return 0;
    if (!strcmp(device, "usb")) {
        FILE *f = fopen("/proc/asound/cards", "r");
        int card = -1;
        if (f) {
            while (fgets(line, sizeof line, f))
                if (strstr(line, ": USB-Audio - ") && sscanf(line, "%d", &card) == 1)
                    break;
            fclose(f);
        }
        if (card < 0) return 0;
        snprintf(usb, sizeof usb, "plughw:%d,0", card);
        device = usb;
    }
    jack = !strcmp(device, "plughw:0,0");
    set_gain(volume);
    setenv("LIBASOUND_THREAD_SAFE", "0", 1);
    snd_config_update_free_global(); /* ALSA reads its settings once, and they name the headset, which may be another one now */
    /* One try: the page would stand still while this waits, and Q2 Pod is asked again. */
    if (snd_pcm_open(&pcm, device, SND_PCM_STREAM_PLAYBACK, 0)) {
        pcm = NULL;
        return 0;
    }
    if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE,
            SND_PCM_ACCESS_RW_INTERLEAVED, 2, 48000, 1, 24000)) {
        snd_pcm_close(pcm);
        pcm = NULL;
        return 0;
    }
    if (jack) {
        dac_set(0xc0044d1bu, 0);
        dac_set(0xc0044d1fu, 0);
    }
    return 1;
}

/* Called by the future audio worker, never the framebuffer thread.
 * Accepts interleaved stereo frames; handles short writes and underruns.
 */
int metro_audio_write(int16_t *samples, unsigned frames)
{
    if (!pcm) return 0;
    int percent = __atomic_load_n(&gain, __ATOMIC_ACQUIRE);
    for (unsigned i = 0; i < frames * 2; ++i)
        samples[i] = (int16_t)((int)samples[i] * percent / 100);
    while (frames) {
        snd_pcm_sframes_t n = snd_pcm_writei(pcm, samples, frames);
        if (n < 0) {
            if (snd_pcm_recover(pcm, (int)n, 1) < 0) return 0;
            continue;
        }
        if (!n) return 0;
        frames -= (unsigned)n;
        samples += 2 * n;
    }
    return 1;
}

void metro_audio_close(void)
{
    if (!pcm) return;
    snd_pcm_drop(pcm);
    snd_pcm_close(pcm);
    pcm = NULL;
    if (jack) dac_set(0xc0044d1fu, 1);
}

static pthread_t worker;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool alive, started;
static MetronomeState settings;

static void *render_worker(void *unused)
{
    (void)unused;
    int16_t clicks[2][METRO_CLICK_FRAMES * 2], buffer[256 * 2];
    metro_click_pcm(clicks[0], false);
    metro_click_pcm(clicks[1], true);
    unsigned phase = 0, beat = 0, pos = METRO_CLICK_FRAMES, accent = 0;
    MetronomeState previous = {0};
    for (;;) {
        pthread_mutex_lock(&lock);
        bool run = alive;
        MetronomeState m = settings;
        pthread_mutex_unlock(&lock);
        if (!run) break;
        bool turned = m.turns != previous.turns; /* by the wheel: the beat goes on */
        if (m.running && (!previous.running || m.restarts != previous.restarts || m.beats_per_bar != previous.beats_per_bar ||
                          (!turned && (m.start_ms != previous.start_ms || m.bpm != previous.bpm)))) {
            phase = 0;
            beat = 0;
            pos = 0;
            accent = 1;
        }
        previous = m;
        for (unsigned i = 0; i < 256; ++i) {
            int16_t sample = 0;
            if (m.running && m.bpm >= 30 && m.bpm <= 300 && m.beats_per_bar > 0) {
                if (pos < METRO_CLICK_FRAMES) {
                    if (!m.muted) sample = clicks[accent][2 * pos];
                    ++pos;
                }
                phase += (unsigned)m.bpm;
                if (phase >= 48000u * 60u) {
                    phase -= 48000u * 60u;
                    beat = (beat + 1) % (unsigned)m.beats_per_bar;
                    accent = beat == 0;
                    pos = 0;
                }
            }
            buffer[2*i] = buffer[2*i+1] = sample;
        }
        if (!metro_audio_write(buffer, 256)) break;
    }
    pthread_mutex_lock(&lock);
    alive = false; /* also when the device is gone */
    pthread_mutex_unlock(&lock);
    return NULL;
}

bool metro_worker_alive(void)
{
    pthread_mutex_lock(&lock);
    bool run = alive;
    pthread_mutex_unlock(&lock);
    return run;
}

int metro_worker_start(const char *device, const char *volume)
{
    static char name[64]; /* the device that plays, as Q2 Pod calls it */
    bool same = !strcmp(name, device);
    /* A headset or USB DAC is kept while it plays, whatever is named now: the jack could stay silent, as Q2 Pod powers it only
     * when it first gives the sound. */
    if (metro_worker_alive() && (same || !jack)) {
        if (same) set_gain(volume);
        return 0;
    }
    metro_worker_stop();
    if (!metro_audio_open(device, volume)) return 0;
    snprintf(name, sizeof name, "%s", device);
    memset(&settings, 0, sizeof settings);
    alive = true;
    if (pthread_create(&worker, NULL, render_worker, NULL)) {
        alive = false;
        metro_audio_close();
        return 0;
    }
    started = true;
    return 1;
}

void metro_worker_update(const MetronomeState *state)
{
    if (!started) return;
    pthread_mutex_lock(&lock);
    settings = *state;
    pthread_mutex_unlock(&lock);
}

void metro_worker_stop(void)
{
    if (!started) return;
    pthread_mutex_lock(&lock);
    alive = false;
    pthread_mutex_unlock(&lock);
    pthread_join(worker, NULL);
    metro_audio_close();
    started = false;
}
