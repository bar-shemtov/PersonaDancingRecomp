#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Builds and runs the GCN -> MSL translator and Metal executor fixture.

The fixture compiles ps4_gcn_msl.mm (translator and executor) with
gcn_msl_fixture.mm and runs hand-assembled synthetic shaders over two guest
memory windows. The real P3D boot compute shader dwords are read at runtime from
a local launch log, only when that file exists. They are passed to the fixture on
its command line and are never copied into the repository.

Usage:
  python3 tests/runtime/gcn_msl_test.py [--print-msl] [--log PATH]

Requires macOS with the Metal framework and clang++.
"""

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
LIB_DIR = REPO / "local/ps4recomp-full/pkg/runtime/modules/libSceGnmDriver"
TRANSLATOR = LIB_DIR / "ps4_gcn_msl.mm"
BATCH = LIB_DIR / "ps4_gcn_batch.mm"
FIXTURE = REPO / "tests/runtime/gcn_msl_fixture.mm"
# attempt-23 is the launch log named by the task; it is absent in this checkout.
# attempt-27 holds the same boot compute shader dwords (checked against the decode).
LOG_CANDIDATES = [
    REPO / "local/p3d/boot/attempt-23/launch.log",
    REPO / "local/p3d/boot/attempt-27/launch.log",
]
BOOT_LINE = re.compile(r"shader dwords (beeb03ff(?: [0-9a-f]{8})+)")


def find_boot_dwords(explicit):
    candidates = [explicit] if explicit else LOG_CANDIDATES
    for path in candidates:
        if not path or not path.is_file():
            continue
        with path.open("r", errors="replace") as fh:
            for line in fh:
                match = BOOT_LINE.search(line)
                if match:
                    return path, match.group(1)
    return None, None


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--print-msl", action="store_true", help="print generated MSL per test")
    parser.add_argument("--log", type=Path, help="launch log to read the boot shader dwords from")
    args = parser.parse_args()

    for required in (TRANSLATOR, FIXTURE):
        if not required.is_file():
            print(f"missing {required}", file=sys.stderr)
            return 2
    if not shutil.which("clang++"):
        print("clang++ not found", file=sys.stderr)
        return 2

    build_dir = Path(tempfile.mkdtemp(prefix="gcn-msl-"))
    binary = build_dir / "gcn_msl_fixture"
    build = [
        "clang++", "-std=c++17", "-fobjc-arc", "-O1", "-Wall", "-Wno-unused-const-variable",
        f"-I{LIB_DIR}", str(FIXTURE), str(TRANSLATOR), str(BATCH),
        "-framework", "Foundation", "-framework", "Metal",
        "-o", str(binary),
    ]
    result = subprocess.run(build, capture_output=True, text=True)
    if result.returncode != 0:
        print(result.stdout)
        print(result.stderr, file=sys.stderr)
        print("BUILD FAILED")
        return 1
    print(f"built {binary.name} ({build_dir})")

    log_path, boot_hex = find_boot_dwords(args.log)
    run_args = [str(binary)]
    if boot_hex:
        print(f"real boot shader dwords from {log_path.relative_to(REPO)} ({len(boot_hex.split())} dwords)")
        run_args.append(boot_hex)
    else:
        print("real boot shader log not found; real-shader check skipped")
    if args.print_msl:
        run_args.append("--print-msl")

    run = subprocess.run(run_args, capture_output=True, text=True, timeout=600)
    print(run.stdout, end="")
    if run.stderr:
        print(run.stderr, file=sys.stderr, end="")
    passed = sum(1 for line in run.stdout.splitlines() if line.startswith("PASS "))
    failed = sum(1 for line in run.stdout.splitlines() if line.startswith("FAIL "))
    if run.returncode != 0 or failed or passed == 0:
        print(f"RESULT: FAILED (pass={passed} fail={failed} rc={run.returncode})")
        return 1
    print(f"RESULT: PASSED (pass={passed} fail=0)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
