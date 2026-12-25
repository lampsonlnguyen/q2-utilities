#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Prints every page of the menu and of Weather, which Q2 Pod draws, as text: one line for each row, in English and in every
language of lang/. Run for two versions of the app, the difference is what a change makes the menus say.

    python3 tests/menu_texts.py build/host/utilities-menu build/host/weather-integrated lang

It starts at the menu and Timer's page and opens each row that leads to another page, so a new page is found by itself. Rows that do something
are listed, not pressed."""
import os
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

from test_pages import STATE, ask

MENU, WEATHER, LANG = (Path(name).resolve() for name in sys.argv[1:4])
CARDS = {"": STATE, " (new card)": None}  # with two cities, their weather and a ringtone, and with nothing on it yet


def answer(socket, *page):
    """Asked for again, as Q2 Pod does, until the first update has given up: there is no network."""
    for _ in range(1000):
        try:
            reply = ask(socket, *page)
            if not any(text.endswith("\u2026") for row in reply[2] for text in row):
                return reply
        except (FileNotFoundError, ConnectionRefusedError):
            pass
        time.sleep(.01)
    sys.exit(f"{page}: no answer")


def pages(job):
    language, card = job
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
        (data / "config.ini").write_text(f"[Q2POD]\nLANG={language}\n")
        if language != "en":
            (data / f"q2-lang-{language}.tsv").touch()  # the firmware has it too
        env = {**os.environ, "WEATHER_ROOT": folder, "WEATHER_HELPER": str(WEATHER), "WEATHER_NO_NET": "1", "TZ": "UTC",
               "Q2_LANG_DATA": str(data), "Q2_APP_DIR": str(app)}
        lines, todo, seen = [], [("menu", ("menu",)), ("timer", ("timer",))], set()  # no row leads to these two
        with subprocess.Popen([MENU], env=env, cwd=folder) as service:
            try:
                for name, page in todo:  # grows
                    status, message, rows = answer(f"{folder}/tmp/q2-utilities.browse.sock", *page)
                    said = [f"{status} {message}".strip()] if (status, message) != ("ok", "") else []
                    for kind, to, title, below, about, _ in rows:
                        said.append(f"[{kind}] {title}" + (f" / {below}" if below else ""))
                        if kind == "list" and (to, about) not in seen:
                            seen.add((to, about))
                            todo.append((f"{name} > {to} {about}".rstrip(), (to, about)))  # not its title: that may be what changes
                    lines += [f"{language}{card}: {name}: {line}".replace(folder, "") for line in said or ["(empty)"]]
            finally:
                service.terminate()
    return lines


languages = ["en"] + sorted(path.stem for path in LANG.glob("*.tsv"))
with ProcessPoolExecutor(8) as several:  # not threads: ask() counts its requests
    for lines in several.map(pages, [(language, card) for language in languages for card in CARDS]):
        print("\n".join(lines))
