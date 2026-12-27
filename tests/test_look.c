/* SPDX-License-Identifier: GPL-3.0-only */
#include "look.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static Look look;

static void read(const char *config, const char *card, int hour)
{
    memset(&look, 0xaa, sizeof look);
    look_read(&look, config, card, hour * 60);
}

/* The theme's accent as the firmware stores it: the index of its ACCENTS row */
static void accent(int theme, int light, int value)
{
    static const char *const key[] = {"MINIMAL_ACCENT", "CLASSIC_LIGHT_ACCENT", "ACCENT", "CLASSIC_LIGHT_ACCENT"};
    char config[96];
    snprintf(config, sizeof config, "[IPOD]\nTHEME=%d\nLIGHT=%d\n%s=%d\n", theme, light, key[theme], value);
    read(config, "", 12);
}

static void themes(void)
{
    /* No settings, or none that make sense: Minimal, Graphite, dark */
    static const char *const missing[] = {
        "", "THEME=2\n", "[IPOD", "[OTHER]\nTHEME=2\n", "[IPOD]\nTHEME=4\n", "[IPOD]\nTHEME=x\n", "[IPOD]\nTHEME=2x\n",
        "[IPOD]\nTHEME=\n", "[IPOD]\nTHEME=-1\n", "[IPOD]\nTHEME=0002\n", "[IPOD]\nXTHEME=2\n", "[IPOD]\nTHEME\n",
        "[IPOD]\nLIGHT=3\nMINIMAL_ACCENT=11\n", "[IPOD]\nMINIMAL_ACCENT=9\n",
    };
    for (unsigned i = 0; i < sizeof missing / sizeof *missing; ++i) {
        read(missing[i], "", 12);
        assert(look.theme == 0 && !look.classic && !look.light && look.pill && look.hours24);
        assert(look.page == 0 && look.ink == 0xffffff && look.bar == 0);
        assert(look.row == 0x424242 && look.row_line == 0x424242 && look.row_ink == 0xffffff);
        assert(look.rest == 0x2c2c2e && look.quiet == 0x98989d);
        assert(look.lit == 0xd8d8d8 && look.lit_ink == 0x1c1c1c);
        assert(look.bar_h == 30 && look.row_h == 48 && look.tall_h == 64 && look.text_x == 38);
    }
    read(" [IPOD]\r\n  THEME = 2 \r\nLIGHT=1\r\nACCENT=4\r\nROUNDED=1\r\n[SYSSET]\r\nTIME24H=0\r\n", "", 0);
    assert(look.theme == 2 && look.light && look.pill && !look.hours24 && look.row == 0x2a6ad8);

    accent(0, 1, 0); /* Minimal, light */
    assert(look.page == 0xf4f4f4 && look.bar == 0xf4f4f4 && look.ink == 0x161616);
    assert(look.row == 0xbbbbbb && look.row_ink == 0x161616);
    assert(look.lit == 0x383838 && look.lit_ink == 0xffffff);
    assert(look.rest == 0xe9e9ec && look.quiet == 0x6e6e73);
    accent(2, 0, 4); /* Modern */
    assert(look.page == 0 && look.bar == 0 && !look.pill && look.row_line == 0x447cdd);
    assert(look.row == 0x2a6ad8 && look.row_ink == 0xffffff && look.lit == 0x2a6ad8);
    accent(2, 1, 4);
    assert(look.page == 0xf4f4f4 && look.bar == 0xdedede && look.row == 0x2a6ad8);
    for (int theme = 1; theme <= 3; theme += 2) { /* Classic and Classic Modern */
        accent(theme, 0, 9);
        assert(look.classic && look.page == 0 && look.ink == 0xffffff && !look.pill);
        assert(look.bar == 0x1c1c1c && look.bar_line == 0x333333 && look.row == 0x007dde && look.lit == 0x207cde);
        assert(look.bar_h == 26 && look.row_h == 32 && look.tall_h == 52 && look.text_x == 22);
        accent(theme, 1, 9);
        assert(look.page == 0xffffff && look.ink == 0 && look.bar == 0xcecbce && look.bar_line == 0x5a595a);
        assert(look.row == 0x007dde && look.row_ink == 0xffffff && look.lit == 0x207cde);
        read(theme == 1 ? "[IPOD]\nTHEME=1\nROUNDED=1" : "[IPOD]\nTHEME=3\nROUNDED=1", "", 0);
        assert(look.row == 0x007dde && !look.pill); /* no accent stored: Classic Blue */
    }
}

