#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compiles lang/<code>.tsv into lang/<code>.q2l for q2_lang.c.

    langpack.py build [code ...]   writes the .q2l files (needs Pillow with Raqm, and the fonts;
                                   arabic-reshaper and python-bidi for Arabic)
    langpack.py check              every language has every text, its printf conversions are the
                                   English's, and its .q2l files are current and hold those
                                   texts, which no diff shows (needs nothing; the letters'
                                   pictures and, in Arabic, their order are not compared)

A table is Q2 Pod's own language format: "# <name>", then key<TAB>English<TAB>translation.
lang/pack.json: the font ("face": a file here, or a system font) and the sizes, largest first:
[the app's name for it, the row its baseline is on, the height of its capitals]; "extra": signs the
app puts between texts. lang/<code>.menu.q2l has the texts without glyphs, for rows Q2 Pod draws.

.q2l, little endian: "Q2L2", u16 texts, u8 sizes, u8 0; per text u32 English, u32 translation
(offsets of NUL-ended UTF-8, sorted by the English); per size u8 name, u8 baseline, u8 capitals,
u8 0, u16 glyphs, u16 0, u32 offset of its glyphs; a glyph is u16 code, u8 w, h, i8 left, top (from
the line's top), u8 advance, u8 0, u32 offset of its 4-bit pixels, sorted by code. The last 8 bytes
are a hash of the table and pack.json. ASCII is in ascii.q2l alone. A letter with marks on it (Thai)
is one glyph, at a private-use code; Arabic is joined and put in visual order here."""
import hashlib, json, os, re, struct, sys, unicodedata

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
LANG = os.path.join(ROOT, 'lang')
PACK = json.load(open(os.path.join(LANG, 'pack.json'), encoding='utf-8'))
CJK = '/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc'
FONTS = {'ja': (CJK, 0), 'ko': (CJK, 1), 'zh_CN': (CJK, 2), 'zh_HK': (CJK, 4),
         'th': ('/usr/share/fonts/opentype/tlwg/Loma.otf', 0),
         'ar': ('/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', 0)}
PATH = re.compile(r'\.?[A-Za-z0-9_]*[./][A-Za-z0-9_./<>-]*[A-Za-z0-9>/]')   # a file's name or path: left to right, dot first
SPEC = re.compile(r'%(?:%|(\d\$)?([-+ #0-9.hlzjt]*[diouxXeEfFgGaAcsp]))')


def codes():
    return sorted(f[:-4] for f in os.listdir(LANG) if f.endswith('.tsv'))


def table(code):
    out = {}
    for line in open(os.path.join(LANG, code + '.tsv'), encoding='utf-8').read().splitlines()[1:]:
        _, english, translation = line.split('\t')
        out[english] = unicodedata.normalize('NFC', translation)
    return out


def stamp(code):
    h = hashlib.sha256()
    for name in ([code + '.tsv'] if code != 'ascii' else []) + ['pack.json']:
        h.update(open(os.path.join(LANG, name), 'rb').read().replace(b'\r', b''))
    return h.digest()[:8]


def specs(text):
    found = [m for m in SPEC.finditer(text) if m.group(0) != '%%']
    if any(m.group(1) for m in found):
        found.sort(key=lambda m: m.group(1) or '')
    return [m.group(2) for m in found]


def clusters(text):
    out = []
    for ch in text:
        if out and (unicodedata.category(ch) == 'Mn' or ch == '\u0e33'):
            out[-1] += ch
        else:
            out.append(ch)
    return out


def visual(text):
    """Arabic joined and in the order it is drawn, its conversions kept whole (and numbered when
    their order changes)."""
    import arabic_reshaper
    from bidi.algorithm import get_display
    if not any(unicodedata.bidirectional(c) == 'AL' for c in text):
        return text   # a path, a name, a number: nothing to turn round
    held, paths = [], []

    def keep(m):
        paths.append(m.group(0))
        return chr(0xf700 + len(paths) - 1)

    def hold(m):
        held.append(m.group(0))
        return chr(0xf800 + len(held) - 1)
    out = get_display(arabic_reshaper.reshape(PATH.sub(keep, SPEC.sub(hold, text))), base_dir='R')
    order = [ord(c) - 0xf800 for c in out if 0xf800 <= ord(c) < 0xf800 + len(held) and held[ord(c) - 0xf800] != '%%']
    numbers = {i: n + 1 for n, i in enumerate(sorted(order))}
    swap = order != sorted(order) and not any(re.match(r'%\d\$', spec) for spec in held)   # numbered already
    for i, spec in enumerate(held):
        out = out.replace(chr(0xf800 + i), f'%{numbers[i]}${spec[1:]}' if swap and spec != '%%' else spec)
    for i, path in enumerate(paths):
        out = out.replace(chr(0xf700 + i), path)
    return out


def face(path, index, cap):
    """The size of the font whose H is cap px tall (for CJK, characters to go with it)."""
    from PIL import ImageFont
    def at(px):
        f = ImageFont.truetype(path, px, index=index, layout_engine=ImageFont.Layout.RAQM)
        if PACK.get('weight') and path.endswith(PACK['face']):
            f.set_variation_by_axes([PACK['weight']])
        return f
    if path == CJK:
        return at(max(9, round(cap * 1.36)))
    for px in range(6, 80):
        f = at(px)
        box = f.getbbox('H')
        if box[3] - box[1] >= cap:
            return f


def compile_pack(code, lines, letters):
    """lines: (English, text); letters: code -> what to draw."""
    from PIL import Image, ImageDraw
    own = PACK['face'] if os.path.isabs(PACK['face']) else os.path.join(ROOT, PACK['face'])
    path, index = FONTS.get(code, (own, 0))
    sizes = PACK['sizes']
    head = 8 + 8 * len(lines) + 12 * len(sizes)
    blob, offsets, table_ = bytearray(), [], []
    for pair in lines:
        for s in pair:
            offsets.append(head + len(blob))
            blob += s.encode() + b'\0'
    for name, base, cap in sizes:
        main, latin = face(path, index, cap), face(own, 0, cap)
        down = (1 if cap > 8 else 0) if path == CJK else 0
        glyphs = []
        for ch, s in sorted(letters.items()):
            font = latin if all(ord(c) < 0x2000 and unicodedata.name(c, '').startswith(('LATIN', 'CYRILLIC'))
                                for c in s) or ord(s[0]) < 0x250 else main
            shift = down if font is main else 0
            advance = round(font.getlength(s))
            canvas = Image.new('L', (int(font.getlength(s)) + 60, 120))
            ImageDraw.Draw(canvas).text((30, 60), s, font=font, fill=255, anchor='ls')
            box = canvas.getbbox()
            if not box:
                if s.strip():
                    sys.exit(f'{code}: no {s!r} in the font')
                glyphs.append((ch, 0, 0, 0, 0, advance, b''))
                continue
            im = canvas.crop(box)
            v = [p * 15 // 255 for p in im.tobytes()] + [0]
            glyphs.append((ch, im.width, im.height, box[0] - 30, base + 1 + box[1] - 60 + shift, advance,
                           bytes(v[i] | v[i + 1] << 4 for i in range(0, len(v) - 1, 2))))
        first = head + len(blob)
        after, records, pixels = first + 12 * len(glyphs), bytearray(), bytearray()
        for ch, w, h, left, top, advance, packed in glyphs:
            records += struct.pack('<HBBbbBBI', ord(ch), w, h, left, top, advance, 0, after + len(pixels))
            pixels += packed
        table_.append(struct.pack('<BBBBHHI', name, base, cap, 0, len(glyphs), 0, first))
        blob += records + pixels
    out = struct.pack('<4sHBB', b'Q2L2', len(lines), len(sizes), 0)
    out += b''.join(struct.pack('<I', o) for o in offsets) + b''.join(table_) + bytes(blob) + stamp(code)
    open(os.path.join(LANG, code + '.q2l'), 'wb').write(out)


def drawn(code):
    """A language's lines as they are drawn, and the letters they need."""
    private, lines, letters = {}, [], {}
    for english, text in sorted(table(code).items(), key=lambda p: p[0].encode()):
        if code == 'ar':
            text = visual(text)
        line = ''
        for c in clusters(text):
            one = c if len(c) == 1 and ord(c) < 0x10000 else private.setdefault(c, chr(0xe000 + len(private)))
            line += one
            if ord(one) > 126:
                letters[one] = c
        lines.append((english, line))
    # Signs the app puts between texts, and letters that older Romanian titles have for ș and ț.
    for ch in PACK.get('extra', '') + ('ŞşŢţ' if code == 'ro' else ''):
        letters.setdefault(ch, ch)
    return lines, letters


def build(code):
    if code == 'ascii':
        return compile_pack(code, [], {chr(c): chr(c) for c in range(32, 127)})
    compile_pack(code, *drawn(code))
    open(os.path.join(LANG, code + '.menu.q2l'), 'wb').write(menu(code))


def menu(code):
    """The same texts for rows the firmware draws, which shapes and orders them itself: no glyphs."""
    lines = sorted(table(code).items(), key=lambda p: p[0].encode())
    head, blob, offsets = 8 + 8 * len(lines) + 12, bytearray(), []
    for pair in lines:
        for text in pair:
            offsets.append(head + len(blob))
            blob += text.encode() + b'\0'
    out = struct.pack('<4sHBB', b'Q2L2', len(lines), 1, 0) + b''.join(struct.pack('<I', o) for o in offsets)
    return out + struct.pack('<BBBBHHI', 1, 0, 0, 0, 0, 0, head) + bytes(blob) + stamp(code)


def texts(data):
    """The (English, translation) pairs of a compiled file."""
    at = struct.unpack_from(f'<{2 * struct.unpack_from("<H", data, 4)[0]}I', data, 8)
    ends = [data.index(b'\0', start) for start in at]
    if sum(ends) - sum(at) > len(data):   # texts inside each other: a copy of each could take all the memory there is
        raise ValueError
    found = [data[start:end].decode() for start, end in zip(at, ends)]
    return list(zip(found[::2], found[1::2]))


def unordered(lines):
    """Joining Arabic and turning it round needs the two modules: without them, the letters of each line."""
    def letters(text):
        text = unicodedata.normalize('NFKC', re.sub(r'%\d\$', '%', text))
        return sorted(c for c in text if unicodedata.category(c) != 'Mn' and c != '\u0640')
    return [(english, letters(text)) for english, text in lines]


def faithful(code, data):
    """Whether a compiled file, its stamp aside, says what its table does."""
    try:
        if code.endswith('.menu'):
            return data == menu(code.removesuffix('.menu'))
        if code == 'ar':
            return unordered(texts(data)) == unordered(sorted(table(code).items(), key=lambda p: p[0].encode()))
        return texts(data) == ([] if code == 'ascii' else drawn(code)[0])
    except (ValueError, struct.error):   # damaged
        return False


def check():
    bad, english = 0, None
    for code in codes():
        t = table(code)
        english = english or (code, set(t))
        for text in sorted(set(t) ^ english[1]):
            bad = 1
            print(f'{code}: {text!r} is in only one of {code} and {english[0]}')
        for text, translation in t.items():
            if not translation or specs(text) != specs(translation):
                bad = 1
                print(f'{code}: {text!r}: {translation!r} has other conversions')
    compiled = codes() + ['ascii'] + [c + '.menu' for c in codes()]
    for code in compiled:
        path = os.path.join(LANG, code + '.q2l')
        data = open(path, 'rb').read(1 << 20) if os.path.exists(path) else b''   # the app takes 768 KB at most
        if data[-8:] != stamp(code.removesuffix('.menu')) or not faithful(code, data):
            bad = 1
            print(f'{code}: run tools/langpack.py build')
    for name in sorted(os.listdir(LANG)):   # every .q2l goes on the card
        if name.endswith('.q2l') and name[:-4] not in compiled:
            bad = 1
            print(f'{name}: no table')
    print(f'{len(codes())} languages, {len(english[1])} texts')
    return bad


def lengths():
    """In three places the app writes numbers behind a text, in buffers with room for 127 bytes of it. Compiled, a text can
    have more bytes than in its table."""
    bad = 0
    for name in sorted(f for f in os.listdir(LANG) if f.endswith('.q2l')):
        data = open(os.path.join(LANG, name), 'rb').read()
        try:
            at = struct.unpack_from(f'<{2 * struct.unpack_from("<H", data, 4)[0]}I', data, 8)
            sizes = [data.index(b'\0', start) - start for start in at]
        except (ValueError, struct.error):   # damaged: nothing to measure
            continue
        for i in range(0, len(at), 2):
            size = max(sizes[i:i + 2])
            if size > 127:
                bad = 1
                english = data[at[i]:at[i] + min(sizes[i], 200)].decode(errors='replace')
                print(f'{name[:-4]}: {english!r}: {size} bytes compiled, 127 at most')
    return bad


if __name__ == '__main__':
    if sys.argv[1:2] == ['build']:
        for name in sys.argv[2:] or codes() + ['ascii']:
            build(name)
    sys.exit(check() | lengths())
