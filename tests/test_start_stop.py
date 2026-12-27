#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Utilities from its start to its end, as Q2 Pod has it: the real start script, menu service and Weather program, with the
card and /tmp in a scratch folder. The test is Q2 Pod: it knows the service by its pid file alone, and takes the card away
once that file is gone.

    python3 -B tests/test_start_stop.py build/host/utilities-menu build/host/weather-integrated
"""
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

from test_pages import ask

RUN = (Path(__file__).resolve().parent.parent / "run").read_text(encoding="utf-8")
# What the tools keep in RAM until the Q2 restarts: a stopwatch, a Pomodoro, a paused timer, its alarm, a sum.
KEPT = {f"q2-utilities.{name}": f"the owner's {name}\n" for name in ("stopwatch", "pomodoro", "paused", "timer", "sum")}
CUT_CP = '#!/bin/sh\ncase $1 in */alarm.mp3) echo half > "$2"; exit 1;; esac\nPATH=${PATH#*:}\nexec cp "$@"\n'


def alive(pid):
    try:
        return Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] != "Z"
    except OSError:
        return False


def child(pid):
    return int(Path(f"/proc/{pid}/task/{pid}/children").read_text())


class StartStop(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="q2-run-")
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.tmp, self.app = self.root / "tmp", self.root / "mnt/mmc/.utilities"
        self.tmp.mkdir()
        self.app.mkdir(parents=True)
        self.assertTrue("/tmp" in RUN and "/mnt/mmc" in RUN)
        # /tmp first: the scratch folder is usually in it.
        run = RUN.replace("/tmp", str(self.tmp)).replace("/mnt/mmc", str(self.root / "mnt/mmc"))
        (self.app / "run").write_text(run)
        (self.app / "q2-utilities").write_text("the tools")  # by which a folder is known to be the app's
        for name, program in zip(("q2-utilities-menu", "q2-utilities-weather"), PROGRAMS):
            shutil.copyfile(program, self.app / name)  # as from a ZIP, without the right to be run
        self.sock = self.tmp / "q2-utilities.browse.sock"
        self.pid = self.tmp / "q2-utilities"
        self.started = []
        self.addCleanup(self.end_all)

    def end_all(self):
        for pid in self.started:  # none, unless a check has failed
            if alive(pid):
                os.kill(pid, signal.SIGKILL)

    def wait(self, done):
        end = time.monotonic() + 15
        while not done():
            self.assertLess(time.monotonic(), end, sorted(path.name for path in self.tmp.iterdir()))
            time.sleep(.01)

    def ask(self, op):
        """What a page of Utilities says, once the service listens."""
        for _ in range(1500):
            try:
                return ask(str(self.sock), op)
            except (FileNotFoundError, ConnectionRefusedError):
                time.sleep(.01)
        self.fail("the menu service does not answer")

    def run_script(self, **env):
        env = {**os.environ, "Q2_APP_DIR": str(self.app), "WEATHER_ROOT": str(self.root), "WEATHER_NO_NET": "1", "TZ": "UTC",
               "WEATHER_HELPER": str(self.tmp / "q2-utilities-weather.bin"), **env}
        self.assertEqual(subprocess.run(["/bin/sh", str(self.app / "run")], env=env, timeout=60).returncode, 0)

    def open(self):
        """Opens Utilities, then Weather. The menu service's process and Weather's."""
        self.run_script()
        self.assertEqual(self.ask("menu")[0], "ok")
        service = child(int(self.pid.read_text()))
        self.started.append(service)
        status, _, rows = self.ask("weather")
        self.assertEqual((status, [row[1] for row in rows[:1]]), ("ok", ["wx-cities"]))
        weather = child(service)
        self.started.append(weather)
        self.assertTrue(alive(service) and alive(weather))
        for pid in (service, weather):  # nothing that they start ever gets more rights
            self.assertIn("NoNewPrivs:\t1\n", Path(f"/proc/{pid}/status").read_text())
        return service, weather

    def stop(self):
        """Stop, USB storage and an update: Q2 Pod waits for the pid file to go, then unmounts the card."""
        os.kill(int(self.pid.read_text()), signal.SIGTERM)
        self.wait(lambda: not self.pid.exists())

    def files(self):
        found = {}
        for path in self.tmp.iterdir():
            try:
                found[path.name] = path.read_text(errors="replace") if path.is_file() else ""
            except FileNotFoundError:
                pass  # the service has just removed it
        return found

    def test_all_has_ended_when_the_pid_file_goes(self):
        for name, text in KEPT.items():
            (self.tmp / name).write_text(text)
        for _ in range(2):  # opened again, as after USB storage
            service, weather = self.open()
            os.kill(weather, signal.SIGSTOP)  # busy, as with a slow card: it does not end at once
            self.stop()
            self.assertEqual((alive(service), alive(weather)), (False, False))
            # Its programs leave the RAM. What the tools keep does not: the Q2 was not restarted.
            self.wait(lambda: len(self.files()) <= len(KEPT))
            self.assertEqual(self.files(), KEPT)

    def test_a_page_that_waits_for_weather_does_not_hold_up_the_end(self):
        """Q2 Pod waits three seconds for the pid file to go, then a computer gets the card."""
        _, weather = self.open()
        os.kill(weather, signal.SIGSTOP)  # busy, as with a slow card
        answers = []
        page = threading.Thread(target=lambda: answers.append(self.ask("weather")))
        page.start()
        time.sleep(.3)  # until it waits
        begun = time.monotonic()
        self.stop()
        self.assertLess(time.monotonic() - begun, 2.5)
        page.join()
        self.assertEqual((answers[0][0], alive(weather)), ("error", False))

    def test_a_service_with_nothing_to_do_sleeps(self):
        service, _ = self.open()
        time.sleep(.3)  # until it has closed the last page
        woken = lambda: int(re.search(r"^voluntary_ctxt_switches:\s+(\d+)", Path(f"/proc/{service}/status").read_text(), re.M)[1])
        before = woken()
        time.sleep(1.5)
        self.assertLessEqual(woken() - before, 1)
        begun = time.monotonic()
        self.stop()
        self.assertLess(time.monotonic() - begun, 2.5)

    def test_a_killed_service_can_be_opened_again(self):
        service, weather = self.open()
        os.kill(service, signal.SIGKILL)  # as when memory runs out
        # Q2 Pod starts it again only without a pid file, and nobody would stop a Weather that stayed.
        self.wait(lambda: not self.files() and not alive(weather))
        self.assertNotIn(self.open()[0], (service, weather))
        self.stop()

    def test_retry_brings_the_old_files_after_a_full_card(self):
        old = self.root / "mnt/mmc/.utilities-app"
        saved = {"tasks.tsv": "0\tMilk\n", "alarm.mp3": "a song\n"}
        for folder, name, text in ((old, *item) for item in saved.items()):
            folder.mkdir(exist_ok=True)
            (folder / name).write_text(text)
        full = self.root / "full"
        full.mkdir()
        (full / "cp").write_text(CUT_CP)
        (full / "cp").chmod(0o755)
        self.run_script(PATH=f"{full}{os.pathsep}{os.environ['PATH']}")
        self.assertEqual(self.ask("menu"), ("error", "Cannot copy your old data - card full?", []))
        self.wait(lambda: not self.files())  # it has ended by itself, and Retry starts it anew
        self.open()
        self.assertEqual({name: (self.app / name).read_text() for name in saved}, saved)
        self.stop()


if __name__ == "__main__":
    PROGRAMS = [os.path.abspath(name) for name in sys.argv[1:3]]
    unittest.main(argv=sys.argv[:1])
