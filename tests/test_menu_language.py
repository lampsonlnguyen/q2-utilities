#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The menu and Weather in Q2 Pod's language: the real menu service and the real Weather program behind it, each of which
loads the language for itself, with the language files that go on the card.

Q2 Pod draws these pages, so the texts must be as lang/<code>.tsv has them, not as the tools draw them (Arabic joined and
from right to left). Which rows there are and what a press sends is the same in every language.

    python3 -B tests/test_menu_language.py build/host/utilities-menu build/host/weather-integrated
"""
import os
import re
import subprocess
import sys
import tempfile
import time
import unicodedata
import unittest
from pathlib import Path

from test_pages import STATE, ask

LANG = Path(__file__).resolve().parent.parent / "lang"
PAGES = (("menu",), ("sound",), ("clear",), ("weather",), ("wx-location", "0"), ("wx-location", "1"), ("wx-settings",), ("wx-cities", "1"))
# Places are called what the weather services call them, though World Clock has words of its own for some.
PLACES = {"Westminster", "Ho Chi Minh City"}
# Names that have no translation.
SAME = {"Pomodoro", "Open-Meteo · MET Norway, CC BY 4.0", "Open-Meteo · OpenStreetMap, ODbL"}


def table(code):
    rows = [line.split("\t") for line in (LANG / f"{code}.tsv").read_text(encoding="utf-8").splitlines() if "\t" in line]
    return {key: unicodedata.normalize("NFC", text) for key, _, text in rows if key not in PLACES}


class MenuLanguage(unittest.TestCase):
    maxDiff = None

    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="q2-lang-")
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.app, self.data = self.root / "app", self.root / "data"
        weather = Path(f"{self.root}{self.app}/weather")  # its files are under WEATHER_ROOT
        for path in (self.app, self.data, self.root / "tmp", weather):
            path.mkdir(parents=True)
        (self.app / "q2-utilities").touch()  # by which a folder is known to be the app's
        (self.app / "lang").symlink_to(LANG)
        (weather / "state").write_text(STATE)

    def pages(self, code, firmware_has_it=True):
        """Every page with the player set to a language: status, message and rows."""
        (self.data / "config.ini").write_text(f"[Q2POD]\nLANG={code}\n")
        if firmware_has_it:
            (self.data / f"q2-lang-{code}.tsv").touch()
        env = {**os.environ, "WEATHER_ROOT": str(self.root), "WEATHER_HELPER": WEATHER, "WEATHER_NO_NET": "1", "TZ": "UTC",
               "Q2_LANG_DATA": str(self.data), "Q2_APP_DIR": str(self.app)}
        service = subprocess.Popen([MENU], env=env, cwd=self.root)
        try:
            return [self.page(*page) for page in PAGES]
        finally:
            service.terminate()
            self.assertEqual(service.wait(timeout=10), 0)

    def page(self, *op):
        """Asked for again, as Q2 Pod does, until the first update has given up: there is no network."""
        for _ in range(1000):
            try:
                reply = ask(f"{self.root}/tmp/q2-utilities.browse.sock", *op)
                if not any(text.endswith("…") for row in reply[2] for text in row):
                    return reply
            except (FileNotFoundError, ConnectionRefusedError):
                pass
            time.sleep(.01)
        self.fail(f"{op}: no answer")

    def compare(self, code):
        """The texts of one page after another beside the English ones, after a look at all that is not text."""
        texts = []
        for page, english, other in zip(PAGES, self.pages("none", False), self.pages(code)):
            self.assertEqual([other[0]] + [row[:2] + row[4:] for row in other[2]],
                             [english[0]] + [row[:2] + row[4:] for row in english[2]], page)
            texts += [pair for a, b in zip(english[2], other[2]) for pair in zip(a[2:4], b[2:4])]
        return texts

    def test_german(self):
        words, seen = table("de"), dict(self.compare("de"))

        def german(text):
            """One text, or several put together in the form that the table has for them."""
            if m := re.fullmatch("(.+) · (.+) / (.+) · Rain ([0-9]+)%", text):
                return words["%s · %s / %s · Rain %d%%"] % (words[m[1]], m[2], m[3], int(m[4]))
            if m := re.fullmatch("H (.+)  L (.+) · Humidity ([0-9]+)%", text):
                return words["H %s  L %s · Humidity %d%%"] % (m[1], m[2], int(m[3]))
            if m := re.fullmatch("(?:(.+) · )?([0-9]+° )(.+)", text):
                return (words[m[1]] + " · " if m[1] else "") + m[2] + words[m[3]]
            if text.endswith("weather/weather.log"):  # where the card has Weather's log
                return text
            if m := re.fullmatch("(.+day) ([0-9]+)", text):
                return f"{words['day:' + m[1]]} {m[2]}"
            return words.get(text, text if text in PLACES | SAME or not re.search("[a-z]", text) else "no German for " + text)
        updated = {"Nov 18, 11:06": "18. Nov., 11:06"}
        self.assertEqual(seen, {text: updated.get(text) or german(text) for text in seen})
        for text in ("Weather", "Unit Converter", "Timer Ringtone", "None", "My Location · 22° Mostly clear", "Saturday 21", *updated, *PLACES):
            self.assertIn(text, seen)

    def test_arabic_as_q2_pod_takes_it(self):
        words = table("ar")
        translated = [(words[english], arabic) for english, arabic in self.compare("ar") if english in words]
        self.assertGreater(len(translated), 30)
        self.assertEqual([arabic for _, arabic in translated], [text for text, _ in translated])

    def test_english_without_the_firmwares_language(self):
        self.assertEqual(self.pages("de", False), self.pages("none", False))


if __name__ == "__main__":
    MENU, WEATHER = (os.path.abspath(name) for name in sys.argv[1:3])
    unittest.main(argv=sys.argv[:1])
