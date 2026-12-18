#!/usr/bin/env python3
"""Regenerate runtime/boot/p3d-boot.patch from local/ps4recomp-full and verify it.

The overlay is every change in the local translator copy relative to pinned
PS4Recomp, excluding go.mod (lowered only for the local toolchain) and
pkg/disasm/boot_bounds_test.go (copied from tests/runtime by the build).

--check   verify that the committed patch reproduces local/ps4recomp-full.
--only P  refresh only path P (repeatable) from local; every other file keeps
          its state from the committed patch. Use this while other work in
          local/ps4recomp-full is unfinished.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile

BASE = "63510f6384ba362af89491900f631172483b5eea"
EXCLUDE = ("go.mod", "pkg/disasm/boot_bounds_test.go")
ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "local/ps4recomp-full"
PATCH = ROOT / "runtime/boot/p3d-boot.patch"
HEADER = ("From: PersonaDancing-recomp P3D boot overlay\n"
          "Subject: Boot the full P3D executable to an open macOS window\n"
          f"Base: PS4Recomp {BASE} (https://github.com/wie-project/PS4Recomp)\n"
          "Copyright: Copyright 2026 the PS4Recomp authors (wie-project; no upstream copyright line) for the\n"
          "  patched PS4Recomp files; changes by the PersonaDancing-recomp contributors; files adapted from\n"
          "  shadPS4 carry their own SPDX-FileCopyrightText lines\n"
          "License: GPL-2.0 (PS4Recomp's LICENSE; most patched files carry no \"or later\" grant, so the\n"
          "  patched tree is GPL-2.0-only as a whole). Our additions are GPL-2.0-or-later or\n"
          "  GPL-2.0-only and so compatible with it.\n\n")


def git(*args, cwd, check=True):
    return subprocess.run(["git", *args], cwd=cwd, capture_output=True, text=True, check=check).stdout


def pristine_repo(temp: str) -> Path:
    """Pinned PS4Recomp pkg/ exported into a fresh repository with one commit."""
    archive = subprocess.run(["git", "-C", str(ROOT / "references/PS4Recomp"), "archive", BASE, "pkg"],
                             capture_output=True, check=True).stdout
    tree = Path(temp) / "tree"
    tree.mkdir()
    tar_path = Path(temp) / "base.tar"
    tar_path.write_bytes(archive)
    with tarfile.open(tar_path) as tar:
        tar.extractall(tree, filter="data")
    git("init", "-q", cwd=tree)
    git("add", "-A", cwd=tree)
    # No detached `git maintenance run --auto` after the commit: it writes into .git while the temporary
    # directory is being removed ("Directory not empty").
    git("-c", "user.name=overlay", "-c", "user.email=overlay@localhost", "-c", "maintenance.auto=false",
        "-c", "gc.auto=0", "commit", "-q", "-m", "base", cwd=tree)
    return tree


def full_overlay() -> str:
    """Every pkg/ difference between pinned PS4Recomp and local/ps4recomp-full."""
    with tempfile.TemporaryDirectory() as temp:
        tree = pristine_repo(temp)
        shutil.rmtree(tree / "pkg")
        shutil.copytree(SOURCE / "pkg", tree / "pkg",
                        ignore=lambda directory, names: [n for n in names if n == ".git" or
                                                         Path(directory, n) == SOURCE / EXCLUDE[1]])
        git("add", "-A", cwd=tree)
        return HEADER + git("diff", "--cached", "HEAD", cwd=tree)


def partial_overlay(only: list[str]) -> str:
    with tempfile.TemporaryDirectory() as temp:
        tree = pristine_repo(temp)
        git("apply", str(PATCH), cwd=tree)
        for path in only:
            source = SOURCE / path
            if path in EXCLUDE or not path.startswith("pkg/"):
                raise SystemExit(f"--only path must be an overlay path under pkg/: {path}")
            if source.is_file():
                (tree / path).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, tree / path)
            elif (tree / path).exists():
                (tree / path).unlink()
            else:
                raise SystemExit(f"--only path exists neither locally nor in the overlay: {path}")
        git("add", "-A", cwd=tree)
        return HEADER + git("diff", "--cached", "HEAD", cwd=tree)


def mismatches(patch: Path, only: list[str] | None) -> list[str]:
    """Apply patch to pristine PS4Recomp and compare with what it should reproduce."""
    with tempfile.TemporaryDirectory() as temp:
        tree = pristine_repo(temp)
        git("apply", str(patch), cwd=tree)
        if only is None:
            result = subprocess.run(["diff", "-rq", "-x", ".git", "-x", "boot_bounds_test.go",
                                     str(tree / "pkg"), str(SOURCE / "pkg")], capture_output=True, text=True)
            return [line for line in result.stdout.splitlines() if line]
        problems = []
        for path in only:
            local = SOURCE / path
            produced = tree / path
            if local.is_file() != produced.is_file() or (
                    local.is_file() and local.read_bytes() != produced.read_bytes()):
                problems.append(f"{path} differs from local")
        return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="verify the committed patch only")
    parser.add_argument("--only", action="append", help="pkg/ path to refresh from local (repeatable)")
    args = parser.parse_args()
    if args.check and args.only:
        parser.error("--check and --only are exclusive")
    if not args.check:
        PATCH.write_text(partial_overlay(args.only) if args.only else full_overlay())
    problems = mismatches(PATCH, args.only)
    if problems:
        print("Overlay does not reproduce local/ps4recomp-full:", *problems, sep="\n  ", file=sys.stderr)
        return 1
    scope = "selected paths" if args.only else "local/ps4recomp-full"
    print(f"Overlay reproduces {scope} from PS4Recomp {BASE[:7]}: {PATCH.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
