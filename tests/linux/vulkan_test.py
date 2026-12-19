#!/usr/bin/env python3
"""Manual Linux Vulkan clear and readback. No game files or shader compiler.

Use --fetch once for the pinned headers. The default picks AMD first, then another
hardware GPU. Use --device intel for integrated graphics or --device software for
a CPU-only diagnostic. Add --window to present and resize on the active SDL3
video driver. Supply --sdl-include DIR if SDL3 headers are outside the system path.
This runner acquires the project game lock itself.
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import bootstrap
from boot_probe import acquire_game_lock
from linux_preflight import c_compiler


def headers(build, out, fetch):
    name = "Vulkan-Headers"
    url, pin = bootstrap.gpu.GIT_DEPS[name]
    repo = bootstrap.REFS / name
    if bootstrap.git_head(repo) != pin:
        repo = build / name
        if fetch and not repo.exists():
            bootstrap.fetch(repo, url, pin, False)
        if not repo.exists():
            raise SystemExit(f"Missing {name} at {pin}. Run with --fetch to download the headers.")
        if bootstrap.git_head(repo) != pin:
            raise SystemExit(f"{repo} is not at {pin}. Existing checkout left untouched.")
    # Compile against the pinned tree even if the checkout has local edits.
    archive = out / "headers.tar"
    subprocess.run(["git", "-C", repo, "archive", "-o", archive, pin, "include"], check=True)
    with tarfile.open(archive) as source:
        source.extractall(out, filter="data")
    print(f"{name} {pin}", flush=True)
    return out / "include"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fetch", action="store_true", help="fetch missing Vulkan headers only")
    parser.add_argument("--device", choices=("auto", "amd", "intel", "software"), default="auto")
    parser.add_argument("--window", action="store_true", help="also present to an SDL3 window and resize")
    parser.add_argument("--restore", action="store_true", help="also require observable minimize and restore")
    parser.add_argument("--sdl-include", type=Path, help="directory containing SDL3/SDL.h")
    args = parser.parse_args()
    if (args.restore or args.sdl_include) and not args.window:
        parser.error("--restore and --sdl-include require --window")
    if sys.platform != "linux":
        parser.error("requires Linux")
    compiler, detail = c_compiler()
    if not compiler:
        raise SystemExit(detail)
    build = ROOT / "build/linux/vulkan"
    build.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=build) as temp:
        out = Path(temp)
        include = headers(build, out, args.fetch)
        binary = out / "vulkan_fixture"
        extra = []
        if args.window:
            if args.sdl_include:
                extra.extend(["-I", args.sdl_include])
            extra.extend(["-DTEST_WINDOW", "-I", ROOT / "runtime/linux",
                          ROOT / "runtime/linux/vulkan_window.c", "-l:libSDL3.so.0"])
        # The loader SONAME is available even without a development symlink.
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", include,
                        ROOT / "tests/linux/vulkan_fixture.c", *extra, "-l:libvulkan.so.1", "-o", binary], check=True)
        command = [binary, args.device]
        if args.restore:
            command.append("restore")
        with acquire_game_lock():
            return subprocess.run(command, timeout=30).returncode


if __name__ == "__main__":
    raise SystemExit(main())
