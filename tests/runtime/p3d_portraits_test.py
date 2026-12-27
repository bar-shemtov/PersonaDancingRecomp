#!/usr/bin/env python3
"""Exercise the Persona 3 cast's portraits in Persona 5's main menu without a game or GPU."""
import base64
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "tools/dev"))
from portraits import POINTS, encode  # noqa: E402

runtime = root / "local/ps4recomp-full/pkg/runtime"
out = root / "local/p3d-config-test/portraits"
out.mkdir(parents=True, exist_ok=True)
# A drawn sample: clear, black and white areas, a slope and single points, and the corners.
points = bytearray(POINTS * POINTS)
for y in range(POINTS):
    for x in range(POINTS):
        if x + y < 300 or (x > 900 and y > 900):
            points[y * POINTS + x] = 1
        elif 200 < x < 700 and 300 < y < 800 - x // 3:
            points[y * POINTS + x] = 2 if (x // 40 + y // 56) % 2 else 1
        elif x % 97 == 5 and y % 89 == 7:
            points[y * POINTS + x] = 2
(out / "sample.points").write_bytes(points)
text = base64.b64encode(encode(bytes(points))).decode().rstrip("=")
(out / "sample.txt").write_text(text)
flags = ["-DPS4_LINUX_CPU"] if sys.platform == "linux" else []
subprocess.run(["cc", "-std=gnu11", "-O2", "-Wall", "-Werror", *flags,
                *(f"-I{runtime / p}" for p in ("core", "games/p3d", "kernel/vfs")),
                Path(__file__).with_name("p3d_portraits_fixture.c"), runtime / "games/p3d/p3d_portrait_data.c",
                "-pthread", "-o", out / "fixture"], check=True)
subprocess.run([out / "fixture", out / "sample.txt", out / "sample.points"], check=True)
