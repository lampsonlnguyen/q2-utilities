/* SPDX-License-Identifier: GPL-3.0-only
 * The metronome's sound: every sample that reaches a stand-in sound card, and how the card is taken and given back.
 */
#include <alsa/asoundlib.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "metronome_audio.h"

/* The sound card: how often it is busy, what it was asked, and the player's own output switches. */
static int busy, busy_params, params_error, opened, tries, is_open, settings_fresh;
static char device[32], switches[64];
static const char *cards;
static int card_open(snd_pcm_t **out, const char *name, snd_pcm_stream_t stream, int flags)
{
    assert(stream == SND_PCM_STREAM_PLAYBACK && !flags && !is_open);
    assert(settings_fresh); /* ALSA reads them only once by itself, and they name the headset */
    settings_fresh = 0;
    const char *locks = getenv("LIBASOUND_THREAD_SAFE"); /* with ALSA's own locks a Bluetooth headset's plug-in waits for itself */
    assert(locks && !strcmp(locks, "0"));
    ++tries;
    if (busy) { --busy; return -EBUSY; }
    snprintf(device, sizeof device, "%s", name);
    *out = (snd_pcm_t *)&is_open;
    ++opened;
    return is_open = 1, 0;
}
static int card_params(snd_pcm_t *p, snd_pcm_format_t format, snd_pcm_access_t access, unsigned channels, unsigned rate, int resample, unsigned latency)
{
    assert(p && format == SND_PCM_FORMAT_S16_LE && access == SND_PCM_ACCESS_RW_INTERLEAVED && channels == 2 && rate == 48000 && resample == 1 && latency == 24000);
    if (busy_params) { --busy_params; return -EBUSY; }
    return params_error;
}
static snd_pcm_sframes_t (*play)(const int16_t *samples, snd_pcm_uframes_t frames);
static snd_pcm_sframes_t card_write(snd_pcm_t *p, const void *samples, snd_pcm_uframes_t frames) { assert(p && is_open); return play(samples, frames); }
static int recovers, lost;
static int card_recover(snd_pcm_t *p, int error, int silent) { assert(p && error == -EPIPE && silent); ++recovers; return lost ? -ENODEV : 0; }
static int dropped;
static int card_drop(snd_pcm_t *p) { assert(p); ++dropped; return 0; }
static int card_close(snd_pcm_t *p) { assert(p && is_open); return is_open = 0; }
static int switch_open(const char *path, int flags) { (void)flags; assert(!strcmp(path, "/dev/shanling_dac")); return 1000; }
static int switch_set(int fd, unsigned long request, const int *value)
{
    assert(fd == 1000);
    size_t n = strlen(switches);
    snprintf(switches + n, sizeof switches - n, "%02lx=%d ", request & 255, *value);
    return 0;
}
static int switch_close(int fd) { assert(fd == 1000); return 0; }
static FILE *card_list(const char *path, const char *how)
{
    assert(!strcmp(path, "/proc/asound/cards") && *how == 'r');
    return cards ? fmemopen((void *)cards, strlen(cards), "r") : NULL;
}
static int no_thread;
static int launch(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) { return no_thread ? EAGAIN : pthread_create(t, a, fn, arg); }

#define snd_config_update_free_global() (settings_fresh = 1)
#define snd_pcm_open card_open
#define snd_pcm_set_params card_params
#define snd_pcm_writei card_write
#define snd_pcm_recover card_recover
#define snd_pcm_drop card_drop
#define snd_pcm_close card_close
#define open switch_open
#define ioctl switch_set
#define close switch_close
#define fopen card_list
#define pthread_create launch
#include "../src/metronome_audio.c"

