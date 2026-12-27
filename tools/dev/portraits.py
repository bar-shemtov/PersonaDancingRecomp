#!/usr/bin/env python3
"""Draw the Persona 3 cast's portraits for Persona 5's main menu (docs/dev/combined-games.md).

    python3 tools/dev/portraits.py --renders local/portrait/renders --preview local/portrait/preview \\
        --output local/ps4recomp-full/pkg/runtime/games/p3d/p3d_portrait_data.c

The renders are pictures of the game's window (2304 x 1328, <dancer>.png): COLLECTION > CHARACTER in Persona 3's
menus, View Mode, at a moment of the dance that suits the dancer. Each gets the black and white look of the game's
own portraits and a drawn pattern (tools/dev/portrait_ink.c). Needs clang and ffmpeg.
"""

from __future__ import annotations

import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import tempfile

INK = Path(__file__).with_name("portrait_ink.c")
POINTS = 1024
# dancer: left, top and size of the part to use, then settings of the ink; hr, hg, hb = the hair's (or a shirt's)
# color that is drawn by its own brightness, hl = how much brighter than around it white is.
PORTRAITS = {
    101: "980 40 430 hr=45 hg=60 hb=100 passes=1",
    102: "960 85 440 hr=150 hg=80 hb=45 hl=6",
    103: "930 40 530 hr=48 hg=61 hb=105 hl=-9",
    104: "950 75 440 hr=165 hg=175 hb=185 hl=-5",
    105: "935 130 430 hr=130 hg=30 hb=40 hl=4",
    106: "920 190 450 hr=80 hg=120 hb=130 hl=-4",
    107: "905 135 440",
    108: "945 395 365 fd=5",
    111: "865 60 520 bm=236 T=140 fd=4 dk=22",
}


def number(value: int) -> bytes:
    out = bytearray()
    while value > 127:
        out.append(value & 127 | 128)
        value >>= 7
    out.append(value)
    return bytes(out)


def encode(points: bytes) -> bytes:
    """How many points are the same as those above, then 3 * count + value for the ones after, and so on."""
    above = bytes(POINTS) + points[:-POINTS]
    out, at, end = bytearray(), 0, len(points)
    while True:
        start = at
        while at < end and points[at] == above[at]:
            at += 1
        out += number(at - start)
        if at == end:
            return bytes(out)
        start = at
        while at < end and points[at] == points[start] != above[at]:
            at += 1
        out += number((at - start) * 3 + points[start])


def draw(dancer: int, renders: Path, ink: Path, work: Path) -> bytes:
    source = renders / f"{dancer}.png"
    size = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "stream=width,height", "-of", "csv=p=0", source],
                          check=True, capture_output=True, text=True).stdout.strip().split(",")
    raw, out = work / f"{dancer}.rgb", work / f"{dancer}.points"
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", source, "-f", "rawvideo", "-pix_fmt", "rgb24", raw], check=True)
    subprocess.run([ink, raw, *size, out, str(dancer), *PORTRAITS[dancer].split()], check=True)
    return out.read_bytes()


def preview(points: bytes, path: Path) -> None:
    """On the menu's red."""
    colors = {0: b"\xd0\x10\x20", 1: b"\0\0\0", 2: b"\xff\xff\xff"}
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{POINTS}x{POINTS}",
                    "-i", "-", "-vf", "scale=512:512:flags=area", path], input=b"".join(colors[p] for p in points), check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--renders", type=Path, required=True, help="folder with <dancer>.png")
    parser.add_argument("--output", type=Path, required=True, help="p3d_portrait_data.c to write")
    parser.add_argument("--preview", type=Path, help="folder for a PNG of each portrait")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        ink = work / "ink"
        subprocess.run(["clang", "-O2", "-o", ink, INK, "-lm"], check=True)
        with ThreadPoolExecutor(5) as pool:
            pictures = list(pool.map(lambda dancer: draw(dancer, args.renders, ink, work), PORTRAITS))
    lines = ["// The Persona 3 cast's portraits, written by tools/dev/portraits.py (their form: p3d_portraits.c).",
             '#include "p3d_portraits.h"', "", "const P3dPortrait p3d_portraits[] = {"]
    for dancer, points in zip(PORTRAITS, pictures):
        text = base64.b64encode(encode(points)).decode().rstrip("=")
        lines.append(f"    {{{dancer},")
        lines += [f'     "{text[i:i + 110]}"' for i in range(0, len(text), 110)]
        lines[-1] += "},"
        if args.preview:
            args.preview.mkdir(parents=True, exist_ok=True)
            preview(points, args.preview / f"{dancer}.png")
    lines += ["};", "const size_t p3d_portrait_count = sizeof p3d_portraits / sizeof p3d_portraits[0];", ""]
    args.output.write_text("\n".join(lines))
    print(f"{args.output}: {len(PORTRAITS)} portraits, {args.output.stat().st_size} bytes")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
