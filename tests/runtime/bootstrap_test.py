#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Execute production bootstrap plus locally extracted AOT allocator bodies.

No game-derived source is tracked. Run from the repo root; outputs stay ignored.
Service doubles validate the boundary contract, not real Orbis service semantics.
"""
import argparse
import hashlib
from pathlib import Path
import re
import signal
import subprocess

import game_build


def function(source: str, name: str) -> str:
    match = re.search(r"^void " + re.escape(name) + r"\([^;\n]*\) \{", source, re.M)
    if match is None:
        raise ValueError(f"missing function definition: {name}")
    # These selected bodies have no braces in string literals/comments.
    start = match.start()
    depth = 0
    for i in range(source.index("{", start), len(source)):
        depth += (source[i] == "{") - (source[i] == "}")
        if depth == 0:
            return source[start:i + 1] + "\n"
    raise ValueError(f"unterminated function: {name}")


def newest_build(root: Path) -> Path:
    """Newest generated P3D build that carries the runtime and guest chunks."""
    builds = [p for p in game_build.builds(root)
              if (p / "runtime/core/recomp_runtime.c").is_file() and (p / "code_094.c").is_file()]
    if not builds:
        game_build.missing("no generated/p3d/<build> with runtime/core/recomp_runtime.c and code_094.c")
    return max(builds, key=lambda p: (p / "runtime/core/recomp_runtime.c").stat().st_mtime)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=None,
                        help="generated P3D build directory (default: newest under generated/p3d)")
    parser.add_argument("--baseline", action="store_true",
                        help="prove duplicate initialization using ORIGINAL runtime")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    full = (args.build if args.build is not None else newest_build(root)).resolve()
    print(f"build {full}")
    runtime = full / "runtime/core/recomp_runtime.c"
    output = root / "local/p3d/boot/bootstrap-fixture"
    output.mkdir(parents=True, exist_ok=True)
    source = runtime.read_text()
    bodies = "\n".join(function(source, name) for name in (
        "recomp_register_fn", "recomp_init_process_param", "recomp_unimplemented_shim"))
    (output / "bootstrap_runtime.inc").write_text(bodies)
    guest = []
    # Chunk numbering differs between builds, so locate each definition by name.
    for name in ("fn_0x142e360", "fn_0x282490"):
        matches = [p for p in sorted(full.glob("code_*.c"))
                   if re.search(r"^void " + re.escape(name) + r"\([^;\n]*\) \{", p.read_text(), re.M)]
        if len(matches) != 1:
            raise SystemExit(f"{name} must be defined in exactly one chunk of {full}: {matches}")
        path = matches[0]
        guest.append(function(path.read_text(), name))
        print(f"input {path.relative_to(root)} sha256={hashlib.sha256(path.read_bytes()).hexdigest()}")
    (output / "bootstrap_guest.inc").write_text("\n".join(guest))
    print(f"runtime {runtime} sha256={hashlib.sha256(runtime.read_bytes()).hexdigest()}")
    binary = output / "bootstrap_fixture"
    command = ["clang", "-std=c11", "-O0", "-g", "-fsanitize=address,undefined",
               "-I", str(full / "runtime/core"), "-I", str(output),
               str(root / "tests/runtime/bootstrap_fixture.c"), "-o", str(binary)]
    print("compile:", " ".join(command))
    subprocess.run(command, check=True)
    cases = {"success": None, "named": None,
             "missing": "FATAL: Missing libc _malloc_init",
             "reject": "failed with status=0x1",
             "invalid": "failed with status=0x1",
             "shim": "caller RIP=0x123456",
             "shim-overflow": "caller RIP=0x0"}
    if args.baseline:
        cases = {"duplicate": None}
    for mode, diagnostic in cases.items():
        result = subprocess.run([str(binary), mode], capture_output=True, text=True)
        if diagnostic is None:
            assert result.returncode == 0, (mode, result.returncode, result.stdout, result.stderr)
            expected = "PASS: original bootstrap initializes twice" if args.baseline else "PASS: libc owns one app init"
            assert expected in result.stdout
        else:
            assert result.returncode == -signal.SIGABRT, (mode, result.returncode, result.stderr)
            assert diagnostic in result.stderr, (mode, result.stderr)
            assert "Registers:" in result.stderr
            if mode.startswith("shim"):
                assert "RAX=0x000000000000feed" in result.stderr
                expected_rsp = "0xfffffffffffffffc" if mode == "shim-overflow" else "0x0000000001f00000"
                assert f"RSP={expected_rsp}" in result.stderr
        assert "runtime error:" not in result.stderr and "ERROR: AddressSanitizer" not in result.stderr
        print(f"PASS {mode}: exit={result.returncode}" + (f"; {diagnostic}" if diagnostic else ""))


if __name__ == "__main__":
    main()
