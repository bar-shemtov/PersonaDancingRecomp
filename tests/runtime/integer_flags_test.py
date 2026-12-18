#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare ARM64 helpers/executed lifter output against x86_64 original instructions.

Run from the repository root. Uses installed clang/Rosetta and offline Go only.
Synthetic emitted code and binaries stay ignored; no game input is needed.
"""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys

import game_build


def run(command, **kwargs):
    print("run:", " ".join(map(str, command)), flush=True)
    return subprocess.run(list(map(str, command)), check=True, **kwargs)


def newest_build(root):
    """Newest generated P3D build that carries the runtime header mirror."""
    builds = [p for p in game_build.builds(root) if (p / "runtime/core/recomp_context.h").is_file()]
    if not builds:
        game_build.missing("no generated/p3d/<build> with runtime/core/recomp_context.h: generated header "
                           "mirror check", whole_test=False)
        return None
    return max(builds, key=lambda p: (p / "runtime/core/recomp_context.h").stat().st_mtime)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=None,
                        help="generated P3D build directory (default: newest under generated/p3d)")
    parser.add_argument("--skip-overlay-check", action="store_true",
                        help="DEVELOPMENT ONLY: skip refresh_boot_overlay.py --check (prints a warning)")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    source = root / "tests/runtime"
    local = root / "local/ps4recomp-full"
    output = root / "local/p3d/boot/integer-flags"
    output.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, GOTOOLCHAIN="local", GOPROXY="off", GOSUMDB="off")
    header = local / "pkg/runtime/core/recomp_context.h"
    build = args.build if args.build is not None else newest_build(root)
    if build is not None:
        print(f"build {build.resolve()}")
        generated = build.resolve() / "runtime/core/recomp_context.h"
        assert header.read_bytes() == generated.read_bytes(), "runtime header mirror differs"
    # The overlay is verified by the single source of truth, refresh_boot_overlay.py --check
    # (pristine PS4Recomp + runtime/boot/p3d-boot.patch must equal local/ps4recomp-full).
    if args.skip_overlay_check:
        print("WARNING: --skip-overlay-check: overlay NOT verified; development run only", flush=True)
    else:
        run([sys.executable, root / "tools/refresh_boot_overlay.py", "--check"], cwd=root)
        print("PASS: overlay (refresh_boot_overlay.py --check)" + ("; generated header mirror" if build else ""))
    run(["go", "test", "-mod=vendor", "./pkg/lifter"], cwd=local, env=env)
    run(["go", "vet", "-mod=vendor", "./pkg/lifter"], cwd=local, env=env)
    run(["go", "vet", "-mod=vendor", source / "integer_flags_emit.go"], cwd=local, env=env)
    emitted = run(["go", "run", "-mod=vendor", source / "integer_flags_emit.go"],
                  cwd=local, env=env, capture_output=True).stdout
    (output / "integer_flags_lifted.inc").write_bytes(emitted)
    common = ["xcrun", "clang", "-std=c11", "-O2", "-g", "-Wall", "-Wextra",
              "-Werror", "-I", header.parent, "-I", output, source / "integer_flags_fixture.c"]
    arm = output / "integer_flags_arm64"
    oracle = output / "integer_flags_x86_64"
    run(common + ["-arch", "arm64", "-fsanitize=undefined", "-fno-sanitize-recover=all", "-o", arm])
    run(common + ["-arch", "x86_64", "-mno-red-zone", "-DINTEGER_FLAGS_ORACLE", "-o", oracle])
    actual = run(["arch", "-arm64", arm], capture_output=True)
    expected = run(["arch", "-x86_64", oracle], capture_output=True)
    assert actual.stdout == expected.stdout, "ARM64/x86_64 result/defined flag streams differ"
    assert actual.stderr == expected.stderr, (actual.stderr, expected.stderr)
    assert len(actual.stdout) % 16 == 0
    count = len(actual.stdout) // 16
    assert count == 1474134, count
    print(actual.stderr.decode().strip())
    print(f"PASS: {count} ARM64 helpers + executed lifter/original instruction/model comparisons")
    print(f"result stream sha256={hashlib.sha256(actual.stdout).hexdigest()}")
    for path in (header, local / "pkg/lifter/alu.go", output / "integer_flags_lifted.inc"):
        print(f"input {path.relative_to(root)} sha256={hashlib.sha256(path.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
