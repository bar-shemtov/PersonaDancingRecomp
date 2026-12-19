#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the per-title settings file used by the in-game config menu.

Builds core/ps4_config.c and core/ps4_input_map.c from the local runtime sources with config_fixture.c (param.sfo access
replaced by stubs) and runs it in a fresh scratch directory. The game is not launched.

Checks: built-in defaults; parsing of a full and a partial file; rejection with a line number of
unknown keys/sections, bad values, frameRateCap other than 30/60/120/240, renderHeight off the 540..2160 / 180 grid,
windowHeight off 0 or 360..4320 in multiples of 9, a non-boolean fullscreen, graphics options out of range
(scalingFilter 0/1, sharpness 0..10, anisotropicFiltering 0/2/4/8/16, antiAliasing 0/1), duplicates and broken syntax;
format/parse and save/load round trips (directories created, no temporary file left); environment
precedence (PS4_NEO_MODE, PS4_PERF_OVERLAY, PS4_METAL_HUD over MTL_HUD_ENABLED, PS4_FRAME_RATE_CAP,
PS4_RENDER_HEIGHT, PS4_FULLSCREEN, PS4_WINDOW_HEIGHT; malformed values ignored)
and that saving never writes an environment override; a malformed file is not overwritten; the
[input], [input.keyboard] and [input.pad] sections (controller choice, the game-menu mouse switch, bindings for every PS4 input:
strings with escapes, lists, empty lists, unknown/reserved/duplicate sources rejected) and their
format/parse and save/load round trips; the default path (PS4_CONFIG_PATH, then ~/Library/Application Support/PS4Recomp/<TITLE_ID>/config.toml).

Usage: python3 tests/runtime/config_test.py [--build-dir DIR]
"""
import argparse
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
CORE = REPO / "local/ps4recomp-full/pkg/runtime/core"
TOOLS = REPO / "tests/runtime"
DEFAULT_BUILD = REPO / "local/config-test-build"


def run(command):
    print("+", shlex.join(str(c) for c in command), flush=True)
    return subprocess.run(command, cwd=REPO, capture_output=True, text=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD)
    args = parser.parse_args()
    build_dir = args.build_dir
    build_dir.mkdir(parents=True, exist_ok=True)
    fixture = build_dir / "config_fixture"
    scratch = build_dir / "scratch"
    if scratch.exists():
        shutil.rmtree(scratch)
    scratch.mkdir()

    build = run(["clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{CORE}", "-o", str(fixture),
                 *(["-D_GNU_SOURCE"] if sys.platform == "linux" else []),
                 str(TOOLS / "config_fixture.c"), str(CORE / "ps4_config.c"),
                 str(CORE / "ps4_input_map.c"), "-lm"])
    if build.returncode != 0:
        sys.exit(f"fixture build failed:\n{build.stderr}")

    result = run([str(fixture), str(scratch)])
    sys.stdout.write(result.stdout)
    sys.stdout.write(result.stderr)
    if result.returncode != 0:
        sys.exit(f"config checks failed (exit {result.returncode})")
    summary = [line for line in result.stdout.splitlines() if line.startswith("SUMMARY")]
    if not summary or " fail=0" not in summary[-1]:
        sys.exit("config checks did not report fail=0")
    print("config checks passed:", summary[-1])


if __name__ == "__main__":
    main()
