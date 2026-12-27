/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef Q2_UTILITY_EXTRA_TOOLS_H
#define Q2_UTILITY_EXTRA_TOOLS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

typedef enum {
    TOOL_POMODORO, TOOL_METRONOME, TOOL_CONVERTER, TOOL_RANDOM,
    TOOL_COUNTDOWN, TOOL_DATE, TOOL_ENGINEERING, TOOL_COUNTER, TOOL_BINARY,
    TOOL_COUNT
} ToolKind;

typedef struct {
    int64_t due_ms, remaining_ms;
    int work_minutes, break_minutes, sessions, phase;
    bool running;
} PomodoroState;

typedef struct {
    int bpm, beats_per_bar;
    int64_t start_ms, last_tap_ms;
    unsigned turns; /* of the tempo by the wheel: start_ms moved with it, and the bar goes on */
    unsigned restarts; /* a new bar requested between two updates of the sound worker */
    bool running, muted;
} MetronomeState;

typedef struct {
    int64_t due_ms, remaining_ms, preset_ms;
    bool running;
} CountdownState;

typedef struct {
    int kind, from, to;
    char entry[24];
    bool fresh;
} ConverterState;

enum { RANDOM_NUMBER, RANDOM_DICE, RANDOM_COIN, RANDOM_KINDS, RANDOM_LIMIT = 9999 };
typedef struct {
    uint32_t seed;
    int kind, lo, hi, result;
    int before[4], before_count; /* the numbers before this one, newest first */
    int dice, face[2];           /* how many are rolled, and what they show */
    bool heads;
    int heads_count, tails_count;
} RandomState;

typedef struct {
    int months, weeks, days;
} DateState;

enum { ENG_OHM, ENG_DIVIDER, ENG_BATTERY, ENG_MODES };
typedef struct {
    int mode, at[ENG_MODES][3]; /* each value's place on its scale */
} EngineeringState;

/* 16 bits, unsigned: results wrap. Operations are worked out in the order they are entered. */
enum { BIN_AND = 20, BIN_OR, BIN_XOR, BIN_NOT, BIN_LEFT, BIN_RIGHT, BIN_ADD, BIN_SUB, BIN_MUL, BIN_DIV,
       BIN_CLEAR, BIN_DELETE, BIN_BASE, BIN_EQUALS }; /* below these, a digit */
typedef struct {
    int base; /* 2, 10 or 16 */
    unsigned value, held;
    int op;       /* waiting for its second number, 0 when none is */
    bool operand; /* value is that number, or the first one */
    bool fresh;   /* the next digit starts a new number */
    bool error;   /* divided by zero */
} BinaryState;

typedef struct {
    int selected, values[4];
    char path[320];
    bool save_error, load_failed, unsaved;
} EventCounterState;

typedef struct {
    PomodoroState pomo;
    MetronomeState metro;
    CountdownState countdown;
    ConverterState converter;
    RandomState random;
    DateState date;
    EngineeringState engineering;
    EventCounterState counter;
    BinaryState binary;
} ExtraTools;

const char *converter_category(const ConverterState *s);
const char *converter_unit(const ConverterState *s, bool target);
/* False when the number cannot be: converter_limit() says why. */
/* A key of the number pad: 4-13 are 0-9, 14 the point, 15 the sign, 16 clears, 17 deletes, 18 is 000; 1 swaps. */
void converter_key(ConverterState *s, int code);
bool converter_result(const ConverterState *s, double *out);
const char *converter_limit(const ConverterState *s);
void extra_init(ExtraTools *tools, const char *task_path);
void extra_enter(ExtraTools *tools, ToolKind kind, int64_t now);
void extra_tick(ExtraTools *tools, int64_t now);

/* Classic metronome geometry (pure, testable, no drawing): the pendulum
 * swings sinusoidally at the beat, and the sliding weight sits on the
 * tempo scale — higher BPM, lower on the rod. Angles are degrees from
 * vertical, positive to the right; the beat ticks as the pendulum
 * crosses the centre (phase 0 and 0.5). */
#define METRO_PENDULUM_MAX_DEG 24.0
/* Zero-based beat index, or -1 when stopped. */
/* Generate a 20 ms decaying stereo PCM click at 48 kHz. */
#define METRO_CLICK_FRAMES 960
void metro_click_pcm(int16_t *stereo, bool accent);
int64_t metro_beat_index(const MetronomeState *m, int64_t now);
/* The wheel's tempo. The beat stays where it is: from the start again at every step, there would be a click for each. */
void metronome_turn(MetronomeState *m, int steps, int64_t now);
double metro_pendulum_angle_deg(int bpm, int64_t elapsed_ms);
double metro_weight_dist(int bpm); /* pivot -> weight, px (40..115) */
int metro_scale_y(int bpm, int pivot_y); /* y of a tempo mark on the face */
/* Pendulum rod direction for an angle in degrees: (sin, cos), so the
 * screen point is pivot + dist * (sx, -cy). No libm. */
void metro_rod_dir(double angle_deg, double *sx, double *cy);
/* Turn a value the wheel sets: Pomodoro's focus and break, Random's ends, Date's months, weeks and days,
 * Engineering's fields, the converter's category, From and To. */
/* Returns the steps applied, excluding any travel past a limit. */
int extra_adjust(ExtraTools *tools, ToolKind kind, int card, int steps);
/* What is set in a tool, as a line of text; false when it has nothing to keep. Read back without
 * its newline, a line that the tool cannot have written changes nothing (false). */
bool extra_write(const ExtraTools *tools, ToolKind kind, char *text, size_t size);
bool extra_read(ExtraTools *tools, ToolKind kind, const char *text);
/* "0 12.5": whether the next key starts a new number, and the one typed. Currency Converter keeps only this. */
bool converter_read(ConverterState *state, const char *text);
/* A session outlives the app: what a file keeps of it, and that read back (false: not one of ours). */
void pomodoro_write(const PomodoroState *s, char *text, size_t size);
bool pomodoro_read(PomodoroState *s, const char *text, int64_t now);
/* The day the Date tool shows, its weekday (0: Sunday) and how many days it is from today. */
int64_t date_result(const DateState *s, const struct tm *today, int *year, int *month, int *day, int *weekday);
/* A field's value in ohms, amperes, volts; the battery's in mAh and mA. */
double engineering_value(const EngineeringState *s, int field);
int engineering_fields(const EngineeringState *s);
/* Writes the counts to the card if they changed; true when it now says otherwise than before whether that works. */
bool extra_save(ExtraTools *tools);
void extra_action(ExtraTools *tools, ToolKind kind, int code, int64_t now,
                  const struct tm *today);
int extra_button_count(ToolKind kind);
const char *extra_button_label(const ExtraTools *tools, ToolKind kind, int button);
void extra_display(const ExtraTools *tools, ToolKind kind, int64_t now,
                   const struct tm *today, char *line1, size_t size1,
                   char *line2, size_t size2, char *line3, size_t size3);
#endif
