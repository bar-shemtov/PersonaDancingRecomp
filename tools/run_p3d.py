#!/usr/bin/env python3
"""Play P3D: run a generated macOS build in the foreground and say exactly which one.

Without arguments this runs the newest shadPS4-backend build under generated/p3d/ (by the
link time of its ps4_app). It prints the binary, its SHA-256, the project revision and
backend it was built with, and warns when later commits changed the runtime or build tools,
then runs it with PS4_APP_DIR set and the build directory as the working directory. Other
environment variables pass through unchanged, for example:

    python3 tools/run_p3d.py                         # newest shadps4 build
    PS4_METAL_HUD=1 python3 tools/run_p3d.py         # with Apple's Metal HUD (default off)
    PS4_PERF_OVERLAY=1 python3 tools/run_p3d.py      # project performance overlay
    python3 tools/run_p3d.py --build generated/p3d/user-check-1
    python3 tools/run_p3d.py --list                  # show the builds it can choose from
    PS4_ADDCONT_DIR=/path/to/dlc python3 tools/run_p3d.py   # DLC folder for this run only

The DLC folder comes from config.toml ([dlc] folder; default: addcont next to config.toml) unless
PS4_ADDCONT_DIR is set; the launcher prints which folder the game will read. The save-data root comes
from config.toml ([saves] folder; default ~/Library/Application Support/PS4Recomp/saves) unless
PS4_SAVEDATA_DIR is set, and is printed too.

It holds the same machine-wide one-instance lock as tools/boot_probe.py, so it waits while an
agent's probe is running. Quit with Cmd-Q in the game window or Ctrl-C here.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import signal
import subprocess
import sys
import time

from boot_probe import acquire_game_lock
from ps4_game_assets import game_title, psf_string

ROOT = Path(__file__).resolve().parents[1]
BUILDS = ROOT / "generated/p3d"
DEFAULT_APP_DIR = ROOT / "local/p3d/intake-1/extracted/CUSA12636"
# Paths whose later changes make an existing build stale.
BUILD_INPUTS = ("runtime", "tools/full_boot_build.py", "tools/build_ps4gpu.py")


def read_json(path: Path) -> dict:
    try:
        return json.loads(path.read_text())
    except (OSError, ValueError):
        return {}


def describe(build: Path) -> dict:
    provenance = read_json(build / "build-provenance.json")
    wiring = read_json(build / "gpu-backend.json")
    backend = wiring.get("backend") or provenance.get("gpu_backend") or "metal-compute (older build)"
    return {"build": build, "binary": build / "ps4_app", "backend": backend,
            "revision": provenance.get("project_revision", ""),
            "dirty": provenance.get("project_uncommitted_changes"),
            "opt": provenance.get("optimization", "?"),
            "bundle": wiring.get("ps4gpu_build", {}).get("bundle_sha256", ""),
            "linked": (build / "ps4_app").stat().st_mtime}


def candidates() -> list[dict]:
    builds = [describe(path.parent) for path in BUILDS.glob("*/ps4_app") if path.is_file()]
    return sorted(builds, key=lambda item: item["linked"], reverse=True)


def config_folder_setting(config: Path, section: str, key: str = "folder") -> str | None:
    """The folder value `key` of [section] in config.toml ("" = default), or None when there is no such key."""
    try:
        lines = config.read_text(errors="replace").splitlines()
    except OSError:
        return None
    in_section = False
    for line in lines:
        text = line.split("#", 1)[0] if '"' not in line else line
        stripped = text.strip()
        if stripped.startswith("["):
            in_section = stripped == f"[{section}]"
        elif in_section:
            match = re.fullmatch(rf'\s*{key}\s*=\s*"((?:[^"\\]|\\.)*)"\s*(?:#.*)?', text)
            if match:
                return re.sub(r'\\(.)', r"\1", match.group(1))
    return None


def configured_config_path(app_dir: Path) -> Path:
    """The per-title config.toml the runtime reads (PS4_CONFIG_PATH, else the TITLE_ID folder)."""
    title_id = re.sub(r"[^A-Za-z0-9_-]", "", psf_string(app_dir / "sce_sys/param.sfo", "TITLE_ID")) or "default"
    return Path(os.environ.get("PS4_CONFIG_PATH") or
                Path.home() / f"Library/Application Support/PS4Recomp/{title_id}/config.toml")


def configured_dlc_folder(app_dir: Path) -> tuple[Path, str]:
    """The folder the runtime reads when PS4_ADDCONT_DIR is unset (mirrors ps4_config_dlc_folder)."""
    config = configured_config_path(app_dir)
    value = config_folder_setting(config, "dlc") or ""
    if not value:
        return config.parent / "addcont", "default: next to config.toml"
    folder = Path(os.path.expanduser(value))
    if not folder.is_absolute():
        folder = config.parent / folder
    return folder, "config.toml [dlc] folder"


def configured_save_folder(app_dir: Path) -> tuple[Path, str]:
    """The save-data root when PS4_SAVEDATA_DIR is unset (mirrors ps4_config_save_folder)."""
    config = configured_config_path(app_dir)
    value = config_folder_setting(config, "saves") or ""
    if not value:
        return Path.home() / "Library/Application Support/PS4Recomp/saves", "default save folder"
    folder = Path(os.path.expanduser(value))
    if not folder.is_absolute():
        folder = config.parent / folder
    return folder, "config.toml [saves] folder"


def configured_other_game_folder(app_dir: Path) -> tuple[Path, str] | None:
    """The other game's folder when PS4_OTHER_GAME_DIR is unset (mirrors ps4_config_other_game_folder)."""
    config = configured_config_path(app_dir)
    value = config_folder_setting(config, "otherGame") or ""
    if not value:
        return None
    folder = Path(os.path.expanduser(value))
    if not folder.is_absolute():
        folder = config.parent / folder
    return folder, "config.toml [otherGame] folder"