static int take(const char *name, const char *volume)
{
    opened = tries = dropped = 0;
    switches[0] = 0;
    return metro_audio_open(name, volume);
}
static void check_card(void)
{
    assert(!take(NULL, "h") && !take("", "h") && !tries);

    /* The jack: switched on once it is open, and off again at the end. */
    assert(take("plughw:0,0", "h") && !strcmp(switches, "1b=0 1f=0 "));
    assert(!metro_audio_open("plughw:0,0", "h") && opened == 1); /* one at a time */
    metro_audio_close();
    assert(!is_open && dropped == 1 && !strcmp(switches, "1b=0 1f=0 1f=1 "));
    metro_audio_close();
    assert(dropped == 1);
    busy = 1; /* it is not waited for: the page would stand still */
    assert(!take("plughw:0,0", "h") && tries == 1 && !switches[0] && !busy);
    busy_params = 1;
    assert(!take("plughw:0,0", "h") && !is_open && !switches[0]);
    params_error = -EINVAL;
    assert(!take("plughw:0,0", "h") && !is_open && !busy_params);
    params_error = 0;

    /* USB: the card's own number, and never the jack's switches. */
    cards = " 0 [snd            ]: snd - Q2\n                      Q2\n 2 [DAC            ]: USB-Audio - Tiny DAC\n                      Tiny DAC at usb-1\n 3 [Other          ]: USB-Audio - Other\n";
    assert(take("usb", "h") && !strcmp(device, "plughw:2,0"));
    metro_audio_close();
    assert(!is_open && !switches[0]);
    busy = 1;
    assert(!take("usb", "h") && tries == 1 && !busy);
    busy_params = 1;
    assert(!take("usb", "h") && tries == 1 && !busy_params && !is_open);
    cards = " 0 [DAC            ]: USB-Audio - Tiny DAC\n";
    assert(take("usb", "h") && !strcmp(device, "plughw:0,0"));
    metro_audio_close();
    cards = " 0 [snd            ]: snd - Q2\n";
    assert(!take("usb", "h") && !tries);
    cards = NULL;
    assert(!take("usb", "h") && !tries);
}

static int16_t heard[8];
static unsigned heard_frames;
static int hiccup;
static snd_pcm_sframes_t slowly(const int16_t *samples, snd_pcm_uframes_t frames)
{
    if (hiccup == 1) { hiccup = 0; return -EPIPE; }
    if (hiccup == 2) return 0;
    snd_pcm_uframes_t n = frames > 1 ? frames / 2 : 1; /* the card takes only part of it */
    memcpy(heard + 2 * heard_frames, samples, n * 4);
    heard_frames += (unsigned)n;
    return (snd_pcm_sframes_t)n;
}
/* The volume, and a card that takes little, stumbles, or is unplugged. */
static void check_write(void)
{
    static const struct { const char *volume; int percent; } levels[] = {
        { "h", 100 }, { "", 100 }, { NULL, 100 }, { "100", 100 }, { "40", 40 }, { "0", 0 }, { "-5", 0 }, { "150", 100 }, { "101", 100 }, { "99", 99 }, { "1", 1 }, { "-1", 0 } };
    static const int16_t loud[8] = { 32767, -32768, 100, -100, 1, -1, 0, 5000 };
    int16_t samples[8];
    play = slowly;
    assert(!metro_audio_write(samples, 4)); /* no card */
    for (unsigned i = 0; i < sizeof levels / sizeof *levels; ++i) {
        assert(take("hw:9", levels[i].volume));
        memcpy(samples, loud, sizeof samples);
        heard_frames = 0;
        recovers = 0;
        hiccup = 1;
        assert(metro_audio_write(samples, 4) && heard_frames == 4 && recovers == 1);
        for (int k = 0; k < 8; ++k) assert(heard[k] == loud[k] * levels[i].percent / 100);
        metro_audio_close();
    }
    assert(take("hw:9", "h"));
    hiccup = 2;
    assert(!metro_audio_write(samples, 4));
    hiccup = lost = 1;
    assert(!metro_audio_write(samples, 4));
    lost = 0;
    metro_audio_close();
}

