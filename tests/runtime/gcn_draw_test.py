#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Builds and runs the draw executor fixture (ps4_gcn_draw.mm).

The fixture compiles ps4_gcn_draw.mm with gcn_draw_fixture.mm and ps4_gpu_tiling.c.
Shaders are hand-written MSL with the translator contract signatures. Guest memory is
synthetic. Expected pixels come from CPU code in the fixture. No game bytes are used.

Checks: RECTLIST exact coverage and gradient, TRILIST and TRISTRIP coverage with
perspective interpolation against a separate CPU rasterizer, COLOR_8_8_8_8 ALT,
COLOR_2_10_10_10 STD and ALT, COLOR_10_11_11 FLOAT with ROUND_MODE, one blend
(0x60010504), CB_COLOR_CONTROL MODE 0, CB_TARGET_MASK, and fail-closed negatives.

Usage:
  python3 tests/runtime/gcn_draw_test.py [--build-dir DIR]

Requires macOS with Metal, clang and clang++.
"""

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
LIB_DIR = REPO / "local/ps4recomp-full/pkg/runtime/modules/libSceGnmDriver"
DRAW_IMPL = LIB_DIR / "ps4_gcn_draw.mm"
TILING_IMPL = LIB_DIR / "ps4_gpu_tiling.c"
TRANSLATOR_IMPL = LIB_DIR / "ps4_gcn_msl.mm"
BATCH_IMPL = LIB_DIR / "ps4_gcn_batch.mm"
FIXTURE = REPO / "tests/runtime/gcn_draw_fixture.mm"


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--build-dir", type=Path, help="build output directory (default: a temporary directory)")
    args = parser.parse_args()

    for required in (DRAW_IMPL, TILING_IMPL, TRANSLATOR_IMPL, BATCH_IMPL, FIXTURE):
        if not required.is_file():
            print(f"missing {required}", file=sys.stderr)
            return 2
    for tool in ("clang", "clang++"):
        if not shutil.which(tool):
            print(f"{tool} not found", file=sys.stderr)
            return 2

    build_dir = args.build_dir or Path(tempfile.mkdtemp(prefix="gcn-draw-"))
    build_dir.mkdir(parents=True, exist_ok=True)
    tiling_obj = build_dir / "ps4_gpu_tiling.o"
    binary = build_dir / "gcn_draw_fixture"

    result = run(["clang", "-std=c11", "-O1", "-Wall", "-c", f"-I{LIB_DIR}", str(TILING_IMPL), "-o", str(tiling_obj)])
    if result.returncode != 0:
        print(result.stderr, file=sys.stderr)
        print("BUILD FAILED (tiling)")
        return 1

    result = run([
        "clang++", "-std=c++17", "-fobjc-arc", "-O1", "-Wall", "-Wno-unused-function",
        f"-I{LIB_DIR}", str(FIXTURE), str(DRAW_IMPL), str(TRANSLATOR_IMPL), str(BATCH_IMPL), str(tiling_obj),
        "-framework", "Foundation", "-framework", "Metal", "-o", str(binary),
    ])
    if result.returncode != 0:
        print(result.stdout)
        print(result.stderr, file=sys.stderr)
        print("BUILD FAILED")
        return 1
    print(f"built {binary} ")

    run_result = run([str(binary)])
    print(run_result.stdout, end="")
    if run_result.stderr:
        print(run_result.stderr, file=sys.stderr, end="")
    passed = sum(1 for line in run_result.stdout.splitlines() if line.startswith("PASS "))
    failed = sum(1 for line in run_result.stdout.splitlines() if line.startswith("FAIL "))
    if run_result.returncode != 0 or failed or passed == 0:
        print(f"RESULT: FAILED (pass={passed} fail={failed} rc={run_result.returncode})")
        return 1
    print(f"RESULT: PASSED (pass={passed} fail=0)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
