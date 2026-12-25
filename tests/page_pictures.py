#!/usr/bin/env python3
"""Lists the tools' pages that look different: page_pictures.py <program before> <program after> <the web page to write>

Both are tests/page_pictures.c, built with the app before and after a change. Prints a list in Markdown, and writes a web page with a
picture of each of these pages in each theme: before on the left, after on the right. A difference is no error: only a program that
fails is."""
import base64
import hashlib
import html
import io
import subprocess
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from PIL import Image

SIZE = 375, 320
MOST = 200  # pictures on the web page: about 5 MB
programs, web = sys.argv[1:3], sys.argv[3]


def pictures(program):
    """The name of each picture (page, theme, place) and its pixels. Its folder has the app's lang/."""
    with subprocess.Popen([Path(program).resolve()], cwd=Path(program).parent, stdout=subprocess.PIPE) as run:
        while line := run.stdout.readline().decode():
            yield tuple(line.rstrip("\n").split("\t")), run.stdout.read(SIZE[0] * SIZE[1] * 4)
    if run.returncode:
        sys.exit(f"{program} ended with {run.returncode}")


def sums(program):
    return {name: hashlib.sha1(pixels).digest() for name, pixels in pictures(program)}


before, after = ThreadPoolExecutor().map(sums, programs)
if not before or not after:
    sys.exit("nothing was drawn")
different = [name for name in before | after if before.get(name) != after.get(name)]
count = Counter(page for page, _, _ in different)
pages = {}  # the themes in which each looks different, and the first place there
for page, theme, place in different:
    pages.setdefault(page, {}).setdefault(theme, (page, theme, place))
# If there are too many: first one theme of each page, not the same one for all, then the next theme of each, up to MOST.
turns = [((at - nth) % len(themes), name) for nth, themes in enumerate(pages.values()) for at, name in enumerate(themes.values())]
sheets = {name: Image.new("RGB", (2 * SIZE[0] + 10, SIZE[1]), "red") for _, name in sorted(turns, key=lambda turn: turn[0])[:MOST]}
for side, program in enumerate(programs if sheets else []):
    for name, pixels in pictures(program):
        if name in sheets:
            picture = Image.frombytes("RGB", SIZE[::-1], pixels, "raw", "BGRX").transpose(Image.Transpose.ROTATE_90)  # upright in memory
            sheets[name].paste(picture, (side * (SIZE[0] + 10), 0))
some = f"The web page has {len(sheets)} of the {len(turns)} pictures, from {len({page for page, _, _ in sheets})} of these pages."
if len(sheets) == len(turns):
    some = ""
if sheets:
    with open(web, "w", encoding="utf-8") as out:
        out.write(f"""<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Page pictures</title>
<style>body {{ font-family: sans-serif }} figure {{ display: inline-block; margin: 0 1em 1em 0 }} img {{ max-width: 100% }}</style>
<h1>{len(pages)} pages look different</h1><p>Left: before. Right: after. {some}</p>
""")
        for page, themes in pages.items():
            shown = {theme: sheets[name] for theme, name in themes.items() if name in sheets}
            out.write(f"<h2>{html.escape(page)}</h2>\n" if shown else "")
            for theme, sheet in shown.items():
                png = io.BytesIO()
                sheet.save(png, "PNG")
                out.write(f'<figure><figcaption>{html.escape(theme)}</figcaption><img alt="before and after" '
                          f'src="data:image/png;base64,{base64.b64encode(png.getvalue()).decode()}"></figure>\n')

print(f"## {len(count)} of {len({page for page, _, _ in before | after})} pages look different\n")
if some:
    print(some + "\n")
if count:
    print("| Page | Pictures | Themes |\n| --- | --- | --- |")
for page in count:
    themes, to, languages = ", ".join(pages[page]).partition(" in ")
    print(f"| {page} | {count[page]} | {themes}{to}{languages.replace('Modern light in ', '')} |")
