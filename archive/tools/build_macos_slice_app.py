"""Build, inspect, and launch the macOS ARM64 P3D slice app."""

import argparse
import hashlib
import plistlib
import shutil
import subprocess
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]


def run(command: list[str]) -> subprocess.CompletedProcess:
    result = subprocess.run(command, cwd=ROOT, text=True, capture_output=True)
    if result.returncode:
        raise RuntimeError(f"{' '.join(command)}\n{result.stdout}{result.stderr}")
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--generated", type=Path, required=True)
    parser.add_argument("--launch", action="store_true")
    args = parser.parse_args()
    try:
        app = args.app.resolve()
        generated = args.generated.resolve()
        if not app.is_relative_to(ROOT / "build") or app.exists():
            raise ValueError("Choose a fresh ignored build/ app path")
        if not (generated / "slice.c").is_file():
            raise ValueError("Generated slice is missing")
        macos = app / "Contents/MacOS"
        macos.mkdir(parents=True)
        binary = macos / "P3DSlice"
        command = ["xcrun", "clang", "-arch", "arm64", "-std=c11", "-fobjc-arc", "-O2",
                   "-mmacosx-version-min=11.0", "-Wall", "-Wextra", "-Werror",
                   "-Wno-unused-label",
                   "-I", str(ROOT / "runtime/slice"), "-I", str(generated),
                   str(ROOT / "platform/apple/macos/main.m"),
                   str(ROOT / "runtime/slice/slice_runtime.c"), str(generated / "slice.c"),
                   "-framework", "Cocoa", "-o", str(binary)]
        run(command)
        shutil.copy2(ROOT / "platform/apple/macos/Info.plist", app / "Contents/Info.plist")
        (app / "Contents/PkgInfo").write_text("APPL????")
        run(["codesign", "--force", "--sign", "-", str(app)])
        arch = run(["xcrun", "lipo", "-archs", str(binary)]).stdout.strip()
        platform = run(["xcrun", "vtool", "-show-build", str(binary)]).stdout
        symbols = run(["xcrun", "nm", "-g", str(binary)]).stdout
        plist = plistlib.loads((app / "Contents/Info.plist").read_bytes())
        if arch != "arm64" or "MACOS" not in platform or "_fn_0x7790" not in symbols:
            raise ValueError("App is not a macOS ARM64 binary retaining translated code")
        if plist.get("CFBundleExecutable") != "P3DSlice":
            raise ValueError("Bundle executable name mismatch")
        evidence = Path("/tmp/PersonaDancingSlice.last-run.txt")
        evidence.unlink(missing_ok=True)
        executed = subprocess.run([str(binary), "--run-and-exit"], text=True, capture_output=True)
        if executed.returncode or "4/4 fixtures passed" not in executed.stdout:
            raise ValueError(f"App execution failed: {executed.returncode}\n{executed.stdout}{executed.stderr}")
        if evidence.read_text() != executed.stdout:
            raise ValueError("Launch evidence does not match app stdout")
        print(executed.stdout)
        print(f"Built and executed {app}")
        print(f"arch={arch}; translated symbol retained; SHA-256 {hashlib.sha256(binary.read_bytes()).hexdigest()}")
        if args.launch:
            run(["open", str(app)])
            print("App launched; it remains open with the fixture report.")
        return 0
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        print(f"macOS app milestone not reached: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
