#!/usr/bin/env python3
"""The Makefile's rules for the card's programs: what a changed file has to build again, and what "make clean" removes.
Asks make what it would do, in a copy of the sources; nothing is compiled."""
import os
import re
import shutil
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TABLE = "src/worldclock_data.inc"


class BuildRules(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="q2-rules-")
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        for name in ("src", "tools"):
            shutil.copytree(ROOT / name, self.root / name)
        for name in ("Makefile", ".gitignore"):
            shutil.copy(ROOT / name, self.root)
        (self.root / TABLE).touch()
        self.objects = sorted(set(re.findall(r"build/q2/[\w-]+\.o", (ROOT / "Makefile").read_text(encoding="utf-8"))))
        (self.root / "build/q2").mkdir(parents=True)
        for name in (TABLE, *self.objects):     # all built, and later than what they are built from
            (self.root / name).touch()
            os.utime(self.root / name, (time.time() + 60,) * 2)

    def make(self, *words):
        env = {name: value for name, value in os.environ.items() if name != "MAKEFLAGS"}  # "make -B check" is not for this one
        return subprocess.run(["make", *words], cwd=self.root, env=env, text=True, capture_output=True, check=True).stdout

    def includes(self, path):
        """The headers a source file is built from, and theirs."""
        found = set()
        for name in re.findall(r'^\s*#include "([\w-]+\.h)"', (ROOT / path).read_text(encoding="utf-8"), re.M):
            found |= {f"src/{name}"} | self.includes(f"src/{name}")
        return found

    def test_a_changed_header_is_built_in(self):
        sources = {name: f"src/{Path(name).stem}.c" for name in self.objects}
        needs = {name: self.includes(source) for name, source in sources.items() if (ROOT / source).exists()}
        self.assertGreater(len(needs), 20)
        self.assertNotIn(" -c ", self.make("-n", *self.objects))
        for header in sorted(set().union(*needs.values())):
            with self.subTest(header=header):
                built = set(re.findall(r" -o (build/q2/\S+)", self.make("-n", "-W", header, *self.objects)))
                self.assertEqual({name for name in needs if header in needs[name]} - built, set())

    def test_changed_build_flags_rebuild_the_card_programs(self):
        programs = ["dist/.utilities/q2-utilities" + suffix for suffix in ("", "-menu", "-weather")]
        (self.root / "dist/.utilities").mkdir(parents=True)
        for name in programs:
            (self.root / name).touch()
            os.utime(self.root / name, (time.time() + 120,) * 2)
        self.assertNotIn(" -o ", self.make("-n", *programs))
        # The flags changed, but every source and header is still older than the objects.
        os.utime(self.root / "Makefile", (time.time() + 180,) * 2)
        plan = self.make("-n", *programs)
        self.assertEqual(set(re.findall(r" -o (\S+)", plan)), set(self.objects + programs))

    def test_the_time_zones_follow_the_cities(self):
        self.assertNotIn("gen_worldclock", self.make("-n", TABLE))
        for changed in ("src/worldclock.c", "tools/gen_worldclock.py"):
            with self.subTest(changed=changed):
                self.assertIn("python3 tools/gen_worldclock.py\n", self.make("-n", "-W", changed, TABLE))

    def test_clean_leaves_only_what_git_has(self):
        (self.root / "dist").mkdir()
        self.make("clean")
        for name in ("src", "tools"):
            self.assertEqual({path.name for path in (self.root / name).iterdir()},
                             {path.name for path in (ROOT / name).iterdir()} - {Path(TABLE).name})
        self.assertFalse((self.root / "build").exists() or (self.root / "dist").exists())

    def test_git_does_not_offer_the_time_zones(self):
        subprocess.run(["git", "init", "-q"], cwd=self.root, check=True)
        self.assertEqual(subprocess.run(["git", "check-ignore", "-q", TABLE], cwd=self.root).returncode, 0)


if __name__ == "__main__":
    unittest.main()