def configured_other_dlc_folder(app_dir: Path) -> tuple[Path, str] | None:
    """The other game's DLC when PS4_OTHER_ADDCONT_DIR is unset (mirrors ps4_config_other_dlc_folder)."""
    config = configured_config_path(app_dir)
    value = config_folder_setting(config, "otherGame", "dlcFolder") or ""
    if not value:
        return None
    folder = Path(os.path.expanduser(value))
    if not folder.is_absolute():
        folder = config.parent / folder
    return folder, "config.toml [otherGame] dlcFolder"


def git(*args: str) -> str:
    result = subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True)
    return result.stdout.strip() if result.returncode == 0 else ""


def title_bundle(binary: Path, title: str) -> Path:
    """macOS: a wrapper bundle named after the game, so the Dock label and menu bar show its title.

    LaunchServices names a bare executable after its file name; a bundle takes CFBundleName. The
    executable is a hard link (or copy) of the build's ps4_app, with the bundled Vulkan loader, the
    KosmicKrisp driver and its ICD manifest linked beside it, rebuilt on every launch in the ignored
    build directory. The game resolves those files from the path of the running (linked) executable;
    ../Resources is only a fallback that is absent here. The Dock icon is set by the game at startup, not by this bundle.
    """
    folder = re.sub(r'[/:\\*?"<>|\x00-\x1f]', "-", title).strip(" .") or "ps4_app"
    bundle = binary.parent / f"{folder}.app"
    shutil.rmtree(bundle, ignore_errors=True)
    macos = bundle / "Contents" / "MacOS"
    macos.mkdir(parents=True)
    executable = macos / binary.name
    # The GPU backend loads the Vulkan loader and the KosmicKrisp ICD from the directory of the
    # running executable (tools/build_ps4gpu.py wire puts them beside ps4_app), so they go next to
    # the linked executable too.
    companions = [path for path in sorted(binary.parent.iterdir())
                  if path.is_file() and (path.suffix == ".dylib" or path.name.endswith("_icd.json"))]
    for source in [binary, *companions]:
        target = macos / source.name
        try:
            os.link(source, target)
        except OSError:
            shutil.copy2(source, target)
    info = {
        "CFBundleExecutable": binary.name,
        "CFBundleIdentifier": "local.ps4recomp.game",
        "CFBundleName": title,
        "CFBundleDisplayName": title,
        "CFBundlePackageType": "APPL",
        "CFBundleInfoDictionaryVersion": "6.0",
        "CFBundleShortVersionString": "1.0",
        "CFBundleVersion": "1",
        "NSHighResolutionCapable": True,
        "NSPrincipalClass": "NSApplication",
        # CROSS-SAVE with a server at home
        "NSAppTransportSecurity": {"NSAllowsLocalNetworking": True},
        "NSLocalNetworkUsageDescription": "CROSS-SAVE uses this when your save server is on your home network.",
    }
    with open(bundle / "Contents" / "Info.plist", "wb") as handle:
        plistlib.dump(info, handle)
    return executable


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, help="build directory (default: newest shadps4 build)")
    parser.add_argument("--app-dir", type=Path,
                        help=f"extracted game directory (default: $PS4_APP_DIR, the folder the build was made "
                             f"from, or {DEFAULT_APP_DIR.relative_to(ROOT)})")
    parser.add_argument("--list", action="store_true", help="list builds, newest first, and exit")
    parser.add_argument("--dry-run", action="store_true", help="print what would run and exit")
    args = parser.parse_args()

    if args.list:
        for item in candidates():
            stamp = time.strftime("%Y-%m-%d %H:%M", time.localtime(item["linked"]))
            print(f"{stamp}  {item['build'].relative_to(ROOT)}  backend={item['backend']}  "
                  f"opt={item['opt']}  rev={item['revision'][:7] or '?'}")
        return 0

    if args.build:
        build = args.build.resolve()
        if not (build / "ps4_app").is_file():
            print(f"No ps4_app in {build}", file=sys.stderr)
            return 2
        item = describe(build)
    else:
        shadps4 = [item for item in candidates() if item["backend"] == "shadps4"]
        if not shadps4:
            print("No shadps4 build under generated/p3d/; build one with\n"
                  "  python3 tools/build_ps4gpu.py build\n"
                  "  python3 tools/full_boot_build.py --output generated/p3d/<new-name>", file=sys.stderr)
            return 2
        item = shadps4[0]

    # The game folder: --app-dir, $PS4_APP_DIR, the folder the build was made from (--game), the intake layout.
    built_from = read_json(item["build"] / "build-provenance.json").get("app_dir")
    app_dir = (args.app_dir or Path(os.environ.get("PS4_APP_DIR") or built_from or DEFAULT_APP_DIR)).resolve()
    if not (app_dir / "eboot.bin").exists() and not (app_dir / "sce_sys").is_dir():
        print(f"{app_dir} does not look like the extracted CUSA12636 directory", file=sys.stderr)
        return 2

    # The game starts with the build directory as its cwd, so a relative DLC folder must be
    # resolved here, against the directory the user ran from, before the runtime sees it.
    addcont_dir = None
    if os.environ.get("PS4_ADDCONT_DIR"):
        addcont_dir = (Path.cwd() / os.path.expanduser(os.environ["PS4_ADDCONT_DIR"])).resolve()
        if not addcont_dir.is_dir():
            print(f"PS4_ADDCONT_DIR is not a directory: {addcont_dir}", file=sys.stderr)
            return 2

    # The save root is resolved here too, against the directory the user ran from when it is relative.
    saves_dir = None
    if os.environ.get("PS4_SAVEDATA_DIR"):
        saves_dir = (Path.cwd() / os.path.expanduser(os.environ["PS4_SAVEDATA_DIR"])).resolve()

    other_dir = None
    if os.environ.get("PS4_OTHER_GAME_DIR"):
        other_dir = (Path.cwd() / os.path.expanduser(os.environ["PS4_OTHER_GAME_DIR"])).resolve()
    other_dlc_dir = None
    if os.environ.get("PS4_OTHER_ADDCONT_DIR"):
        other_dlc_dir = (Path.cwd() / os.path.expanduser(os.environ["PS4_OTHER_ADDCONT_DIR"])).resolve()

    binary = item["binary"]
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    head = git("rev-parse", "--short", "HEAD")
    print(f"Binary:   {binary.relative_to(ROOT) if binary.is_relative_to(ROOT) else binary}")
    print(f"Linked:   {time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(item['linked']))}")
    print(f"SHA-256:  {digest}")
    dirty = {True: " + uncommitted changes", False: "", None: " (uncommitted changes not recorded)"}[item["dirty"]]
    print(f"Built at: {item['revision'][:12] or 'unknown'}{dirty} (current HEAD {head or '?'}); "
          f"backend {item['backend']}, -O{item['opt']}"
          + (f", ps4gpu bundle {item['bundle'][:12]}" if item["bundle"] else ""))
    if item["backend"] != "shadps4":
        print("WARNING:  not the shadPS4 backend; the metal-compute path is far slower", file=sys.stderr)
    if item["revision"]:
        later = git("log", "--oneline", f"{item['revision']}..HEAD", "--", *BUILD_INPUTS)
        if later:
            count = len(later.splitlines())
            print(f"WARNING:  {count} later commit(s) changed the runtime or build tools; this build is "
                  f"stale. Rebuild with tools/full_boot_build.py. Newest: {later.splitlines()[0]}",
                  file=sys.stderr)
    host = item["build"] / "runtime/modules/libSceVideoOut/ps4_macos_host.m"
    if host.exists() and "MTL_HUD_ENABLED" not in host.read_text(errors="replace"):
        hud = "not in this build (it predates the default HUD; set MTL_HUD_ENABLED=1 or rebuild)"
    elif os.environ.get("PS4_METAL_HUD") in ("0", "1"):
        hud = f"{'on' if os.environ['PS4_METAL_HUD'] == '1' else 'off'} (PS4_METAL_HUD={os.environ['PS4_METAL_HUD']})"
    else:
        hud = "per settings file, default off (PS4_METAL_HUD=1 shows it)"
    print(f"Metal HUD: {hud}")
    settings = (item["build"] / "runtime/core/ps4_config.c").exists()
    print("Settings: " + ("F1 or L3+R3 in game; " + (os.environ.get("PS4_CONFIG_PATH") or
                          "~/Library/Application Support/PS4Recomp/<TITLE_ID>/config.toml")
                          if settings else "no in-game menu in this build (it predates the config menu)"))
    knobs = sorted(f"{key}={value}" for key, value in os.environ.items()
                   if key.startswith(("PS4_", "PS4GPU_", "MTL_")) and key != "PS4_APP_DIR")
    if knobs:
        print("Env:      " + " ".join(knobs))
    print(f"App dir:  {app_dir}")
    if addcont_dir is not None:
        print(f"Addcont:  {addcont_dir} (PS4_ADDCONT_DIR)")
    else:
        dlc_dir, dlc_source = configured_dlc_folder(app_dir)
        missing = "" if dlc_dir.is_dir() else (" (missing; created at launch)" if dlc_source.startswith("default")
                                                else " (missing: the game lists no add-ons)")
        print(f"Addcont:  {dlc_dir} ({dlc_source}){missing}")
    if saves_dir is not None:
        print(f"Saves:    {saves_dir} (PS4_SAVEDATA_DIR; existing saves are not moved)")
    else:
        save_dir, save_source = configured_save_folder(app_dir)
        print(f"Saves:    {save_dir} ({save_source}; existing saves are not moved)")
    other = (other_dir, "PS4_OTHER_GAME_DIR") if other_dir else configured_other_game_folder(app_dir)
    if other:
        print(f"Songs of: {other[0]} ({other[1]}){'' if other[0].is_dir() else ' (missing: no songs added)'}")
    other_dlc = (other_dlc_dir, "PS4_OTHER_ADDCONT_DIR") if other_dlc_dir else configured_other_dlc_folder(app_dir)
    if other_dlc:
        print(f"Its DLC:  {other_dlc[0]} ({other_dlc[1]}){'' if other_dlc[0].is_dir() else ' (missing: no add-ons added)'}")
    if args.dry_run:
        return 0

    sys.stdout.flush()
    environment = dict(os.environ, PS4_APP_DIR=str(app_dir))
    if addcont_dir is not None:
        environment["PS4_ADDCONT_DIR"] = str(addcont_dir)
    if saves_dir is not None:
        environment["PS4_SAVEDATA_DIR"] = str(saves_dir)
    if other_dir is not None:
        environment["PS4_OTHER_GAME_DIR"] = str(other_dir)
    if other_dlc_dir is not None:
        environment["PS4_OTHER_ADDCONT_DIR"] = str(other_dlc_dir)
    lock = acquire_game_lock()
    launch = binary
    if sys.platform == "darwin" and os.environ.get("PS4_KEEP_PROCESS_NAME") != "1":
        launch = title_bundle(binary, game_title(app_dir))
    try:
        process = subprocess.Popen([str(launch)], cwd=binary.parent, env=environment)
        while True:
            try:
                return process.wait()
            except KeyboardInterrupt:
                # The game shares the terminal's process group and got the same SIGINT.
                try:
                    return process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.send_signal(signal.SIGKILL)
    finally:
        lock.close()


if __name__ == "__main__":
    raise SystemExit(main())
