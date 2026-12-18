#!/usr/bin/env python3
"""Checks tools/ios_build.py's Mach-O gate (check_platform, check_bundle): every Mach-O of the app must be
arm64 iPhoneOS with the deployment target MIN_OS and linked against the iOS MIN_SDK (27.1) SDK or newer
(iPhone Duo shows apps built with an older SDK at a compatibility size). Builds a tiny iphoneos program
with the installed SDK, derives copies whose LC_BUILD_VERSION names an older SDK or another deployment
target (vtool -set-build-version), and a macOS one. Needs Xcode with the iPhoneOS SDK; no game data.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import bootstrap  # noqa: E402
import ios_build  # noqa: E402


def bootstrap_status(version: str, needed: bool) -> str:
    """What `bootstrap.py --check` reports for an iPhoneOS SDK of this version."""
    notes = []
    real_run, real_note = bootstrap.run, bootstrap.note
    bootstrap.run = lambda command, **_: subprocess.CompletedProcess(command, 0, version + "\n", "")
    bootstrap.note = lambda status, *_: notes.append(status)
    try:
        bootstrap.check_sdk("iphoneos", bootstrap.MIN_IOS_SDK, "test", needed)
    finally:
        bootstrap.run, bootstrap.note = real_run, real_note
    return notes[0]


def rejected(path: Path, needle: str) -> bool:
    try:
        ios_build.check_platform(path, "iphoneos")
    except ValueError as error:
        return needle in str(error)
    return False


def main() -> int:
    sdk_version = subprocess.check_output(["xcrun", "--sdk", "iphoneos", "--show-sdk-version"], text=True).strip()
    if ios_build.version_tuple(sdk_version) < ios_build.version_tuple(ios_build.MIN_SDK):
        sys.exit(f"the installed iPhoneOS SDK {sdk_version} is older than {ios_build.MIN_SDK}: cannot run this check")
    failures = 0

    def check(name: str, ok: bool) -> None:
        nonlocal failures
        print(("PASS " if ok else "FAIL ") + name)
        failures += not ok

    check("bootstrap and ios_build have the same iOS SDK floor",
          bootstrap.MIN_IOS_SDK == ios_build.version_tuple(ios_build.MIN_SDK)[:2])
    for version, ok in (("26.0", False), ("26.4", False), ("27.0", False), ("27.1", True), ("27.2", True), ("28.0", True)):
        check(f"bootstrap --check --ios with SDK {version}: {'accepted' if ok else 'missing'}",
              bootstrap_status(version, True) == (bootstrap.OK if ok else bootstrap.MISSING))
    check("an old iOS SDK does not fail a macOS-only check", bootstrap_status("27.0", False) == bootstrap.INFO)

    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        (work / "main.c").write_text("int main(void) { return 0; }\n")
        app = work / "Test.app"
        app.mkdir()
        good = app / "ps4_app"
        subprocess.run(["xcrun", "--sdk", "iphoneos", "clang", *ios_build.target_flags("iphoneos"), "-o", str(good),
                        str(work / "main.c")], check=True)
        minos, linked = ios_build.build_versions(ios_build.check_platform(good, "iphoneos"))
        check(f"a program built now passes (minos {minos}, sdk {linked})", minos == ios_build.MIN_OS and linked == sdk_version)
        report = ios_build.check_bundle(app, "iphoneos", signed=False)
        check("check_bundle records minos and sdk", report[0]["minos"] == minos and report[0]["sdk"] == linked)
        older = work / "older"
        subprocess.run(["xcrun", "vtool", "-set-build-version", "ios", ios_build.MIN_OS, "26.4", "-replace",
                        "-output", str(older), str(good)], check=True, capture_output=True)
        check("linked against the iOS 26.4 SDK: rejected", rejected(older, "iPhone Duo needs 27.1"))
        (app / "Frameworks").mkdir()
        (app / "Frameworks/old.dylib").write_bytes(older.read_bytes())
        try:
            ios_build.check_bundle(app, "iphoneos", signed=False)
            check("check_bundle rejects a bundled Mach-O with an older SDK", False)
        except ValueError as error:
            check("check_bundle rejects a bundled Mach-O with an older SDK", "old.dylib" in str(error))
        other_min = work / "other-min"
        subprocess.run(["xcrun", "vtool", "-set-build-version", "ios", "25.0", sdk_version, "-replace",
                        "-output", str(other_min), str(good)], check=True, capture_output=True)
        check("deployment target 25.0: rejected", rejected(other_min, "deployment target 25.0"))
        mac = work / "mac"
        subprocess.run(["xcrun", "--sdk", "macosx", "clang", "-arch", "arm64", "-o", str(mac), str(work / "main.c")],
                       check=True)
        check("a macOS Mach-O: rejected", rejected(mac, "is not an arm64 IOS Mach-O"))
    print(f"SUMMARY fail={failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
