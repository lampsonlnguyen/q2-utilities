#!/usr/bin/env python3
"""`tools/langpack.py check` names the language and the text that is longer than the app has room for."""
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class Length(unittest.TestCase):
    def check(self, files):
        """The check's exit status and words, with these in place of compiled files."""
        with tempfile.TemporaryDirectory() as folder:
            shutil.copytree(ROOT / "lang", Path(folder, "lang"))
            for name, data in files.items():
                Path(folder, "lang", name).write_bytes(data)
            Path(folder, "tools").mkdir()
            shutil.copy(ROOT / "tools/langpack.py", Path(folder, "tools"))
            done = subprocess.run([sys.executable, "tools/langpack.py", "check"], cwd=folder, text=True, encoding="utf-8",
                                  env={"PYTHONIOENCODING": "utf-8"}, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        self.assertNotIn("Traceback", done.stdout)
        return done.returncode, done.stdout

    def lengthened(self, name, which, size):
        """The file with this many bytes in its last English text (0) or its translation (1), and that English text."""
        data = bytearray((ROOT / "lang" / name).read_bytes())
        last = 8 * struct.unpack_from("<H", data, 4)[0]
        start = struct.unpack_from("<I", data, last)[0]
        english = data[start:data.index(0, start)].decode()
        struct.pack_into("<I", data, last + 4 * which, len(data) - 8)
        text = "x" * (size % 2) + "\u00e9" * (size // 2)   # bytes, not letters, are counted
        data[-8:-8] = text.encode() + b"\0"
        return data, english if which else text

    def test_a_text_that_is_too_long_is_named(self):
        for name in ("de.q2l", "th.menu.q2l"):
            for which in (0, 1):
                with self.subTest(name, which=which):
                    data, english = self.lengthened(name, which, 128)
                    code, out = self.check({name: data})
                    self.assertEqual(code, 1)
                    self.assertIn(f"{name[:-4]}: {english!r}: 128 bytes compiled, 127 at most\n", out)

    def test_every_one_is_named(self):
        data = bytearray((ROOT / "lang/de.q2l").read_bytes())
        count = struct.unpack_from("<H", data, 4)[0]
        for i in range(count):
            struct.pack_into("<I", data, 12 + 8 * i, len(data) - 8)
        data[-8:-8] = b"x" * 200 + b"\0"
        self.assertEqual(self.check({"de.q2l": data})[1].count(": 200 bytes compiled"), count)

    def test_the_longest_that_fits_is_not(self):
        for which in (0, 1):
            self.assertNotIn("at most", self.check({"de.q2l": self.lengthened("de.q2l", which, 127)[0]})[1])

    def test_a_damaged_file_hides_no_other(self):
        long, english = self.lengthened("th.menu.q2l", 1, 128)
        whole = (ROOT / "lang/de.q2l").read_bytes()
        for damaged in (whole[:4] + b"\xff\xff" + whole[6:], whole[:9000] + whole[-8:], whole[-8:], b""):
            with self.subTest(len(damaged)):
                self.assertIn(f"th.menu: {english!r}: 128 bytes", self.check({"de.q2l": damaged, "th.menu.q2l": long})[1])


if __name__ == "__main__":
    unittest.main()
