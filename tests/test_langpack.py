#!/usr/bin/env python3
"""`tools/langpack.py check` refuses a compiled language file with other texts than its table's.

The .q2l files are binary: a review shows only that they changed. Each case changes a copy."""
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile
import tracemalloc
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class Check(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = Path(folder.name)
        (self.dir / "tools").mkdir()
        shutil.copy(ROOT / "tools/langpack.py", self.dir / "tools")
        shutil.copytree(ROOT / "lang", self.dir / "lang")

    def check(self):
        done = subprocess.run([sys.executable, "tools/langpack.py", "check"], cwd=self.dir, text=True, encoding="utf-8",
                              env={"PYTHONIOENCODING": "utf-8"}, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        self.assertNotIn("Traceback", done.stdout)
        return done.returncode, done.stdout

    def spoil(self, name, change):
        """The file with one translation changed, its length and the file's last bytes as they were."""
        path = self.dir / "lang" / name
        data = bytearray(path.read_bytes())
        count = struct.unpack_from("<H", data, 4)[0]
        for i in range(count):
            english, start = struct.unpack_from("<2I", data, 8 + 8 * i)
            end = data.index(0, start)
            if data[english:data.index(0, english)] == b"Authorize on Your Phone":
                data[start:end] = change(bytes(data[start:end]))
                path.write_bytes(data)
                return
        self.fail(f"{name} lacks the text")

    def test_the_files_as_they_are_pass(self):
        code, out = self.check()
        self.assertEqual(code, 0, out)

    def test_other_words_are_refused_in_both_kinds_of_file(self):
        for name in ("de.q2l", "de.menu.q2l", "ar.q2l", "ar.menu.q2l", "th.q2l", "ja.q2l"):
            with self.subTest(name):
                before = (self.dir / "lang" / name).read_bytes()
                self.spoil(name, lambda text: b"Visit evil.example"[:len(text)].ljust(len(text)))
                code, out = self.check()
                self.assertEqual((code, out.splitlines()[0]), (1, f"{name[:-4]}: run tools/langpack.py build"))
                (self.dir / "lang" / name).write_bytes(before)

    def test_files_older_than_the_table_or_the_sizes_are_refused(self):
        for name in ("lang/de.tsv", "lang/pack.json"):
            with self.subTest(name):
                path = self.dir / name
                before = path.read_bytes()
                path.write_bytes(before[:1] + b" " + before[1:])
                code, out = self.check()
                self.assertEqual(code, 1)
                self.assertIn("de: run tools/langpack.py build", out)
                path.write_bytes(before)

    def test_a_file_without_a_table_is_refused(self):
        shutil.copy(self.dir / "lang/de.q2l", self.dir / "lang/xx.q2l")
        code, out = self.check()
        self.assertEqual(code, 1)
        self.assertIn("xx.q2l: no table", out)

    def test_damaged_and_missing_files_are_refused(self):
        path = self.dir / "lang/de.q2l"
        whole = path.read_bytes()
        for damaged in (whole[:4] + b"\xff\xff" + whole[6:], whole[:100] + whole[-8:], whole[-8:], b"", None,
                        whole[:-8] + bytes(1 << 20) + whole[-8:]):   # longer than any the app takes
            path.unlink() if damaged is None else path.write_bytes(damaged)
            code, out = self.check()
            self.assertEqual(code, 1)
            self.assertIn("de: run tools/langpack.py build", out)

    def test_texts_inside_each_other_are_not_copied(self):
        """500 pairs that all lie in the same 100,000 bytes: a copy of each would take 100 MB."""
        data = struct.pack("<4sHBB", b"Q2L2", 500, 1, 0) + struct.pack("<I", 4008) * 1000 + b"y" * 100_000 + b"\0"
        faithful = runpy.run_path(str(ROOT / "tools/langpack.py"))["faithful"]
        tracemalloc.start()
        self.addCleanup(tracemalloc.stop)
        self.assertFalse(faithful("de", data))
        self.assertLess(tracemalloc.get_traced_memory()[1], 5_000_000)


if __name__ == "__main__":
    unittest.main()
