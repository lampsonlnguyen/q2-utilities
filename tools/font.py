#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Write src/font.h: Q2 Pod's faces at the sizes Utilities draws, four bits of coverage a pixel.

    tools/font.py LiberationSans-Regular.ttf LiberationSans-Bold.ttf texgyreheros-bold.otf

Liberation Sans stands for the stock face, which is Arial (the same widths). Run it when a size or a
face changes: the build needs no Python for it. Every cell is centred on its capitals, so text
centred in a box looks centred."""
import pathlib
import sys
from PIL import Image, ImageDraw, ImageFont

SS = 8  # drawn this much larger and averaged down: no hinting, as the firmware's text
# on the codes below the space
EXTRA = {'MICRO': '\u00b5', 'OMEGA': '\u03a9', 'ELLIPSIS': '\u2026', 'DIVIDE': '\u00f7', 'TIMES': '\u00d7', 'MINUS': '\u2212', 'DOT': '\u00b7'}
TEXT = ''.join(EXTRA.values()) + ''.join(map(chr, range(32, 127)))
DIGITS = './0123456789:'
REGULAR, BOLD, HEROS = sys.argv[1:4]
FACES = (('r14', REGULAR, 14, TEXT), ('r15', REGULAR, 15.4, TEXT), ('r17', REGULAR, 17, TEXT),
         ('r18', REGULAR, 18, TEXT), ('r28', REGULAR, 28, TEXT), ('b18', BOLD, 18, TEXT),
         ('h15', HEROS, 14.7, TEXT), ('h16', HEROS, 16.05, TEXT), ('h19', HEROS, 19, TEXT), ('h26', HEROS, 26, TEXT),
         ('rd', REGULAR, 64, DIGITS), ('hd', HEROS, 64, DIGITS))


def face(name, path, em, chars):
    font = ImageFont.truetype(path, em * SS)
    cap = -font.getbbox('H', anchor='ls')[1] / SS
    height = round(cap) + 2 if chars is DIGITS else round(em * 1.2)
    base = round((height + cap) / 2)
    advance, offset, pixels = [], [], bytearray()
    for c in chars:
        w = round(font.getlength(c) / SS) + 2  # a pixel of room each side, for what overhangs
        big = Image.new('L', (w * SS, height * SS))
        ImageDraw.Draw(big).text((SS, base * SS), c, font=font, fill=255, anchor='ls')
        cover = [(v * 15 + 127) // 255 for v in big.resize((w, height), Image.Resampling.BOX).tobytes()]
        cover += [0] * (len(cover) % 2)
        advance.append(w - 2), offset.append(len(pixels))
        pixels += bytes(a | b << 4 for a, b in zip(cover[::2], cover[1::2]))
    yield f'static const unsigned char {name}_adv[] = {{{",".join(map(str, advance))}}};'
    yield f'static const unsigned short {name}_off[] = {{{",".join(map(str, offset))}}};'
    yield f'static const unsigned char {name}_px[] = {{'
    for i in range(0, len(pixels), 48):
        yield ','.join(map(str, pixels[i:i + 48])) + ','
    yield '};'
    first = ord('.') if chars is DIGITS else ord(' ') - len(EXTRA)
    yield f'#define FACE_{name.upper()} {{{first}, {first + len(chars) - 1}, {height}, {name}_adv, {name}_off, {name}_px}}'


out = ['/* tools/font.py: Liberation Sans and Liberation Sans Bold (SIL OFL 1.1) and TeX Gyre Heros Bold',
       ' * (GUST Font License). Two pixels a byte, the left one in the low half. r, b and h are the faces,',
       ' * then the size; rd and hd hold only "." to ":". A glyph is drawn a pixel left of its place. */',
       'typedef struct {', '    unsigned char first, last;', '    int height;',
       '    const unsigned char *advance;', '    const unsigned short *offset;', '    const unsigned char *pixels;', '} Face;']
out += [f'#define GLYPH_{name} "\\{32 - len(EXTRA) + i:03o}"' for i, name in enumerate(EXTRA)]
for row in FACES:
    out += face(*row)
pathlib.Path(__file__).parent.parent.joinpath('src/font.h').write_text('\n'.join(out) + '\n')
