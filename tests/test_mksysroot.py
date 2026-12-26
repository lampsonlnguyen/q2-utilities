#!/usr/bin/env python3
"""tools/mksysroot.sh on a computer with and without the packages that the README names. The downloads and the firmware are
stand-ins, and so is the computer's /usr/include. Nothing leaves the machine."""
import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LIBRARIES = "libc.so.6 libgcc_s.so.1 ld-linux-mipsn8.so.1 libpthread.so.0 libasound.so.2 libm.so.6 libcurl.so.4"
TOOLS = {
    # Takes every file for the right one but $BAD.
    "sha256sum": '[ "$1" = --check ] && read -r sum file && [ ${#sum} = 64 ] && [ "${file##*/}" != "$BAD" ]', "curl": "", "ar": "", "unzip": "", "gcc": "echo multiarch",
    "tar": 'while [ $# != 0 ] && [ "$1" != -C ]; do shift; done; [ $# = 0 ] && exit\n'
           'mkdir -p "$2/usr/include/mipsel-linux-gnu/gnu" && touch "$2/usr/include/time.h" "$2/usr/include/mipsel-linux-gnu/gnu/stubs-o32_hard.h"',
    "unsquashfs": f'while [ "$1" != -d ]; do shift; done\nmkdir -p "$2/lib" && cd "$2/lib" && touch {LIBRARIES}'}


class Sysroot(unittest.TestCase):
    def make(self, *headers, bad=""):
        folder = tempfile.TemporaryDirectory(prefix="q2-sysroot-")
        self.addCleanup(folder.cleanup)
        scratch = Path(folder.name)
        for name, does in TOOLS.items():
            tool = scratch / "bin" / name
            tool.parent.mkdir(exist_ok=True)
            tool.write_text(f"#!/bin/sh\n{does}\n")
            tool.chmod(0o755)
        (scratch / "include").mkdir()
        for header in headers:
            (scratch / "include" / header).parent.mkdir(parents=True)
            (scratch / "include" / header).write_text(header)
        script, found = re.subn(r'(?<=[ "])/usr/include\b', str(scratch / "include"), (ROOT / "tools/mksysroot.sh").read_text(encoding="utf-8"))
        self.assertGreaterEqual(found, 4)
        done = subprocess.run(["bash", "-c", script, "mksysroot.sh", "firmware.zip", str(scratch / "sysroot")], cwd=scratch, text=True,
                              env={**os.environ, "PATH": f"{scratch / 'bin'}{os.pathsep}{os.environ['PATH']}", "BAD": bad}, capture_output=True)
        return scratch / "sysroot", done

    def test_it_is_complete(self):
        for curl in ("curl/curl.h", "multiarch/curl/curl.h"):
            with self.subTest(curl=curl):
                sysroot, done = self.make("alsa/asoundlib.h", curl)
                self.assertEqual((done.returncode, done.stderr), (0, ""))
                self.assertIn("sysroot is ready", done.stdout)
                self.assertEqual((sysroot / "usr/include/alsa/asoundlib.h").read_text(), "alsa/asoundlib.h")
                self.assertEqual(subprocess.run(["make", "-s", "-C", ROOT, "check-sysroot", f"SYSROOT={sysroot}"]).returncode, 0)

    def test_a_missing_package_is_named(self):
        for package, headers in (("libasound2-dev", ["curl/curl.h"]), ("libcurl4-openssl-dev", ["alsa/asoundlib.h"])):
            with self.subTest(package=package):
                _, done = self.make(*headers)
                self.assertEqual((done.returncode, done.stderr), (1, f"Install {package} before creating the sysroot.\n"))
                self.assertNotIn("ready", done.stdout)

    def test_a_download_with_another_checksum_is_not_used(self):
        """Nothing else says that the firmware and Debian's files, which go into the program, are the right ones."""
        for bad in ("firmware.zip", "libc6-dev_2.28-10+deb10u1_mipsel.deb", "linux-libc-dev_4.19.249-2_mipsel.deb"):
            with self.subTest(bad=bad):
                sysroot, done = self.make("alsa/asoundlib.h", "curl/curl.h", bad=bad)
                self.assertNotEqual(done.returncode, 0)
                self.assertNotIn("ready", done.stdout)
                self.assertFalse(sysroot.exists())

    def test_the_readme_names_what_ci_installs(self):
        readme = re.search(r"^sudo apt install (.*)", (ROOT / "README.md").read_text(encoding="utf-8"), re.M)[1].split()
        ci = re.search(r"apt-get install -y (clang .*)", (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8"))[1].split()
        self.assertEqual(set(ci) - set(readme), {"file", "python3-flask", "python3-requests"})     # for its checks alone


if __name__ == "__main__":
    unittest.main()
