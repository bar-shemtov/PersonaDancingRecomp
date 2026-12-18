#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the PS4 surface tiling math (C, Metal Shading Language and a reference).

Builds and runs, with synthetic data only:
  - tiling_fixture: bijection, round trip, negative paths, and exact agreement of the
    surface size and of every logical element of each configuration with the development
    reference tiling_reference.c (written from shadPS4 sources only);
  - tiling_msl_harness: compiles ps4_tiling_msl_source() with the Metal compiler on
    this machine and compares the GPU offsets with the C implementation.

Usage: python3 tests/runtime/tiling_test.py [--build-dir DIR] [--skip-metal]
"""
import argparse
import shlex
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
IMPL_DIR = REPO / "local/ps4recomp-full/pkg/runtime/modules/libSceGnmDriver"
TOOLS = REPO / "tests/runtime"
DEFAULT_BUILD = REPO / "local/tiling-test-build"
# 16 unsupported tile modes, 9 argument/geometry/bits/fragment cases, 2 invalid-surface cases,
# 5 depth-init cases (tile mode, bits, split mismatch, geometry).
NEGATIVE_CHECKS = 32

# mode:bits_per_element:pitch_elements:height. Pitch and height are the P3D sizes
# (3840x2160 render target and scanout, 1920x1080 and 1024 pyramid levels), plus
# smaller and other-bpp cases for the implemented tile modes.
CONFIGS = [
    "10:32:3840:2160",
    "10:32:1920:1080",
    "10:32:1024:768",
    "10:8:512:256",
    "10:16:512:256",
    "10:64:1024:512",
    "14:32:3840:2160",
    "14:8:512:256",
    "14:64:512:256",
    "14:128:512:256",
    "13:32:3840:2160",
    "13:8:256:64",
    "8:32:3840:2160",
    "d0:32:3840:2160",
    "d1:32:1920:1080",
    "d2:32:1024:768",
    "d0:16:512:256",
    "d4:32:1024:512",
]


def run(command, cwd=REPO):
    print("+", shlex.join(str(c) for c in command), flush=True)
    return subprocess.run(command, cwd=cwd, capture_output=True, text=True)


def build(build_dir, skip_metal):
    build_dir.mkdir(parents=True, exist_ok=True)
    impl_src = IMPL_DIR / "ps4_gpu_tiling.c"
    fixture = build_dir / "tiling_fixture"
    result = run([
        "clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
        f"-I{IMPL_DIR}", "-o", str(fixture),
        str(TOOLS / "tiling_fixture.c"), str(TOOLS / "tiling_reference.c"), str(impl_src),
    ])
    if result.returncode != 0:
        sys.exit(f"fixture build failed:\n{result.stderr}")
    harness = None
    if not skip_metal:
        harness = build_dir / "tiling_msl_harness"
        result = run([
            "clang", "-fobjc-arc", "-Wall", "-Wextra", "-Wno-unused-parameter",
            "-framework", "Metal", "-framework", "Foundation",
            f"-I{IMPL_DIR}", "-o", str(harness),
            str(TOOLS / "tiling_msl_harness.m"), str(impl_src),
        ])
        if result.returncode != 0:
            sys.exit(f"Metal harness build failed:\n{result.stderr}")
    return fixture, harness


def check_fixture(fixture):
    result = run([str(fixture), *CONFIGS])
    lines = result.stdout.splitlines()
    for line in lines:
        print("  " + line)
    if result.stderr.strip():
        print(result.stderr.rstrip())
    summary = [line for line in lines if line.startswith("TILING_FIXTURE")]
    assert summary, "fixture produced no summary line"
    assert result.returncode == 0 and summary[-1].endswith("result=PASS"), summary[-1]
    config_lines = [line for line in lines if " config=" in line]
    assert len(config_lines) == len(CONFIGS), f"expected {len(CONFIGS)} configs, got {len(config_lines)}"
    assert all(line.startswith("PASS") for line in config_lines), "a configuration failed"
    negatives = [line for line in lines if " negative " in line]
    assert len(negatives) == NEGATIVE_CHECKS and all(line.startswith("PASS") for line in negatives), "negative paths"
    return summary[-1], len(config_lines), len(negatives)


def check_metal(harness):
    result = run([str(harness), *CONFIGS])
    lines = result.stdout.splitlines()
    for line in lines:
        print("  " + line)
    if result.stderr.strip():
        print(result.stderr.rstrip())
    assert result.returncode == 0, f"Metal harness exited {result.returncode}"
    summary = [line for line in lines if line.startswith("MSL_HARNESS")]
    assert summary and "result=PASS" in summary[-1], "Metal harness did not pass"
    assert any(line.startswith("MSL device=") and "compiled=ok" in line for line in lines), "MSL did not compile"
    return summary[-1]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD)
    parser.add_argument("--skip-metal", action="store_true", help="skip the Metal compile/agreement check")
    args = parser.parse_args()

    fixture, harness = build(args.build_dir, args.skip_metal)
    fixture_summary, configs, negatives = check_fixture(fixture)
    print(f"C fixture: {fixture_summary} (configs={configs}, negatives={negatives})")
    if harness is not None:
        print(f"Metal:     {check_metal(harness)}")
    else:
        print("Metal:     skipped")
    print("TILING_TEST result=PASS")


if __name__ == "__main__":
    main()