/* WCAG's contrast of two colours, 21 at most; a channel's light is close enough for that without libm. */
static double contrast(unsigned a, unsigned b)
{
    double light[2] = {.05, .05};
    for (int i = 0; i < 6; ++i) {
        double v = ((i < 3 ? a : b) >> (16 - i % 3 * 8) & 255) / 255.;
        light[i / 3] += (const double[]){.2126, .7152, .0722}[i % 3] * v * v * (.8 + .2 * v);
    }
    return light[0] > light[1] ? light[0] / light[1] : light[1] / light[0];
}

static void accents(void)
{
    static const unsigned tone[] = {0x424242, 0xe8123f, 0x13838d, 0x8c732c, 0x2a6ad8, 0xc45400, 0x903868, 0x424242,
                                    0x647f34, 0x2a6ad8, 0xffbbdd};
    static const unsigned red[] = {0xd8d8d8, 0xff1448, 0x30929b, 0x9a8446, 0x447cdd, 0xcb681e, 0x9d4f7a, 0xd8d8d8,
                                   0x778e4c, 0x447cdd, 0xffb6de};
    for (int theme = 0; theme < 4; ++theme)
        for (int light = 0; light < 2; ++light)
            for (int a = 0; a < 11; ++a) {
                accent(theme, light, a);
                bool classic = theme == 1 || theme == 3;
                bool grey = a == 0 || (a == 7 && theme != 0) || (a == 9 && theme != 1 && theme != 3);
                if (classic && (a == 7 || a == 9))
                    assert(look.row == 0x007dde && look.lit == 0x207cde); /* Ivory is not Classic's */
                else if (classic)
                    assert(look.row == tone[a] && look.row_line == tone[a] &&
                           look.lit == (!light || (a != 0 && a != 10) ? red[a] : a ? 0xc96396 : 0x272727));
                else if (a == 7 && theme == 0)
                    assert(look.row == (light ? 0x252527u : 0xeeeeecu));
                else if (grey)
                    assert(look.row == (light ? 0xbbbbbbu : 0x424242u) && look.lit == (light ? 0x383838u : 0xd8d8d8u));
                else
                    assert(look.row == tone[a] && look.lit == tone[a] && look.row_ink == (a == 10 ? 0x171717u : 0xffffffu));
                /* Both lines of the chosen row can be read on it. */
                assert(contrast(look.row, look.row_ink) > 4 && contrast(look.row, look.row_quiet) > 3.2);
            }
    accent(0, 0, 7);
    assert(look.row == 0xeeeeec && look.row_ink == 0x171717 && look.row_quiet == 0x484848 && look.lit == 0xd8d8d8);
    accent(0, 1, 7); /* the card and its ink trade places */
    assert(look.row == 0x252527 && look.row_ink == 0xe0e0e0);
    accent(0, 0, 0); /* the chosen row's second line: grey, but Classic's is its first line's */
    assert(look.row_quiet == 0xaaaaaa);
    accent(0, 1, 0);
    assert(look.row_quiet == 0x606060);
    for (int theme = 0; theme < 4; ++theme) { /* a soft white on a colour, in both halves */
        accent(theme, theme / 2, 4);
        assert(look.row_quiet == (theme % 2 ? 0xffffff : 0xd7e3f7));
    }
    accent(2, 0, 10);
    assert(look.row_quiet == 0x171717);
    accent(1, 1, 9);
    assert(look.row_quiet == 0xffffff);
    accent(1, 0, 10);
    assert(look.row == 0xffbbdd && look.row_ink == 0x171717 && look.lit_ink == 0x1c1c1c);
    accent(1, 1, 10); /* on a white page what is on is a deeper pink */
    assert(look.lit == 0xc96396 && look.lit_ink == 0xffffff);
    accent(0, 0, 0); /* a row's second line */
    assert(look.second == 0x8c8c8c);
    accent(0, 1, 0);
    assert(look.second == 0x7b7b7b);
    accent(2, 1, 0);
    assert(look.second == 0x606060);
    accent(1, 0, 9);
    assert(look.second == 0x949294);
    accent(3, 1, 9);
    assert(look.second == 0x6b6d6b);
}

