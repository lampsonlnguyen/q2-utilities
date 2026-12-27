/* SPDX-License-Identifier: GPL-3.0-only
 * The firmware's own rules and colours, from DiamondBond/q2-pod: patch/theme_engine.c (the settings,
 * Light Mode's flip), patch/card_theme.c, patch/flat.c, patch/games.c (Q2_POPUP), patch/offsets.inc
 * and assets/themes. Where Classic paints a gloss, this keeps one flat colour of it. */
#include "look.h"

#include <string.h>

enum { GRAPHITE = 0, IVORY = 7, CLASSIC_BLUE = 9, ACCENTS = 11 };

/* patch/offsets.inc ACCENTS: the chosen row, the red tone (what is on) and the same on a light page,
 * the chosen row's first line */
static const uint32_t accents[ACCENTS][4] = {
    {0x424242, 0xd8d8d8, 0xd8d8d8, 0x555555}, /* Graphite */
    {0xe8123f, 0xff1448, 0xff1448, 0xeb2f56}, /* Crimson */
    {0x13838d, 0x30929b, 0x30929b, 0x30929b}, /* Tidal */
    {0x8c732c, 0x9a8446, 0x9a8446, 0x9a8446}, /* Champagne */
    {0x2a6ad8, 0x447cdd, 0x447cdd, 0x447cdd}, /* Cobalt */
    {0xc45400, 0xcb681e, 0xcb681e, 0xcb681e}, /* Tangerine */
    {0x903868, 0x9d4f7a, 0x9d4f7a, 0x9d4f7a}, /* Plum */
    {0x424242, 0xd8d8d8, 0xd8d8d8, 0x555555}, /* Ivory: its card is IVORY_CARD */
    {0x647f34, 0x778e4c, 0x778e4c, 0x778e4c}, /* Green */
    {0x007dde, 0x207cde, 0x207cde, 0x207cde}, /* Classic Blue: Classic's alone, its band drawn flat */
    {0xffbbdd, 0xffb6de, 0xc96396, 0xffbbdd}, /* Pink */
};
enum {
    IVORY_CARD = 0xeeeeec,
    SILVER = 0xd8d8d8,
    DARK_INK = 0x171717, /* on a pale accent */
    WHITE = 0xffffff
};

int look_value(const char *config, const char *section, const char *key, int n, int def)
{
    size_t s = strlen(section), k = strlen(key);
    bool in = false;
    for (const char *p = config; *p; p += strcspn(p, "\n"), p += *p == '\n') {
        p += strspn(p, " \t");
        if (*p == '[')
            in = !strncmp(p + 1, section, s) && p[s + 1] == ']';
        if (!in || strncmp(p, key, k))
            continue;
        const char *v = p + k + strspn(p + k, " \t");
        if (*v++ != '=')
            continue;
        v += strspn(v, " \t");
        int value = 0, digits = 0;
        for (; digits < (n > 1000 ? 4 : 3) && *v >= '0' && *v <= '9'; ++digits)
            value = value * 10 + *v++ - '0';
        v += strspn(v, " \t\r");
        return digits && (!*v || *v == '\n') && value < n ? value : def;
    }
    return def;
}

static int channel(uint32_t c, int shift) { return (int)(c >> shift & 255); }

static bool neutral(uint32_t c)
{
    int low = 255, high = 0;
    for (int s = 0; s < 24; s += 8) {
        int v = channel(c, s);
        low = v < low ? v : low;
        high = v > high ? v : high;
    }
    return high - low <= 16;
}

/* Light Mode's flip, on a card theme's page too: a neutral colour's black becomes the page and its
 * white the ink; any other hue stays. */
static uint32_t flip(uint32_t c, uint32_t page, uint32_t ink)
{
    if (!neutral(c))
        return c;
    uint32_t out = 0;
    for (int s = 0; s < 24; s += 8)
        out |= (uint32_t)(channel(page, s) + channel(c, s) * (channel(ink, s) - channel(page, s)) / 255) << s;
    return out;
}

static uint32_t mix(uint32_t from, uint32_t to, int part, int whole)
{
    uint32_t out = 0;
    for (int s = 0; s < 24; s += 8)
        out |= (uint32_t)((channel(from, s) * (whole - part) + channel(to, s) * part) / whole) << s;
    return out;
}

static int luma(uint32_t c)
{
    return (channel(c, 16) * 299 + channel(c, 8) * 587 + channel(c, 0) * 114) / 1000;
}

