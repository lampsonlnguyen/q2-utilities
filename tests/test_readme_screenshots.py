#!/usr/bin/env python3
"""The README's pictures: .github/workflows/readme-screenshots.yml is started by hand, so nobody notices when it no longer builds.

Runs the job's own script, from the program it writes to the pictures that program draws. What comes after needs Pillow."""
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WORKFLOW = (ROOT / ".github/workflows/readme-screenshots.yml").read_text(encoding="utf-8")

step = WORKFLOW.split("      - name: Capture actual app renderer\n        run: |\n", 1)[1].split("\n      - ", 1)[0]
script = "".join(line[10:] or "\n" for line in step.splitlines(keepends=True))
draw = script[script.index("mkdir -p build/captures\n"):script.index("mkdir -p docs/screenshots\n")]
shown = re.findall(r'src="docs/screenshots/(.+?)\.png"', (ROOT / "README.md").read_text(encoding="utf-8"))
published = re.findall(r'"([a-z-]+)"', re.search(r"names=\[(.+?)\]", WORKFLOW)[1])

with tempfile.TemporaryDirectory() as folder:
    Path(folder, "src").symlink_to(ROOT / "src")
    subprocess.run(["bash", "-ec", draw], cwd=folder, check=True)
    drawn = {path.stem: path.read_bytes() for path in Path(folder, "build/captures").glob("*.ppm")}

assert shown and sorted(drawn) == sorted(shown) == sorted(published), (sorted(drawn), shown, published)
for name, data in drawn.items():
    size, pixels = b"P6\n375 320\n255\n", data[15:]
    assert data.startswith(size) and len(pixels) == 375 * 320 * 3 and len(set(pixels)) > 2, name
assert len(set(drawn.values())) == len(drawn), "two tools look the same"
print(f"readme screenshots: all {len(drawn)} drawn, passed")