static void light_auto(void)
{
    for (int hour = 0; hour < 24; ++hour) {
        read("[IPOD]\nLIGHT=2\n", "", hour);
        assert(look.light == (hour >= 7 && hour <= 18));
    }
    /* The owner's own hours, as Q2 Pod reads them: the light minutes of the day, from the first until before the last. */
    static const struct { const char *set; int from, until; } own[] = {
        {"LIGHTFROM=930\nLIGHTUNTIL=1745\n", 570, 1065}, {"LIGHTFROM=0\nLIGHTUNTIL=30\n", 0, 30},
        {"LIGHTFROM=2200\r\nLIGHTUNTIL=0615\r\n", 1320, 375}, {"LIGHTFROM=1200\nLIGHTUNTIL=1200\n", 0, 0},
        {"LIGHTFROM=600\n", 360, 1140}, {"LIGHTUNTIL=2359\n", 420, 1439}, /* one alone: the other is as it was */
        {"LIGHTFROM=960\nLIGHTUNTIL=2400\n", 420, 1140}, {"LIGHTFROM=6:30\nLIGHTUNTIL=20000\n", 420, 1140}, {"LIGHTFROM=\nLIGHTUNTIL=-1\n", 420, 1140},
        {"[Q2POD]\nLIGHTFROM=1000\nLIGHTUNTIL=1100\n", 420, 1140},
    };
    for (unsigned i = 0; i < sizeof own / sizeof *own; ++i)
        for (int minute = 0; minute < 24 * 60; ++minute) {
            char config[96];
            int from = own[i].from, until = own[i].until;
            snprintf(config, sizeof config, "[IPOD]\nLIGHT=2\n%s", own[i].set);
            look_read(&look, config, "", minute);
            assert(look.light == (from <= until ? minute >= from && minute < until : minute >= from || minute < until));
        }
    read("[IPOD]\nLIGHT=1\nLIGHTFROM=930\nLIGHTUNTIL=1000\n", "", 0); /* they are Auto's only */
    assert(look.light);
    read("[IPOD]\nLIGHT=0\nLIGHTFROM=0\nLIGHTUNTIL=2359\n", "", 12);
    assert(!look.light);
}

