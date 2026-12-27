#!/usr/bin/env python3
"""The launcher, run: what it brings along from .utilities-app, the app's folder up to 2.1.8.

Starts the script itself, with the card and /tmp in a scratch folder and small scripts in place of the two programs."""
import os
import shutil
import signal
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RUN = (ROOT / "run").read_text(encoding="utf-8")
PROGRAM = '#!/bin/sh\necho "${Q2_IMPORT_FAILED:-}" > "$STARTED.new"\nmv "$STARTED.new" "$STARTED"\nexec sleep 60\n'
CUT_CP = '#!/bin/sh\ncase $1 in */alarm.mp3) echo half > "$2"; exit 1;; esac\nPATH=${PATH#*:}\nexec cp "$@"\n'
# All that 2.1.8 kept for its owner
SAVED = {name: f"old {name}\n" for name in (
    "tasks.tsv", "tasks.tsv.clocks", "counters.tsv", "calendar.json", "calendar-server.txt", "alarm-song", "alarm.mp3",
    "alarm.wav", "alarm-offset", "alarm.m3u", "weather/state", "weather/units", "weather/manual-home", "weather/.migrated")}


def put(folder, files):
    for name, text in files.items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_text(text)


def files(folder):
    return {path.relative_to(folder).as_posix(): path.read_text() for path in folder.rglob("*") if path.is_file()}


