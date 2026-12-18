#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the VideoOut scanout conversion used by sceVideoOutSubmitFlip.

Builds ps4_videoout_scanout.c (pure C) from the local runtime sources together with
ps4_gpu_tiling.c and runs videoout_present_fixture.c. Everything is synthetic: guest
bytes come from ps4_tiling_tile applied to a known pattern. The game is not launched.

Checks: tiled 3840x2160 and 256x64 in both 8-bit 8888 formats, linear with pitch
(3840 and a padded 200x50 case), one-byte-short guest bounds, unsupported formats and
tiling modes (fail closed, no output written), and invalid geometry.

Usage: python3 tests/runtime/videoout_present_test.py [--build-dir DIR]
"""
import argparse
import shlex
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
RUNTIME = REPO / "local/ps4recomp-full/pkg/runtime/modules"
GNM_DIR = RUNTIME / "libSceGnmDriver"
VO_DIR = RUNTIME / "libSceVideoOut"
TOOLS = REPO / "tests/runtime"
DEFAULT_BUILD = REPO / "local/videoout-present-test-build"


def run(command, cwd=REPO):
    print("+", shlex.join(str(c) for c in command), flush=True)
    return subprocess.run(command, cwd=cwd, capture_output=True, text=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD)
    args = parser.parse_args()
    build_dir = args.build_dir
    build_dir.mkdir(parents=True, exist_ok=True)
    fixture = build_dir / "videoout_present_fixture"

    build = run([
        "clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
        f"-I{GNM_DIR}", f"-I{VO_DIR}", "-o", str(fixture),
        str(TOOLS / "videoout_present_fixture.c"),
        str(VO_DIR / "ps4_videoout_scanout.c"),
        str(GNM_DIR / "ps4_gpu_tiling.c"),
    ])
    if build.returncode != 0:
        sys.exit(f"fixture build failed:\n{build.stderr}")

    result = run([str(fixture)])
    sys.stdout.write(result.stdout)
    sys.stdout.write(result.stderr)
    if result.returncode != 0:
        sys.exit(f"videoout present checks failed (exit {result.returncode})")
    summary = [line for line in result.stdout.splitlines() if line.startswith("SUMMARY")]
    if not summary or " fail=0" not in summary[-1]:
        sys.exit("videoout present checks did not report fail=0")
    print("videoout present checks passed:", summary[-1])


if __name__ == "__main__":
    main()
