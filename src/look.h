/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef UTILITIES_LOOK_H
#define UTILITIES_LOOK_H
#include <stdbool.h>
#include <stdint.h>

#define LOOK_CONFIG "/mnt/data/config.ini"
#define LOOK_CARD "/mnt/data/q2pod-theme"

/* Q2 Pod's look as the firmware's settings give it, its colours final for the half (dark or light)
 * they are drawn in: 0xRRGGBB, flat. */
typedef struct {
    int theme;    /* 0 Minimal, 1 Classic, 2 Modern, 3 Classic Modern */
    bool classic; /* Classic or Classic Modern */
    bool light, hours24;
    bool pill;         /* the chosen row is a pill (Rounded Corners), else the full width */
    int bar_h;         /* the title bar */
    int row_h, tall_h; /* a row of one line, and of two */
    int list_end;      /* where the last whole row of a list ends */
    int text_x;        /* a row's text */
    uint32_t page, ink, quiet; /* quiet: captions */
    uint32_t second;           /* a row's second line */
    uint32_t rest, lit, lit_ink; /* a control at rest; the one that is on, and its text */
    uint32_t bar, bar_line;      /* bar_line: its last row */
    uint32_t row, row_line, row_ink, row_quiet; /* the chosen row, its first line, its text, its second line */
} Look;

/* Q2 Pod's pop-up, from the Q2_POPUP it starts a screen with; without one, the same made from the look. */
typedef struct {
    enum { POPUP_MINIMAL, POPUP_MODERN, POPUP_CLASSIC } style;
    uint32_t box, frame, title, text, pick, pick_text;
} Popup;

/* key's value under [section] in config.ini's text: a whole number below n, of at most three digits
 * (four when n is over 1000), else def. */
int look_value(const char *config, const char *section, const char *key, int n, int def);
/* The look from config.ini's text, the card theme's copy (either may be empty) and the local
 * minute of the day. */
void look_read(Look *look, const char *config, const char *card, int minute);
void look_popup(Popup *popup, const Look *look, const char *value);
#endif