class Launcher(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = Path(folder.name)
        self.card, self.tmp = self.dir / "card", self.dir / "tmp"
        self.tmp.mkdir()
        self.old = self.card / ".utilities-app"
        put(self.old, {**SAVED, "run": "old launcher", "q2-utilities": "old program", "q2-utilities-app": "older program"})
        self.install(".utilities")

    def install(self, folder, script=RUN):
        self.app = self.card / folder
        self.assertTrue("/tmp" in script and "/mnt/mmc" in script)
        # /tmp first: the scratch folder is usually in it.
        run = script.replace("/tmp", str(self.tmp)).replace("/mnt/mmc", str(self.card))
        self.shipped = {"run": run, "q2-utilities": "the tools", "q2-utilities-menu": PROGRAM, "q2-utilities-weather": PROGRAM}
        put(self.app, self.shipped)

    def wait(self, done):
        end = time.monotonic() + 30
        while not done():
            self.assertLess(time.monotonic(), end)
            time.sleep(.01)

    def launch(self, **env):
        """Opens Utilities and stops it, as USB storage does. True when it came up with all its files."""
        started, pid = self.dir / "started", self.tmp / "q2-utilities"
        env = {**os.environ, "Q2_APP_DIR": "", "STARTED": str(started), **env}
        self.assertEqual(subprocess.run(["/bin/sh", str(self.app / "run")], env=env, timeout=60).returncode, 0)
        self.wait(started.exists)
        failed = started.read_text().strip()
        os.kill(int(pid.read_text()), signal.SIGTERM)
        self.wait(lambda: not any(self.tmp.iterdir()))
        started.unlink()
        return not failed

    def check(self, expected):
        now = files(self.app)
        self.assertEqual({name: now.get(name) for name in expected if now.get(name) != expected[name]}, {})

    def test_everything_saved_comes_along(self):
        old = files(self.old)
        for folder, given in ((".utilities", False), (".q2/apps/utilities", True)):  # older firmware gives no Q2_APP_DIR
            with self.subTest(folder=folder):
                self.install(folder)
                self.assertTrue(self.launch(Q2_APP_DIR=str(self.app) if given else ""))
                self.check({**SAVED, **self.shipped})
                # Neither the old program nor a second copy of a file
                self.assertFalse([name for name, text in files(self.app).items()
                                  if name not in {**SAVED, **self.shipped} and "old" in text])
                self.assertEqual(files(self.old), old)

    def test_nothing_the_app_has_is_replaced(self):
        # 2.1.9 to 2.2.0 left the cities behind. The last task is deleted, and there never was an alarm.wav.
        (self.old / "alarm.wav").unlink()
        today = {name: "today's" for name in SAVED if name not in ("tasks.tsv.clocks", "alarm.wav")}
        today["tasks.tsv"] = ""
        put(self.app, today)
        self.assertTrue(self.launch())
        self.check({**today, "tasks.tsv.clocks": SAVED["tasks.tsv.clocks"]})

    def test_what_was_removed_since_stays_removed(self):
        self.assertTrue(self.launch())
        # Disconnect, Clear Ringtone and Find My Location Automatically, with the old folder kept as a backup
        for name in ("calendar.json", "alarm-song", "alarm.mp3", "alarm.wav", "alarm-offset", "weather/manual-home"):
            (self.app / name).unlink()
        now = files(self.app)
        self.assertTrue(self.launch())
        self.assertEqual(files(self.app).keys() - now, set())

    def test_cut_copy_is_made_good_at_the_next_start(self):
        put(self.dir / "bin", {"cp": CUT_CP})
        (self.dir / "bin/cp").chmod(0o755)
        self.assertFalse(self.launch(PATH=f"{self.dir / 'bin'}{os.pathsep}{os.environ['PATH']}"))
        # The menu service is told, and says so; test_pages.py has its part.
        self.assertNotIn("half\n", files(self.app).values())
        self.assertFalse((self.app / ".imported").exists())
        self.assertTrue(self.launch())
        self.check(SAVED)

    def test_a_power_cut_leaves_no_cut_file(self):
        """Each file is on the card before it gets its name, and all names are before the mark that ends the import."""
        log = self.dir / "log"
        put(self.dir / "bin", {
            "sync": f'#!/bin/sh\n[ -e "{self.app}/.imported" ] && echo too late >> "{log}"\necho sync "$@" >> "{log}"\n',
            "mv": f'#!/bin/sh\necho mv "$@" >> "{log}"\nPATH=${{PATH#*:}}\nexec mv "$@"\n'})
        for tool in ("sync", "mv"):
            (self.dir / "bin" / tool).chmod(0o755)
        temp, path = self.app / "import.tmp", f"{self.dir / 'bin'}{os.pathsep}{os.environ['PATH']}"
        steps = [step for name in SAVED for step in (f"sync {temp}", f"mv {temp} {self.app / name}")]
        self.assertTrue(self.launch(PATH=path))
        done = [line for line in log.read_text().splitlines() if "started" not in line]
        self.assertEqual(done, [*steps, f"sync {self.app / 'weather'} {self.app}"])
        self.check({**SAVED, **self.shipped, ".imported": "\n"})

    def test_a_failed_sync_leaves_the_import_open_for_retry(self):
        put(self.dir / "bin", {"sync": '#!/bin/sh\n[ "$1" != "$FAIL_AT" ]\n'})
        (self.dir / "bin/sync").chmod(0o755)
        path = f"{self.dir / 'bin'}{os.pathsep}{os.environ['PATH']}"
        self.assertFalse(self.launch(PATH=path, FAIL_AT=str(self.app / "import.tmp")))
        self.assertEqual(files(self.app), self.shipped)  # no partial copy, final name or mark
        self.assertFalse(self.launch(PATH=path, FAIL_AT=str(self.app / "weather")))
        self.assertEqual(files(self.app), {**self.shipped, **SAVED})  # names present, no mark
        (self.app / "tasks.tsv").write_text("newer tasks\n")
        self.assertTrue(self.launch())
        self.check({**SAVED, "tasks.tsv": "newer tasks\n", ".imported": "\n"})

    def test_a_file_that_cannot_get_its_name_is_made_good(self):
        put(self.dir / "bin", {"mv": '#!/bin/sh\ncase $1 in */import.tmp) exit 1;; esac\nPATH=${PATH#*:}\nexec mv "$@"\n'})
        (self.dir / "bin/mv").chmod(0o755)
        self.assertFalse(self.launch(PATH=f"{self.dir / 'bin'}{os.pathsep}{os.environ['PATH']}"))
        self.assertEqual(files(self.app), self.shipped)
        self.assertTrue(self.launch())
        self.check(SAVED)

    def test_old_folder_put_back_later_is_imported(self):
        self.old.rename(self.card / "backup")
        self.assertTrue(self.launch())
        (self.card / "backup").rename(self.old)
        self.assertTrue(self.launch())
        self.check(SAVED)

    def test_a_checkout_on_windows_can_be_started(self):
        """Git for Windows gives text CRLF at the end of its lines, which the player's shell takes for a part of the words."""
        clone, shipped = self.dir / "clone", ("run", "q2app")
        clone.mkdir()
        for name in (".gitattributes", *shipped):
            shutil.copy(ROOT / name, clone)
        for words in (["init", "-q"], ["config", "core.autocrlf", "true"], ["add", "."],
                      ["checkout-index", "-f", "--prefix=out/", *shipped]):
            subprocess.run(["git", *words], cwd=clone, check=True, capture_output=True)
        for name in shipped:
            self.assertNotIn(b"\r", (clone / "out" / name).read_bytes(), name)
        self.install(".utilities", (clone / "out/run").read_bytes().decode())
        self.assertTrue(self.launch())


class Manifest(unittest.TestCase):
    def test_the_app_does_not_ask_for_root(self):
        """It reads what the network and song files bring. Q2 Pod starts it as user 1000, unless one of these says otherwise."""
        keys = {line.split("=", 1)[0].strip() for line in (ROOT / "q2app").read_text(encoding="utf-8").splitlines()}
        self.assertIn("row", keys)
        self.assertFalse(keys & {"root", "takeover", "secrets", "typing"})


if __name__ == "__main__":
    unittest.main()
