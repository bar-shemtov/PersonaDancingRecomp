#!/usr/bin/env python3
"""Render the Linux launcher's screens to PNG files on a Mac (development only).

Compiles apps/linux-launcher with Homebrew's SDL3 and the pinned Dear ImGui checkout and runs its --preview,
which draws made-up games offscreen. No builder and no game is run and no game data is read. It shows layout
and drawing with this Mac's fonts; the launcher itself runs on Linux only.

  python3 tools/dev/linux_launcher_preview.py --output generated/macos/linux-launcher-preview
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import build_ps4gpu


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    work = output / "build"
    work.mkdir(parents=True, exist_ok=True)
    imgui = build_ps4gpu.ensure_git("imgui", *build_ps4gpu.GIT_DEPS["imgui"])
    sdl = Path(subprocess.check_output(["brew", "--prefix", "sdl3"], text=True).strip())
    launcher = ROOT / "apps/linux-launcher"
    subprocess.run([sys.executable, str(launcher / "config_sources.py"), str(work / "config")], check=True)
    flags = [f"-I{p}" for p in (imgui, imgui / "backends", sdl / "include", work / "config", ROOT / "runtime/gpu/ps4gpu")]
    cxx = ["clang++", "-std=c++20", "-O1", "-DIMGUI_DISABLE_OBSOLETE_FUNCTIONS", *flags]
    jobs = [([*cxx, "-w", "-c", str(imgui / f"{name}.cpp")], work / f"{Path(name).name}.o")
            for name in ("imgui", "imgui_draw", "imgui_tables", "imgui_widgets", "backends/imgui_impl_sdl3",
                         "backends/imgui_impl_sdlrenderer3")]
    jobs = [(command, target) for command, target in jobs if not target.exists()]
    jobs += [(["clang", "-O1", "-c", str(work / "config" / f"{name}.c")], work / f"{name}.o")
             for name in ("ps4_config", "ps4_input_map")]
    test = ROOT / "tests/linux/launcher_folders_test.cpp"
    jobs += [([*cxx, "-Wall", "-Wextra", "-c", str(launcher / "launcher.cpp")], work / "launcher.o"),
             ([*cxx, "-Wall", "-Wextra", f"-I{launcher}", "-c", str(test)], work / "test.o")]
    with ThreadPoolExecutor() as pool:
        for result in pool.map(lambda job: subprocess.run([*job[0], "-o", str(job[1])]), jobs):
            result.check_returncode()
    config = [str(work / "ps4_config.o"), str(work / "ps4_input_map.o"), "-Wl,-dead_strip", "-Wl,-undefined,dynamic_lookup"]
    objects = [str(work / f"{name}.o") for name in ("launcher", "imgui", "imgui_draw", "imgui_tables", "imgui_widgets",
                                                     "imgui_impl_sdl3", "imgui_impl_sdlrenderer3")]
    subprocess.run(["clang++", *objects, *config, f"-L{sdl / 'lib'}", "-lSDL3", "-o", str(work / "launcher")], check=True)
    subprocess.run(["clang++", str(work / "test.o"), *config, "-o", str(work / "test")], check=True)
    subprocess.run([str(work / "test")], cwd=work, check=True)
    # An empty home: the launcher reads no settings of this machine.
    subprocess.run([str(work / "launcher"), "--preview", str(output)], env={**os.environ, "HOME": str(work)}, check=True)


if __name__ == "__main__":
    main()