/* A colour so bright that dark text goes on it */
static bool bright(uint32_t c) { return luma(c) > 160; }

/* c stepped toward black or white until its luminance is at most, or at least, limit/10000 */
static uint32_t readable(uint32_t c, uint32_t to, uint32_t limit)
{
    for (;;) {
        uint32_t lum = 0;
        for (int k = 0; k < 3; ++k) {
            uint32_t v = (uint32_t)channel(c, 16 - 8 * k);
            lum += (const uint32_t[]){2126, 7152, 722}[k] * (v * v * (1020 + v) / 1275);
        }
        if (to ? lum >= limit * 255 * 255 : lum <= limit * 255 * 255)
            return c;
        c = mix(c, to, 1, 16);
    }
}

static int hex(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* RRGGBB at p into *out: past it, or NULL */
static const char *colour(const char *p, uint32_t *out)
{
    uint32_t v = 0;
    for (int i = 0; i < 6; ++i, ++p) {
        int d = hex(*p);
        if (d < 0)
            return NULL;
        v = v << 4 | (uint32_t)d;
    }
    *out = v;
    return p;
}

static bool line_end(const char *p) { return p[*p == '\r'] == '\n'; }

/* A card theme's accent and page colour, -1 for one it does not set. A file without its first and
 * last lines is refused whole, as the firmware refuses it. */
static void card_read(const char *p, int64_t *accent, int64_t *page)
{
    *accent = *page = -1;
    if (!strncmp(p, "\xef\xbb\xbf", 3))
        p += 3;
    if (strncmp(p, "q2theme 1", 9) || !line_end(p + 9))
        return;
    size_t n = strlen(p);
    while (n && (p[n - 1] == '\n' || (p[n - 1] == '\r' && p[n] != '\r')))
        --n;
    if (n < 4 || strncmp(p + n - 4, "\nend", 4))
        return;
    for (; *p; p += strcspn(p, "\n"), p += *p == '\n') {
        uint32_t c;
        const char *end;
        if (!strncmp(p, "accent #", 8) && (end = colour(p + 8, &c)) && line_end(end))
            *accent = c;
        if (!strncmp(p, "color bg #", 10) && (end = colour(p + 10, &c)) && line_end(end))
            *page = c;
    }
}

/* A time under [IPOD], the clock's digits (1930; 0 is midnight), as a minute of the day. */
static int time_of(const char *config, const char *key, int def)
{
    int t = look_value(config, "IPOD", key, 2400, def);
    if (t % 100 > 59)
        t = def;
    return t / 100 * 60 + t % 100;
}

void look_read(Look *look, const char *config, const char *card, int minute)
{
    static const struct { const char *key; unsigned offered; int def; } accent_of[] = {
        {"MINIMAL_ACCENT", 0x5ff, GRAPHITE},             /* all but Classic Blue */
        {"CLASSIC_LIGHT_ACCENT", 0x77f, CLASSIC_BLUE},   /* all but Ivory */
        {"ACCENT", 0x57f, GRAPHITE},                     /* neither */
        {"CLASSIC_LIGHT_ACCENT", 0x77f, CLASSIC_BLUE},
    };
    int theme = look_value(config, "IPOD", "THEME", 4, 0);
    bool classic = theme == 1 || theme == 3;
    int a = look_value(config, "IPOD", accent_of[theme].key, ACCENTS, accent_of[theme].def);
    if (!(accent_of[theme].offered >> a & 1))
        a = accent_of[theme].def;
    int mode = look_value(config, "IPOD", "LIGHT", 3, 0);
    /* Auto (patch/nightshift.c auto_within): over midnight when it ends before it starts, never when both are the same. */
    int from = time_of(config, "LIGHTFROM", 700), until = time_of(config, "LIGHTUNTIL", 1900);
    bool day = from < until ? minute >= from && minute < until : from > until && (minute >= from || minute < until);
    bool light = mode == 1 || (mode == 2 && day);

    uint32_t tone = accents[a][0], red = accents[a][light ? 2 : 1], line = accents[a][3];
    uint32_t page = !light ? 0 : classic ? WHITE : 0xf4f4f4;
    int64_t card_accent = -1, card_page = -1;
    if (!classic)
        card_read(card, &card_accent, &card_page);
    if (card_accent >= 0) {
        a = GRAPHITE; /* no Ivory card */
        tone = readable((uint32_t)card_accent, 0, 2900);
        line = mix(tone, WHITE, 12, 100);
        red = neutral(line) ? SILVER : line;
    }
    if (card_page >= 0) {
        light = luma((uint32_t)card_page) >= 125;
        page = readable((uint32_t)card_page, light ? WHITE : 0, light ? 5830 : 700);
    }
    uint32_t ink = !light ? WHITE : classic ? 0 : 0x161616;
    bool flipped = light || card_page >= 0;

    *look = (Look){
        .theme = theme, .classic = classic, .light = light,
        .hours24 = look_value(config, "SYSSET", "TIME24H", 2, 1),
        .pill = !classic && look_value(config, "IPOD", "ROUNDED", 2, theme == 0),
        .bar_h = classic ? 26 : 30, .row_h = classic ? 32 : 48, .tall_h = classic ? 52 : 64,
        .list_end = classic ? 290 : 300, .text_x = classic ? 22 : 38,
        .page = page, .ink = ink,
        .quiet = light ? 0x6e6e73 : 0x98989d, .rest = light ? 0xe9e9ec : 0x2c2c2e,
        .second = classic ? 0x949294 : theme == 2 ? 0xaaaaaa : 0x8c8c8c,
        .bar = page, .bar_line = page,
    };
    if (classic) {
        /* the middle of the light half's bar, and the dark half's */
        look->bar = light ? 0xcecbce : 0x1c1c1c;
        look->bar_line = light ? 0x5a595a : 0x333333;
        look->row = look->row_line = tone;
        look->row_ink = look->row_quiet = bright(tone) ? DARK_INK : WHITE;
        look->lit = red;
    } else {
        if (theme == 2 && light && card_page < 0)
            look->bar = look->bar_line = 0xdedede;
        bool ivory = a == IVORY;
        look->row = ivory ? IVORY_CARD : tone;
        look->row_line = theme == 2 ? line : look->row; /* Modern's bar starts on a lighter line */
        look->row_ink = ivory || bright(tone) ? DARK_INK : neutral(tone) ? ink : WHITE;
        /* On a coloured row Q2 Pod's Modern has a soft white. So has Minimal here: Q2 Pod's grey is hard to read on one. */
        look->row_quiet = ivory ? 0x484848 : bright(tone) ? DARK_INK : neutral(tone) ? 0xaaaaaa : mix(WHITE, tone, 3, 16);
        if (flipped) {
            look->row = flip(look->row, page, ink);
            look->row_line = flip(look->row_line, page, ink);
            if (ivory)
                look->row_ink = flip(DARK_INK, page, ink);
            if (ivory || neutral(tone))
                look->row_quiet = flip(look->row_quiet, page, ink);
        }
        look->lit = neutral(tone) ? red : tone;
    }
    if (flipped)
        look->second = flip(look->second, page, ink);
    if (card_page >= 0) {
        look->quiet = flip(0x989898, page, ink);
        look->rest = flip(0x2c2c2c, page, ink);
    }
    if (light)
        look->lit = flip(look->lit, page, ink);
    look->lit_ink = bright(look->lit) ? 0x1c1c1c : WHITE;
}

void look_popup(Popup *popup, const Look *look, const char *value)
{
    static const char *const styles[] = {"minimal ", "modern ", "classic "};
    for (int style = 0; value && style < 3; ++style) {
        size_t n = strlen(styles[style]);
        if (strncmp(value, styles[style], n))
            continue;
        uint32_t c[6];
        const char *p = value + n;
        int i = 0;
        while (i < 6 && (p = colour(p, &c[i])) && (++i == 6 || *p++ == ' ')) {}
        if (i < 6 || (*p && *p != ' '))
            break;
        *popup = (Popup){style, c[0], c[1], c[2], c[3], c[4], c[5]};
        if (style == POPUP_CLASSIC) /* sent for a band: here the rows' one colour */
            popup->pick = look->row;
        return;
    }
    uint32_t page = look->page, ink = look->ink;
    *popup = look->classic ? (Popup){POPUP_CLASSIC, page, look->bar_line, ink, ink, look->row, look->row_ink}
           : look->theme == 2 ? (Popup){POPUP_MODERN, flip(0x1c1c1c, page, ink), flip(0x3a3a3a, page, ink), ink,
                                        flip(0xaaaaaa, page, ink), look->row, look->row_ink}
                              : (Popup){POPUP_MINIMAL, page, flip(0x4a4a4a, page, ink), ink,
                                        flip(0x8c8c8c, page, ink), ink, ink};
}