/* A script for the player: frame by frame, what should be heard. Beats are counted from the last restart. */
static int16_t click[2][METRO_CLICK_FRAMES * 2];
static uint64_t frame, restarted, until;
static MetronomeState next;
static uint64_t change_at;
static bool wheel_only;
static MetronomeState current;
static snd_pcm_sframes_t listen(const int16_t *samples, snd_pcm_uframes_t frames)
{
    assert(frames == 256);
    for (unsigned i = 0; i < frames; ++i, ++frame) {
        int expected = 0;
        if (current.running && current.bpm >= 30 && current.bpm <= 300 && current.beats_per_bar > 0 && !current.muted) {
            uint64_t at = frame - restarted, beat = at * (unsigned)current.bpm / 2880000, start = (beat * 2880000 + (unsigned)current.bpm - 1) / (unsigned)current.bpm;
            if (at - start < METRO_CLICK_FRAMES) expected = click[beat % (unsigned)current.beats_per_bar == 0][2 * (at - start)];
        }
        if (samples[2 * i] != expected || samples[2 * i + 1] != expected) fprintf(stderr, "frame %llu: %d %d, expected %d\n", (unsigned long long)frame, samples[2 * i], samples[2 * i + 1], expected);
        assert(samples[2 * i] == expected && samples[2 * i + 1] == expected);
    }
    if (frame >= change_at) {
        bool again = next.running && (!current.running || next.start_ms != current.start_ms || next.bpm != current.bpm || next.beats_per_bar != current.beats_per_bar);
        if (again && wheel_only) {
            /* The wheel: as if it had always been at the new tempo, and were as far in the bar. */
            uint64_t beats = (frame - restarted) * (unsigned)current.bpm;
            assert(beats % (unsigned)next.bpm == 0);
            restarted = frame - beats / (unsigned)next.bpm;
        } else if (again) restarted = frame;
        current = next;
        change_at = UINT64_MAX;
        metro_worker_update(&next);
    }
    if (frame >= until) alive = false;
    return (snd_pcm_sframes_t)frames;
}
static void perform(MetronomeState first, MetronomeState second, uint64_t change, uint64_t length)
{
    assert(take("hw:9", "h"));
    settings = current = first;
    next = second;
    frame = restarted = 0;
    change_at = change;
    until = length;
    alive = started = true;
    play = listen;
    render_worker(NULL);
    assert(frame >= length);
    started = false;
    metro_audio_close();
}
static void check_beats(void)
{
    metro_click_pcm(click[0], false);
    metro_click_pcm(click[1], true);
    assert(memcmp(click[0], click[1], sizeof click[0]));

    /* A minute of every kind of tempo: no beat early, late or lost, also where a beat is no whole number of frames. */
    static const int tempos[] = { 30, 77, 120, 173, 299, 300 };
    for (unsigned i = 0; i < sizeof tempos / sizeof *tempos; ++i) {
        MetronomeState m = { .bpm = tempos[i], .beats_per_bar = 1 + (int)i, .start_ms = 1, .running = true };
        perform(m, m, UINT64_MAX, 60 * 48000);
    }
    /* Changes while it plays: mute keeps the beat; another tempo, bar or start begins a new bar at once. */
    MetronomeState on = { .bpm = 100, .beats_per_bar = 4, .start_ms = 1, .running = true }, changed;
    changed = on; changed.muted = true; perform(on, changed, 100000, 400000);
    perform(changed, on, 100000, 400000);
    changed = on; changed.bpm = 101; perform(on, changed, 100000, 400000);
    changed = on; changed.beats_per_bar = 3; perform(on, changed, 100000, 400000);
    changed = on; changed.start_ms = 2; perform(on, changed, 100000, 400000);
    /* The wheel's tempo keeps the beat it finds, early in one or late, but not in another bar, nor what was stopped. */
    changed = on; changed.turns = 1; changed.start_ms = 77;
    wheel_only = true;
    for (uint64_t at = 90000; at < 120000; at += 2500) {
        changed.bpm = 200; perform(on, changed, at, 400000);
        changed.bpm = 50; perform(on, changed, at, 400000);
    }
    wheel_only = false;
    changed.beats_per_bar = 3; perform(on, changed, 100000, 400000);
    /* Several inputs can reach the sound worker together. Tap and +1 still start a bar, in either order with a turn. */
    for (int code = 2; code <= 6; code += 4) {
        ExtraTools tools = { .metro = on };
        metronome_turn(&tools.metro, 20, 2086);
        extra_action(&tools, TOOL_METRONOME, code, 2086, NULL);
        perform(on, tools.metro, 100000, 400000);
        tools.metro = on;
        extra_action(&tools, TOOL_METRONOME, code, 2086, NULL);
        metronome_turn(&tools.metro, 20, 2086);
        perform(on, tools.metro, 100000, 400000);
    }
    changed = on; changed.running = false; perform(on, changed, 100000, 200000);
    changed.turns = 1; perform(changed, on, 100000, 400000);
    perform(changed, on, 100000, 400000);
    /* Nothing that is no tempo is played. */
    changed = on; changed.bpm = 29; perform(changed, changed, UINT64_MAX, 200000);
    changed.bpm = 301; perform(changed, changed, UINT64_MAX, 200000);
    changed = on; changed.beats_per_bar = 0; perform(changed, changed, UINT64_MAX, 200000);
}

