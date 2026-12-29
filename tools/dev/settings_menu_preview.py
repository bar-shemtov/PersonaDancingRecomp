#!/usr/bin/env python3
"""Draw the in-game settings menu to PNG files without a game, a window or a GPU.

Compiles runtime/gpu/ps4gpu/menu.cpp as it is with settings_menu_preview.cpp, a placeholder host that also fills the
triangles, and draws the pages for several games, looks and screens. Needs the build folder of
tools/build_ps4gpu.py (its compiler flags and Dear ImGui). No game data.

  python3 tools/dev/settings_menu_preview.py --output generated/settings-menu-preview [--only games]
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parents[2]
PAGES = ["games", "display", "system", "progress", "cross-save", "controls", "dlc"]
MAC, PHONE, PAD = "1280 720 0", "2736 1260 3", "2360 1640 2"
# name: size and pixels per point, running game, look, games that are there, page, keys
SHOTS = {
    "games-p3": (MAC, "p3d", 0, "345", "games", ""),
    "games-p5": (MAC, "p5d", 0, "35", "games", "right"),
    "games-p3d-p5-look": (MAC, "p3d", 2, "345", "games", "down"),
    "games-alone": (MAC, "p3d", 0, "3", "games", ""),
    "games-alone-p5": (MAC, "p5d", 0, "5", "games", ""),
    "games-unknown": (MAC, "p3d", 0, "none", "games", ""),
    "games-restart": (MAC, "p3d", 0, "345", "games", "right enter"),
    "games-phone": (PHONE, "p3d", 0, "345", "games", ""),
    "games-phone-p5": (PHONE, "p3d", 2, "345", "games", ""),
    "games-pad": (PAD, "p3d", 0, "345", "games", ""),
    **{f"{page}-p3": (MAC, "p3d", 0, "345", page, "") for page in PAGES[1:]},
    **{f"{page}-p5": (MAC, "p3d", 2, "345", page, "") for page in PAGES[1:]},
    "display-graphics-p3": (MAC, "p3d", 0, "345", "display", "wheel-40"),
    "display-graphics-p5": (MAC, "p3d", 2, "345", "display", "wheel-40"),
    "display-graphics-phone": (PHONE, "p3d", 0, "345", "display", "wheel-40"),
    "display-alone": (MAC, "p3d", 0, "3", "display", "down"),
    "display-phone": (PHONE, "p3d", 0, "345", "display", ""),
    "display-phone-p5": (PHONE, "p3d", 2, "345", "display", ""),
    "display-pad": (PAD, "p3d", 0, "345", "display", ""),
    "cross-save-linked-p3": (MAC, "p3d", 0, "345L", "cross-save", "down down"),
    "cross-save-linked-p5": (MAC, "p3d", 2, "345L", "cross-save", "down down"),
    "cross-save-code": (MAC, "p3d", 0, "345L", "cross-save", "down enter"),
    "cross-save-typing": (MAC, "p3d", 0, "345", "cross-save", "down down enter text:abcd-efgh"),
    "cross-save-phone": (PHONE, "p3d", 0, "345", "cross-save", ""),
    "cross-save-phone-p5": (PHONE, "p3d", 2, "345L", "cross-save", ""),
    "cross-save-pad": (PAD, "p3d", 0, "345", "cross-save", ""),
    "dlc-open-p3": (MAC, "p3d", 0, "345", "dlc", "down down enter down"),
    "dlc-open-p5": (MAC, "p3d", 2, "345", "dlc", "down down down enter down"),
}


def png(ppm: Path) -> Path:
    data = ppm.read_bytes()
    _, size, _, pixels = data.split(b"\n", 3)
    width, height = map(int, size.split())
    rows = b"".join(b"\0" + pixels[y * width * 3:(y + 1) * width * 3] for y in range(height))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    out = ppm.with_suffix(".png")
    out.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                    + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))
    ppm.unlink()
    return out


def build(cmake: Path, work: Path) -> Path:
    subprocess.run(["ninja", "-C", cmake, "libps4gpu_imgui.a"], check=True, stdout=subprocess.DEVNULL)
    commands = subprocess.run(["ninja", "-C", cmake, "-t", "commands"], check=True, capture_output=True, text=True).stdout
    line = next(c for c in commands.splitlines() if c.endswith("ps4gpu/menu.cpp"))
    flags = shlex.split(line)
    for option in ("-o", "-c", "-MT", "-MF"):
        at = flags.index(option)
        del flags[at:at + 2]
    flags.remove("-MD")

    def compile_one(source):
        target = work / (source.stem + ".o")
        subprocess.run([*flags, "-c", source, "-o", target], check=True, cwd=cmake)
        return target
    with ThreadPoolExecutor() as pool:
        objects = list(pool.map(compile_one, [ROOT / "runtime/gpu/ps4gpu/menu.cpp", Path(__file__).with_suffix(".cpp")]))
    # Of Dear ImGui's library only the core and the fonts; the renderer's functions are placeholders.
    members = subprocess.run(["ar", "t", cmake / "libps4gpu_imgui.a"], check=True, capture_output=True, text=True).stdout.split()
    core = [m for m in members if m.endswith(".o") and "impl_vulkan" not in m]
    subprocess.run(["ar", "x", cmake / "libps4gpu_imgui.a", *core], check=True, cwd=work)
    binary = work / "settings_menu_preview"
    arch = ["-arch", "arm64"] if sys.platform == "darwin" else []
    subprocess.run([flags[0], *arch, *objects, *(work / m for m in core), "-o", binary], check=True)
    return binary


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--only", default="", help="names that contain this")
    parser.add_argument("--build", type=Path, default=ROOT / "build/ps4gpu/cmake", help="build folder of build_ps4gpu.py")
    args = parser.parse_args()
    output = args.output.resolve()
    work = output / "build"
    work.mkdir(parents=True, exist_ok=True)
    binary = build(args.build.resolve(), work)

    def draw(item):
        name, (screen, game, look, games, page, keys) = item
        ppm = output / f"{name}.ppm"
        subprocess.run([binary, ppm, *screen.split(), game, str(look), games, str(PAGES.index(page)), *keys.split()],
                       check=True, stderr=subprocess.DEVNULL)
        return png(ppm)
    with ThreadPoolExecutor(4) as pool:
        for path in pool.map(draw, [s for s in SHOTS.items() if args.only in s[0]]):
            print(path)


if __name__ == "__main__":
    main()
