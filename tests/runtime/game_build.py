# SPDX-License-Identifier: GPL-2.0-or-later
"""Shared handling for runtime tests that read a game-derived build under generated/p3d.

A few tests take compile flags or translated functions from a local P3D build, which only exists on a
machine with the owner's own game files. Without such a build the test fails, unless the environment
variable PS4RECOMP_NO_GAME=1 declares that this machine has no game files at all (CI): then the test
prints a SKIP line and exits 0, or skips only the part that needs the build. See docs/dev/testing.md.
"""
import os
from pathlib import Path

NO_GAME = "PS4RECOMP_NO_GAME"


def builds(root: Path) -> list[Path]:
    """Every directory under generated/p3d (none when the folder is missing)."""
    generated = root / "generated/p3d"
    return sorted(path for path in generated.iterdir() if path.is_dir()) if generated.is_dir() else []


def missing(message: str, whole_test: bool = True) -> None:
    """No usable generated build. Under PS4RECOMP_NO_GAME=1: print a SKIP line and exit 0 (whole_test)
    or return so the test goes on without the build-dependent part. Otherwise fail with message."""
    if os.environ.get(NO_GAME) == "1":
        part = "" if whole_test else "part of the test: "
        print(f"SKIP: {part}{message} ({NO_GAME}=1: no game-derived build on this machine)", flush=True)
        if whole_test:
            raise SystemExit(0)
        return
    raise SystemExit(f"{message} (build one from your own game files; {NO_GAME}=1 skips this)")