static atomic_int writes;
static snd_pcm_sframes_t silence(const int16_t *samples, snd_pcm_uframes_t frames) { for (unsigned i = 0; i < 2 * frames; ++i) assert(!samples[i]); ++writes; return (snd_pcm_sframes_t)frames; }
static snd_pcm_sframes_t unplugged(const int16_t *samples, snd_pcm_uframes_t frames) { (void)samples; (void)frames; ++writes; return -EPIPE; }
/* The player's thread: the card is always given back, also after it was unplugged. */
static void check_thread(void)
{
    MetronomeState off = { .bpm = 100, .beats_per_bar = 4 };
    dropped = 0;
    metro_worker_update(&off); /* before the start: nothing to tell */
    metro_worker_stop();
    assert(!dropped);
    busy = 1;
    assert(!metro_worker_start("plughw:0,0", "h"));
    no_thread = 1;
    assert(!metro_worker_start("hw:9", "h") && !is_open);
    no_thread = dropped = opened = 0;
    play = silence;
    assert(metro_worker_start("plughw:0,0", "h") && gain == 100);
    assert(!metro_worker_start("plughw:0,0", "h") && opened == 1 && !dropped); /* a volume key: the beat goes on */
    metro_worker_update(&off);
    for (int waited = 0; !writes; ++waited) { assert(waited < 5000); nanosleep(&(struct timespec){ .tv_nsec = 1000000 }, NULL); }
    assert(metro_worker_start("hw:9", "40") && gain == 40 && !strcmp(device, "hw:9") && opened == 2 && dropped == 1);
    assert(!metro_worker_start("hw:9", "70") && gain == 70 && opened == 2); /* the same on a headset, with its volume */
    assert(!metro_worker_start("plughw:0,0", "h") && gain == 70 && opened == 2 && dropped == 1); /* it plays, and the jack may be silent */
    metro_worker_stop();
    assert(!is_open && dropped == 2);
    /* Unplugged, the thread ends by itself, and the next start opens the card again, also under the same name. */
    play = unplugged;
    lost = 1;
    assert(metro_worker_start("hw:9", "h"));
    for (int waited = 0; !metro_worker_start("hw:9", "h"); ++waited) { assert(waited < 5000); nanosleep(&(struct timespec){ .tv_nsec = 1000000 }, NULL); }
    assert(opened == 4 && dropped == 3);
    metro_worker_stop();
    assert(!is_open && dropped == 4);
    lost = 0;
}

int main(void)
{
    unsetenv("LIBASOUND_THREAD_SAFE");
    check_card();
    check_write();
    check_beats();
    check_thread();
    puts("Metronome audio checks passed");
    return 0;
}
