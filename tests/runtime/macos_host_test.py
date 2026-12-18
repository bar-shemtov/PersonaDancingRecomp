#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Game-free native Cocoa/worker/fiber checks and reproducible macOS host overlay."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys

import game_build

MODULE = "pkg/runtime/modules/libSceVideoOut/"
PATHS = ("pkg/emitter/c_emitter.go", MODULE + "ps4_metal_screen.m",
         MODULE + "ps4_videoout.c", MODULE + "ps4_macos_host.h", MODULE + "ps4_macos_host.m")


def run(command, **kwargs):
    print("+", shlex.join(map(str, command)), flush=True)
    return subprocess.run(command, check=True, **kwargs)


def newest_build(root):
    """Newest generated P3D build that carries the runtime sources."""
    builds = [p for p in game_build.builds(root) if (p / "runtime/core/recomp_runtime.c").is_file()]
    if not builds:
        game_build.missing("no generated/p3d/<build> with runtime sources")
    return max(builds, key=lambda p: (p / "runtime/core/recomp_runtime.c").stat().st_mtime)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=None,
                        help="generated P3D build directory for --mirror-runtime (default: newest)")
    parser.add_argument("--mirror-runtime", action="store_true",
                        help="copy only owned module sources into the build; never main.c")
    parser.add_argument("--skip-overlay-check", action="store_true",
                        help="DEVELOPMENT ONLY: skip refresh_boot_overlay.py --check (prints a warning)")
    parser.add_argument("--probe", action="store_true",
                        help="run unsafe old-boundary Cocoa probe separately (outcome not assumed)")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    source = root / "local/ps4recomp-full"
    output = root / "local/p3d/boot/macos-host-fixture"
    output.mkdir(parents=True, exist_ok=True)
    # The overlay is verified by the single source of truth, refresh_boot_overlay.py --check
    # (pristine PS4Recomp + runtime/boot/p3d-boot.patch must equal local/ps4recomp-full).
    if args.skip_overlay_check:
        print("WARNING: --skip-overlay-check: overlay NOT verified; development run only", flush=True)
    else:
        run([sys.executable, root / "tools/refresh_boot_overlay.py", "--check"], cwd=root)
        print("PASS: overlay (refresh_boot_overlay.py --check)")
    if args.mirror_runtime:
        build = (args.build if args.build else newest_build(root)).resolve()
        target = build / "runtime/modules/libSceVideoOut"
        assert target.is_dir(), target
        for path in PATHS[1:]:
            (target / Path(path).name).write_bytes((source / path).read_bytes())
    module = source / MODULE
    fixtures = root / "tests/runtime"
    includes = ["-I" + str(module)]
    # Use the actual local runtime headers, not synthetic GuestContext definitions.
    includes += ["-I" + str(source / "pkg/runtime" / p) for p in
                 ("core", "kernel/equeue", "kernel/threading", "kernel/vfs", "modules/libScePad",
                  "modules/libSceGnmDriver")]
    # ps4_metal_screen.m reaches the config, settings menu, game mouse, SFO and pad
    # modules at link time, ps4_macos_host.m the address-layout choice (decision 0008);
    # compile those real sources rather than stubbing them.
    runtime = source / "pkg/runtime"
    screen_deps = [runtime / p for p in (
        "core/ps4_address_layout.c",
        "core/ps4_config.c", "core/ps4_game_mouse.c", "core/ps4_input_map.c", "core/ps4_sfo.c",
        "kernel/vfs/ps4_vfs.c", "modules/libSceVideoOut/ps4_settings_menu.m")]
    # Dependency sources are not owned by this fixture: compile them with warnings
    # reported but not fatal (the fixture's own sources stay under -Werror).
    dep_objects = []
    for src in screen_deps:
        obj = output / (src.name + ".o")
        run(["clang", "-arch", "arm64", "-g", "-O0", "-Wall", "-Wno-deprecated-declarations",
             "-Wno-unused-variable", "-Wno-unused-parameter", "-fobjc-arc", *includes,
             "-c", str(src), "-o", str(obj)])
        dep_objects.append(obj)
    flags = ["-arch", "arm64", "-g", "-O0", "-Wall", "-Wextra", "-Werror",
             "-Wno-deprecated-declarations", "-fsanitize=undefined"]
    binary = output / "macos_host_fixture"
    run(["clang", *flags, *includes, "-fobjc-arc", str(fixtures / "macos_host_fixture.m"),
         str(module / "ps4_macos_host.m"), str(module / "ps4_metal_screen.m"),
         *map(str, dep_objects),
         "-framework", "Cocoa", "-framework", "Metal", "-framework", "QuartzCore",
         "-o", str(binary)])
    for mode, status, text in (("normal", 37, "Guest worker returned status 37"),
                                ("quit", 130, "guest completion not established")):
        result = subprocess.run([str(binary), mode], capture_output=True, text=True, timeout=30)
        (output / f"{mode}.log").write_text(result.stdout + result.stderr)
        assert result.returncode == status and text in result.stderr, (mode, result.returncode, result.stderr)
        assert "runtime error:" not in result.stderr, result.stderr
        if mode == "normal":
            assert "PASS alternate worker stack" in result.stdout
        else:
            assert "Guest worker returned" not in result.stderr
        print(f"PASS {mode}: exit={status}; actual Cocoa/Metal host boundary")
    video_binary = output / "macos_host_videoout_fixture"
    # Existing runtime headers have unrelated unused inline parameters.
    # Real host clock/pause and scanout conversion sources (self-contained, no GPU backend).
    # The GPU/replay/dump/profiler symbols are narrow stubs in the fixture file.
    video_deps = [runtime / "core/ps4_host_pause.c", module / "ps4_videoout_scanout.c",
                  runtime / "modules/libSceGnmDriver/ps4_gpu_tiling.c"]
    run(["clang", *flags, "-Wno-unused-parameter", *includes,
         str(fixtures / "macos_host_videoout_fixture.c"), str(module / "ps4_videoout.c"),
         *map(str, video_deps), "-Wl,-dead_strip", "-o", str(video_binary)])
    run([str(video_binary)], timeout=30)
    env = {**os.environ, "GOTOOLCHAIN": "local", "GOPROXY": "off", "GOSUMDB": "off"}
    run(["gofmt", "-d", "pkg/emitter/c_emitter.go"], cwd=source, env=env)
    run(["go", "test", "./pkg/emitter"], cwd=source, env=env)
    run(["go", "vet", "./pkg/emitter"], cwd=source, env=env)
    if args.probe:
        probe = output / "probe"
        run(["clang", *flags, "-fobjc-arc", str(fixtures / "macos_host_probe.m"),
             "-framework", "Cocoa", "-o", str(probe)])
        result = subprocess.run([str(probe)], capture_output=True, text=True, timeout=30)
        (output / "probe.log").write_text(result.stdout + result.stderr)
        print(f"OBSERVED old-boundary probe exit={result.returncode}: {result.stderr}")


if __name__ == "__main__":
    main()
