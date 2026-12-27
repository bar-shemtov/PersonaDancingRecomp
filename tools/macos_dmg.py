#!/usr/bin/env python3
"""Make the release's disk image: a window with the app, the Applications folder and an arrow between them.

  python3 tools/macos_dmg.py --app "build/macos-app/Persona Dancing Recomp.app" --output build/macos-app/x.dmg

The background is drawn by apps/macos-dmg with the launcher's shapes. The window's layout is a .DS_Store file
that this tool writes itself, so no Finder and no logged-in user are needed (the release runner has neither
permission to control Finder). `--pictures DIR` only draws the
background and the launcher's icon (AppIcon.icns), which tools/package_macos_app.py puts into the app.
"""
import argparse
import ctypes
import ctypes.util
from pathlib import Path
import plistlib
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
# The window's content and the icons' centres; apps/macos-dmg/Pictures.swift draws around them.
WIDTH, HEIGHT = 660, 420
APP_AT, APPLICATIONS_AT = (170, 204), (490, 204)
ICON_SIZE, TITLE_BAR = 112, 28


def run(*command, **kwargs):
    result = subprocess.run([str(part) for part in command], capture_output=True, text=True, **kwargs)
    if result.returncode:
        raise SystemExit(f"{command[0]} failed: {result.stderr or result.stdout}")
    return result.stdout


# ---- .DS_Store ------------------------------------------------------------------------------------------

def record(name: str, code: bytes, kind: bytes, value) -> tuple:
    """One property of one item of the folder; "." is the folder itself."""
    data = struct.pack(">I", len(name)) + name.encode("utf-16-be") + code + kind
    if kind == b"blob":
        data += struct.pack(">I", len(value)) + value
    elif kind == b"long":
        data += struct.pack(">I", value)
    else:
        data += value
    return (name.lower(), code), data


