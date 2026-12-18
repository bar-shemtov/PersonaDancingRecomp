#!/usr/bin/env python3
"""Build the iOS simulator preview of the native screens (development only).

The app compiles the settings, setup screen and shared UI (local/ps4recomp-full .../libSceVideoOut/
ps4_ios_settings.m, ps4_ios_setup.m, ps4_ui_kit.m, ps4_ios_touch_pad.m) with the stubbed host in
apps/ios/settings_preview/preview_main.m: no game code, no GPU backend, no game data. It opens the
settings screen at launch so its layout, scrolling, controls and navigation can be checked in the iOS
simulator (iPhone and iPad). It does not show that a change reaches
the game or config.toml; that host path is shared with the Dear ImGui menu and is checked on a device.

  python3 tools/dev/ios_settings_preview.py --output generated/ios/settings-preview [--install]

--install installs and launches it on the booted simulator(s) (xcrun simctl; never on a device).

Behind the settings the preview shows the game view's image area as the iOS host computes it
(ps4_ios_view_area.h: the 16:9 image kept out of reserved regions such as a camera or the fold of a
partially folded iPhone Duo) and logs it to stderr on every change. Launched with the argument
-PreviewArea it does not open the settings at launch.
With -PreviewSetup, -PreviewProblem, -PreviewDialog or -PreviewTextDialog it shows that screen instead.
-PreviewController connects the system's virtual controller (controller prompts and glyphs),
-PreviewFocus puts the settings cursor on the third row, -PreviewControls and -PreviewCapture walk to the
controls page or the press-to-bind card; -PreviewDS4 selects the DualShock 4 button pictures. -PreviewPad
shows the on-screen controls (and allows portrait on iPad), -PreviewFold adds a made-up horizontal fold at
mid-height for the tabletop arrangement and -PreviewPadPress holds Cross, the d-pad and a stick through the
view's touch methods. -PreviewControllerChange posts a synthetic
controller connect notification two seconds after launch, so the open settings screen's refresh shows in
the log.
"""
import argparse
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / "local/ps4recomp-full/pkg/runtime"
VIDEO_OUT = RUNTIME / "modules/libSceVideoOut"
PREVIEW = ROOT / "apps/ios/settings_preview"
BUNDLE_ID = "com.personadancing.recomp.settings-preview"
MIN_OS = "26.0"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, required=True, help="directory under generated/ios/")
    parser.add_argument("--install", action="store_true", help="install and launch on the booted simulator(s)")
    args = parser.parse_args()
    output = args.output.resolve()
    if not output.is_relative_to(ROOT / "generated/ios"):
        print("choose an output under generated/ios/", file=sys.stderr)
        return 2
    app = output / "SettingsPreview.app"
    if app.exists():
        shutil.rmtree(app)
    app.mkdir(parents=True)
    sdk = subprocess.check_output(["xcrun", "--sdk", "iphonesimulator", "--show-sdk-path"], text=True).strip()
    command = ["xcrun", "--sdk", "iphonesimulator", "clang", "-target", f"arm64-apple-ios{MIN_OS}-simulator",
               "-isysroot", sdk, "-fobjc-arc", "-O0", "-g", "-Wall", "-Wextra", "-Wno-unused-parameter",
               "-DPS4_GPU_BACKEND_SHADPS4=1", f"-I{VIDEO_OUT}", f"-I{RUNTIME / 'core'}",
               f"-I{ROOT / 'runtime/gpu/ps4gpu'}", f"-I{RUNTIME / 'kernel/vfs'}", f"-I{RUNTIME / 'modules/libScePad'}",
               str(VIDEO_OUT / "ps4_ios_settings.m"), str(VIDEO_OUT / "ps4_ios_touch_pad.m"),
               str(VIDEO_OUT / "ps4_ios_setup.m"), str(VIDEO_OUT / "ps4_ui_kit.m"),
               str(RUNTIME / "core/ps4_input_map.c"), str(RUNTIME / "core/ps4_sfo.c"),
               str(RUNTIME / "kernel/vfs/ps4_vfs.c"), str(PREVIEW / "preview_main.m"),
               "-framework", "UIKit", "-framework", "GameController", "-framework", "QuartzCore", "-framework", "CoreGraphics",
               "-o", str(app / "SettingsPreview")]
    result = subprocess.run(command, capture_output=True, text=True)
    (output / "compile.log").write_text(" ".join(command) + "\n" + result.stdout + result.stderr)
    if result.returncode != 0:
        print(result.stderr, file=sys.stderr)
        return 1
    if result.stderr.strip():
        print(result.stderr, file=sys.stderr)
    info = {
        "CFBundleIdentifier": BUNDLE_ID, "CFBundleExecutable": "SettingsPreview", "CFBundleName": "Settings Preview",
        "CFBundlePackageType": "APPL", "CFBundleShortVersionString": "0.1", "CFBundleVersion": "1",
        "CFBundleInfoDictionaryVersion": "6.0", "MinimumOSVersion": MIN_OS, "LSRequiresIPhoneOS": True,
        "UIDeviceFamily": [1, 2], "UILaunchScreen": {}, "UIRequiresFullScreen": True,
        "CFBundleSupportedPlatforms": ["iPhoneSimulator"],
        "UISupportedInterfaceOrientations": ["UIInterfaceOrientationLandscapeLeft", "UIInterfaceOrientationLandscapeRight"],
        "UISupportedInterfaceOrientations~ipad": ["UIInterfaceOrientationLandscapeLeft",
                                                  "UIInterfaceOrientationLandscapeRight",
                                                  "UIInterfaceOrientationPortrait"],  # -PreviewPad
        "UIApplicationSceneManifest": {"UIApplicationSupportsMultipleScenes": False},
    }
    (app / "Info.plist").write_bytes(plistlib.dumps(info, fmt=plistlib.FMT_BINARY))
    for name in ("LICENSE", "THIRD_PARTY_NOTICES.md"):  # the About page's Licenses & Credits
        shutil.copy2(ROOT / name, app / name)
    subprocess.run(["codesign", "--force", "--sign", "-", str(app)], check=True, capture_output=True)
    print(f"settings preview built: {app}")
    if args.install:
        subprocess.run(["xcrun", "simctl", "install", "booted", str(app)], check=True)
        subprocess.run(["xcrun", "simctl", "launch", "--terminate-running-process", "booted", BUNDLE_ID], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
