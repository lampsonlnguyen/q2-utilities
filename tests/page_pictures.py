#!/usr/bin/env python3
"""Lists the tools' pages that look different: page_pictures.py <program before> <program after> <folder for the pictures>

Both are tests/page_pictures.c, built with the app before and after a change. Prints a list in Markdown, and saves each of these
pages once a theme: before on the left, after on the right. A difference is no error: only a program that fails is."""
import hashlib
import subprocess
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from PIL import Image

SIZE = 375, 320
programs, folder = sys.argv[1:3], Path(sys.argv[3])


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
first = {}  # of each page and theme
for name in different:
    first.setdefault(name[:2], name)
sheets = {name: Image.new("RGB", (2 * SIZE[0] + 10, SIZE[1]), "red") for name in first.values()}
for side, program in enumerate(programs if sheets else []):
    for name, pixels in pictures(program):
        if name in sheets:
            picture = Image.frombytes("RGB", SIZE[::-1], pixels, "raw", "BGRX").transpose(Image.Transpose.ROTATE_90)  # upright in memory
            sheets[name].paste(picture, (side * (SIZE[0] + 10), 0))
folder.mkdir(parents=True, exist_ok=True)
for (page, theme, _), sheet in sheets.items():
    sheet.save(folder / f"{page}, {theme}.png")

print(f"## {len(count)} of {len({page for page, _, _ in before | after})} pages look different\n")
if count:
    print("| Page | Pictures | Themes |\n| --- | --- | --- |")
for page in count:
    themes, to, languages = ", ".join(theme for at, theme in first if at == page).partition(" in ")
    print(f"| {page} | {count[page]} | {themes}{to}{languages.replace('Modern light in ', '')} |")