def ds_store(records: list) -> bytes:
    """The records as one leaf of the B-tree in a buddy-allocated file. Offsets are relative to byte 4, and an
    address is offset | log2(size)."""
    records = [data for _, data in sorted(records, key=lambda item: item[0])]
    leaf = struct.pack(">II", 0, len(records)) + b"".join(records)
    leaf_log = max(12, (len(leaf) - 1).bit_length())
    # 0x20: the tree's header (32 bytes); 0x800: the allocator's block (2 KiB); then the leaf.
    header_at, root_at, leaf_at = 0x20, 0x800, max(0x1000, 1 << leaf_log)
    header = struct.pack(">IIIII", 2, 0, len(records), 1, 0x1000)  # leaf's block, levels, records, nodes, page
    addresses = [root_at | 11, header_at | 5, leaf_at | leaf_log]
    root = struct.pack(">II", len(addresses), 0) + struct.pack(">256I", *addresses, *[0] * (256 - len(addresses)))
    root += struct.pack(">I", 1) + b"\x04DSDB" + struct.pack(">I", 1)
    # Free blocks per power of two up to 2 GiB: everything the three blocks do not cover.
    used = sorted([(0, 0x20), (header_at, 0x20), (root_at, 0x800), (leaf_at, 1 << leaf_log)])
    free = [[] for _ in range(32)]

    def split(at, log):
        size = 1 << log
        inside = [(o, s) for o, s in used if o < at + size and at < o + s]
        if not inside:
            free[log].append(at)
        elif (at, size) not in inside:
            split(at, log - 1)
            split(at + size // 2, log - 1)

    split(0, 31)
    for blocks in free:
        root += struct.pack(">I", len(blocks)) + b"".join(struct.pack(">I", at) for at in blocks)
    if len(root) > 0x800:
        raise SystemExit("the .DS_Store allocator block is too large")
    body = bytearray(leaf_at + (1 << leaf_log))
    body[0:0x20] = struct.pack(">4sIII16x", b"Bud1", root_at, 0x800, root_at)
    body[header_at:header_at + len(header)] = header
    body[root_at:root_at + len(root)] = root
    body[leaf_at:leaf_at + len(leaf)] = leaf
    return b"\0\0\0\1" + bytes(body)


def alias(path: Path) -> bytes:
    """The Alias record of a file, by which the window's settings name the background picture."""
    services = ctypes.CDLL(ctypes.util.find_library("CoreServices"))
    reference, handle = ctypes.create_string_buffer(80), ctypes.c_void_p()
    services.FSNewAlias.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
    services.GetHandleSize.argtypes, services.GetHandleSize.restype = [ctypes.c_void_p], ctypes.c_long
    error = services.FSPathMakeRef(str(path).encode(), reference, None)
    error = error or services.FSNewAlias(None, reference, ctypes.byref(handle))
    if error or not handle.value:
        raise SystemExit(f"no alias record for {path} (error {error})")
    pointer = ctypes.cast(handle, ctypes.POINTER(ctypes.c_void_p)).contents
    return ctypes.string_at(pointer, services.GetHandleSize(handle))


def layout(background: Path, app_name: str) -> bytes:
    window = {"ShowSidebar": False, "ShowToolbar": False, "ShowStatusBar": False, "ShowPathbar": False,
              "ShowTabView": False, "ContainerShowSidebar": False, "PreviewPaneVisibility": False,
              "WindowBounds": "{{%d, %d}, {%d, %d}}" % (200, 160, WIDTH, HEIGHT + TITLE_BAR)}
    icons = {"viewOptionsVersion": 1, "backgroundType": 2, "backgroundImageAlias": alias(background),
             "backgroundColorRed": 1.0, "backgroundColorGreen": 1.0, "backgroundColorBlue": 1.0,
             "arrangeBy": "none", "gridOffsetX": 0.0, "gridOffsetY": 0.0, "gridSpacing": 100.0,
             "iconSize": float(ICON_SIZE), "textSize": 13.0, "labelOnBottom": True,
             "showIconPreview": False, "showItemInfo": False, "scrollPositionX": 0.0, "scrollPositionY": 0.0}

    def binary(value):
        return plistlib.dumps(value, fmt=plistlib.FMT_BINARY)

    def at(name, point):
        return record(name, b"Iloc", b"blob", struct.pack(">IIIHH", *point, 0xFFFFFFFF, 0xFFFF, 0))

    return ds_store([
        record(".", b"bwsp", b"blob", binary(window)), record(".", b"icvp", b"blob", binary(icons)),
        record(".", b"vSrn", b"long", 1), record(".", b"icvl", b"type", b"icnv"),
        at(app_name, APP_AT), at("Applications", APPLICATIONS_AT),
        # Visible only to people whose Finder shows hidden files: below the window's edge.
        *(at(name, (120 + 160 * i, HEIGHT + 180)) for i, name in enumerate((".background", ".VolumeIcon.icns", ".fseventsd")))])


# ---- the image ------------------------------------------------------------------------------------------

def draw(work: Path) -> None:
    """AppIcon.icns and background.tiff in `work`."""
    binary = work / "background"
    run("xcrun", "--sdk", "macosx", "swiftc", "-parse-as-library", "-swift-version", "5", "-target", "arm64-apple-macos26.0",
        "-import-objc-header", ROOT / "runtime/gpu/ps4gpu/ui_theme.h", ROOT / "apps/macos-launcher/LauncherTheme.swift",
        ROOT / "apps/macos-dmg/Pictures.swift", "-o", binary)
    run(binary, work)
    run("iconutil", "--convert", "icns", "--output", work / "AppIcon.icns", work / "AppIcon.iconset")
    run("tiffutil", "-cathidpicheck", work / "background.png", work / "background@2x.png", "-out", work / "background.tiff")


def make_dmg(app: Path, output: Path, volume: str, pictures: Path) -> None:
    """`pictures` has what draw() made."""
    if any(character in volume for character in "/:") or not (app / "Contents/Info.plist").is_file():
        raise SystemExit("bad volume name, or --app is not an app")
    mounted = Path("/Volumes") / volume
    if mounted.exists():
        raise SystemExit(f"{mounted} is in use; eject it first")
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        size = sum(path.lstat().st_size for path in app.rglob("*"))
        image = work / "image.dmg"
        run("hdiutil", "create", "-size", f"{size // 1_000_000 * 11 // 10 + 40}m", "-fs", "HFS+", "-volname", volume, "-ov", image)
        # -mountpoint fixes the name; -nobrowse keeps Finder from opening the window and writing its own layout.
        run("hdiutil", "attach", image, "-nobrowse", "-noautoopen", "-mountpoint", mounted)
        try:
            run("ditto", app, mounted / app.name)
            (mounted / "Applications").symlink_to("/Applications")
            (mounted / ".background").mkdir()
            shutil.copyfile(pictures / "background.tiff", mounted / ".background/background.tiff")
            shutil.copyfile(pictures / "AppIcon.icns", mounted / ".VolumeIcon.icns")
            # FinderInfo of the volume's root: bit 0x0400 of the flags is "has a custom icon".
            run("xattr", "-wx", "com.apple.FinderInfo", (b"\0" * 8 + b"\x04\0" + b"\0" * 22).hex(), mounted)
            (mounted / ".DS_Store").write_bytes(layout(mounted / ".background/background.tiff", app.name))
            run("codesign", "--verify", "--deep", "--strict", mounted / app.name)
            shutil.rmtree(mounted / ".fseventsd", ignore_errors=True)
            run("sync")
        finally:
            for attempt in range(5):
                if subprocess.run(["hdiutil", "detach", str(mounted), *(["-force"] if attempt == 4 else [])],
                                  capture_output=True).returncode == 0:
                    break
                subprocess.run(["sleep", "1"])
        output.unlink(missing_ok=True)
        run("hdiutil", "convert", image, "-format", "ULMO", "-o", output)
    run("hdiutil", "verify", output)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--app", type=Path)
    parser.add_argument("--output", type=Path, help="the .dmg to write")
    parser.add_argument("--volume", default="Persona Dancing Recomp", help="name of the disk and its window")
    parser.add_argument("--pictures", type=Path, metavar="DIR", help="only draw the icon and the background")
    args = parser.parse_args()
    if args.pictures:
        args.pictures.mkdir(parents=True, exist_ok=True)
        draw(args.pictures.resolve())
        return 0
    if not args.app or not args.output or args.output.suffix != ".dmg":
        parser.error("--app and --output <file>.dmg are needed")
    with tempfile.TemporaryDirectory() as temp:
        draw(Path(temp))
        make_dmg(args.app.resolve(), args.output.resolve(), args.volume, Path(temp))
    print(f"{args.output} ({args.output.stat().st_size / 1e6:.0f} MB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
