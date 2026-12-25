#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Prints every page of the menu and of Weather, which Q2 Pod draws, as text: one line for each row, in English and in every
language of lang/. Run for two versions of the app, the difference is what a change makes the menus say.

    python3 tests/menu_texts.py build/host/utilities-menu build/host/weather-integrated lang

It starts at the menu and Timer's page and opens each row that leads to another page, so a new page is found by itself. Each row that
does something is pressed once, on a player of its own: what it answers, and the rows that its page has only afterwards. Rows that
start a tool are listed only. Weather has to be built with tests/pretend_internet.c, as .github/workflows/menu-texts.yml does."""
import os
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ProcessPoolExecutor
from contextlib import contextmanager
from pathlib import Path

from test_pages import STATE, ask

MENU, WEATHER, LANG = (Path(name).resolve() for name in sys.argv[1:4])
TYPED = "Q2ville", "Nowhere", "Offline"  # tests/pretend_internet.c knows the first, finds nothing for the second, and fails
CARDS = {"": STATE, " (new card)": None}  # with two cities, their weather and a ringtone, and with nothing on it yet


def press(folder, *row):
    return ask(f"{folder}/tmp/q2-utilities.browse.sock", *row)


def answer(folder, *page):
    """Asked for again, as Q2 Pod does, until the first update or a search has ended. An error: Weather is not up yet."""
    for _ in range(1000):
        try:
            reply = press(folder, *page)
            if reply[0] != "error" and not any(text.endswith("\u2026") for row in reply[2] for text in row):
                return reply
        except (FileNotFoundError, ConnectionRefusedError):
            pass
        time.sleep(.01)
    sys.exit(f"{page}: no answer")


@contextmanager
def player(language, card):
    """The folder of a player that was just started, with this card in it."""
    with tempfile.TemporaryDirectory(prefix="q2-menu-") as folder:
        root = Path(folder)
        app, data, weather = root / "app", root / "data", Path(f"{root}{root}/app/weather")  # Weather's files are under WEATHER_ROOT
        for path in (app, data, root / "tmp", weather):
            path.mkdir(parents=True)
        (app / "q2-utilities").touch()  # by which a folder is known to be the app's
        (app / "lang").symlink_to(LANG)
        if CARDS[card]:
            (weather / "state").write_text(CARDS[card])
            (app / "alarm.mp3").touch()
            (app / "alarm-song").write_text("/mnt/mmc/Song.mp3\n")  # shown only if there is one
            (weather / "manual-home").touch()  # the first city was chosen, not found
        (data / "config.ini").write_text(f"[Q2POD]\nLANG={language}\n")
        if language != "en":
            (data / f"q2-lang-{language}.tsv").touch()  # the firmware has it too
        env = {**os.environ, "WEATHER_ROOT": folder, "WEATHER_HELPER": str(WEATHER), "WEATHER_NO_NET": "1", "TZ": "UTC",
               "Q2_LANG_DATA": str(data), "Q2_APP_DIR": str(app)}
        with subprocess.Popen([MENU], env=env, cwd=folder) as service:
            try:
                yield folder
            finally:
                service.terminate()


def pages(job):
    language, card = job
    lines, seen = [], set()
    # Name, request and, of an action, its page. No row leads to these two.
    todo = [("menu", ("menu",), None), ("timer", ("timer",), None)]

    def tell(folder, name, status, message, rows):
        said = [f"{status} {message}".strip()] if (status, message) != ("ok", "") else []
        said += [f"[{kind}] {title}" + (f" / {below}" if below else "") for kind, _, title, below, _, _ in rows]
        for line in said or ["(empty)"]:  # a path may be shown without its first 9 letters, on a player "/mnt/mmc/"
            lines.append(f"{language}{card}: {name}: {line}".replace(folder, "").replace(folder[9:], ""))

    with player(language, card) as walked:
        for name, request, page in todo:  # grows
            if page:
                with player(language, card) as folder:
                    before = answer(folder, *page)[2]
                    status, message, _ = press(folder, *request)
                    tell(folder, name, status, message, [row for row in answer(folder, *page)[2] if row not in before])
                continue
            status, message, rows = answer(walked, *request)
            tell(walked, name, status, message, rows)
            for kind, to, _, _, about, _ in rows:
                for more in {"list": [()], "action": [()], "field": [(text,) for text in TYPED]}.get(kind, []):
                    row = (to, about, *more)
                    if row not in seen:
                        seen.add(row)
                        # Not named by its title: that may be what changes.
                        todo.append((f"{name} > {' '.join(row)}".rstrip(), row, request if kind == "action" else None))
    if not any("Q2ville" in line and "[action]" in line for line in lines):
        sys.exit("Weather was not built with tests/pretend_internet.c")
    return lines


languages = ["en"] + sorted(path.stem for path in LANG.glob("*.tsv"))
with ProcessPoolExecutor(8) as several:  # not threads: ask() counts its requests
    for lines in several.map(pages, [(language, card) for language in languages for card in CARDS]):
        print("\n".join(lines))