static void card_theme(void)
{
    static const char aubergine[] = "q2theme 1\nname Aubergine\naccent #c04a8a\ncolor bg #1e1226\nbattery inside\nend\n";
    static const char *const refused[] = {
        "accent #c04a8a\ncolor bg #1e1226\nend\n",               /* no first line */
        "q2theme 2\naccent #c04a8a\ncolor bg #1e1226\nend\n",    /* another format */
        "q2theme 1\naccent #c04a8a\ncolor bg #1e1226\n",         /* cut short */
        "q2theme 1\naccent #c04a8a\ncolor bg #1e1226\nend\nx\n", /* text after its end */
        "q2theme 1\naccent #c04a8\naccent c04a8a\naccent #c04a8a9\ncolor bg #1e122g\n color bg #1e1226\nend\n",
    };
    for (int theme = 0; theme < 3; theme += 2) {
        char config[64];
        snprintf(config, sizeof config, "[IPOD]\nTHEME=%d\nLIGHT=1\n", theme);
        read(config, aubergine, 12);
        assert(!look.light && look.page == 0x1e1226 && look.ink == 0xffffff && look.bar == 0x1e1226);
        assert(look.row == 0xc04a8a && look.row_ink == 0xffffff && look.row_quiet == 0xf3dde9 && look.lit == 0xc04a8a);
        assert(look.row_line == (theme ? 0xc75f98u : 0xc04a8au));
        assert(look.rest == 0x443a4b && look.quiet == 0xa49fa7 && look.second == (theme ? 0xb4b0b6u : 0x99949du)); /* the page's own greys */
        for (unsigned i = 0; i < sizeof refused / sizeof *refused; ++i) {
            read(config, refused[i], 12);
            assert(look.light && look.page == 0xf4f4f4 && look.row == 0xbbbbbb);
        }
        /* A byte order mark, CRLF, the last of two, empty lines after the end; a light page picks the light half */
        read("[IPOD]\nTHEME=2\n", "\xef\xbb\xbfq2theme 1\r\naccent #000000\r\naccent #C04A8A\r\ncolor bg #FFEEDD\r\nend\r\n\r\n", 0);
        assert(look.light && look.page == 0xffeedd && look.bar == 0xffeedd && look.ink == 0x161616 && look.row == 0xc04a8a);
        /* a page alone: the grey row is the page's own */
        read(theme ? "[IPOD]\nTHEME=2\n" : "", "q2theme 1\ncolor bg #1e1226\nend", 0);
        assert(look.row > 0x500000 && look.row_ink == 0xffffff && look.lit == 0xd8d8d8);
        /* a bright accent is darkened until white text reads on it */
        read("", "q2theme 1\naccent #ffff00\nend\n", 0);
        assert(look.row != 0xffff00 && look.row_ink == 0xffffff);
    }
    /* Greys turn over in Light Mode, black to f4 and white to 16; a colour, with more than 16 between its parts, stays. */
    read("[IPOD]\nLIGHT=1\n", "q2theme 1\naccent #404850\nend\n", 12);
    assert(look.row == 0xbdb6af && look.row_ink == 0x161616 && look.lit == 0x383838);
    read("[IPOD]\nLIGHT=1\n", "q2theme 1\naccent #404851\nend\n", 12);
    assert(look.row == 0x404851 && look.row_ink == 0xffffff);
    read("[IPOD]\nTHEME=1\nLIGHT=1\n", aubergine, 12);
    assert(look.page == 0xffffff && look.row == 0x007dde);
    read("[IPOD]\nTHEME=3\n", aubergine, 12);
    assert(look.page == 0 && look.row == 0x007dde);
}

static void popup(void)
{
    static const char *const bad[] = {
        NULL, "", "modern", "modern ", "round 000000 111111 222222 333333 444444 555555",
        "modern 000000 111111 222222 333333 444444", "modern 000000 111111 222222 333333 444444 55555",
        "modern 000000 111111 222222 333333 444444 555555x", "modern 000000,111111 222222 333333 444444 555555",
    };
    Popup p;
    accent(2, 0, 4);
    look_popup(&p, &look, "classic 0000aa 1111aa 2222aa 3333aa 4444aa 5555aa ffffff ffffff");
    assert(p.style == POPUP_CLASSIC && p.box == 0xaa && p.frame == 0x1111aa && p.title == 0x2222aa);
    assert(p.text == 0x3333aa && p.pick == look.row && p.pick_text == 0x5555aa); /* the rows' colour, not a band's */
    look_popup(&p, &look, "minimal 000000 4a4a4a ffffff 8c8c8c ffffff ffffff");
    assert(p.style == POPUP_MINIMAL && p.frame == 0x4a4a4a);
    look_popup(&p, &look, "modern 1c1c1c 3a3a3a ffffff aaaaaa c04a8a ffffff");
    assert(p.style == POPUP_MODERN && p.text == 0xaaaaaa && p.pick == 0xc04a8a && p.pick_text == 0xffffff);
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; ++i) {
        look_popup(&p, &look, bad[i]);
        assert(p.style == POPUP_MODERN && p.box == 0x1c1c1c && p.frame == 0x3a3a3a && p.pick == look.row);
    }
    accent(0, 1, 4);
    look_popup(&p, &look, NULL);
    assert(p.style == POPUP_MINIMAL && p.box == look.page && p.frame == 0xb4b4b4 && p.pick == look.ink);
    accent(1, 1, 9);
    look_popup(&p, &look, NULL);
    assert(p.style == POPUP_CLASSIC && p.box == 0xffffff && p.frame == 0x5a595a && p.pick == 0x007dde);
}

int main(void)
{
    themes();
    accents();
    light_auto();
    card_theme();
    popup();
    puts("Q2 Pod look passed");
    return 0;
}
