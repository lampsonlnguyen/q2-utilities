#!/usr/bin/env python3
"""The calendar helper's database holds Google refresh tokens: only its owner may read it, and git must not take it.

Starts tools/calendar_helper/app.py in a process of its own for each case, as a server would. Needs Flask and
requests, skips without them, and never contacts Google."""
import os
import sqlite3
import stat
import subprocess
import sys
import tempfile
import unittest
from contextlib import closing
from pathlib import Path

try:
    import flask  # noqa: F401
    import requests  # noqa: F401
except ImportError as error:
    print(f"SKIPPED test_token_database: {error}")
    sys.exit(0)

ROOT = Path(__file__).resolve().parent.parent
HELPER = ROOT / "tools/calendar_helper/app.py"
SAVE = "import runpy, sys; h = runpy.run_path(sys.argv[1]); h['session_put']('device', 'refresh-token'); print(h['session_get']('device'))"


class TokenDatabase(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.db = self.folder / "sessions.sqlite3"

    def start(self, umask=0o022, **env):
        return subprocess.run([sys.executable, "-c", SAVE, str(HELPER)], cwd=self.folder, umask=umask, text=True,
                              capture_output=True, env={**os.environ, "GOOGLE_CLIENT_ID": "id", "GOOGLE_CLIENT_SECRET": "secret",
                                                        "PUBLIC_BASE_URL": "https://helper.test", "CALENDAR_DB": str(self.db), **env})

    def saved(self):
        with closing(sqlite3.connect(self.db)) as db:
            return [row[0] for row in db.execute("SELECT refresh FROM sessions")]

    def mode(self):
        return oct(stat.S_IMODE(self.db.stat().st_mode))

    def test_a_new_database_is_private(self):
        run = self.start(umask=0)
        self.assertEqual((run.returncode, self.mode()), (0, "0o600"), run.stderr)
        self.assertEqual((run.stdout, len(self.saved())), ("refresh-token\n", 1))

    def test_an_existing_database_becomes_private_and_keeps_its_sessions(self):
        for mode in (0o644, 0o666, 0o640, 0o604):
            with self.subTest(mode=oct(mode)):
                self.db.unlink(missing_ok=True)
                with closing(sqlite3.connect(self.db)) as db, db:
                    db.execute("CREATE TABLE sessions (device TEXT PRIMARY KEY, refresh TEXT NOT NULL)")
                    db.execute("INSERT INTO sessions VALUES ('another device', 'older-token')")
                self.db.chmod(mode)
                run = self.start()
                self.assertEqual((run.returncode, self.mode()), (0, "0o600"), run.stderr)
                self.assertEqual((run.stdout, len(self.saved())), ("refresh-token\n", 2))
                self.assertIn("older-token", self.saved())

    def test_git_ignores_the_database(self):
        if not (ROOT / ".git").exists():
            self.skipTest("not a git checkout")
        for name in ("calendar-sessions.sqlite3", "tools/calendar_helper/calendar-sessions.sqlite3",
                     "calendar-sessions.sqlite3-journal", "calendar-sessions.sqlite3-wal"):
            with self.subTest(name=name):
                self.assertEqual(subprocess.run(["git", "check-ignore", "-q", name], cwd=ROOT).returncode, 0)


if __name__ == "__main__":
    unittest.main()
