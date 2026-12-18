#!/usr/bin/env python3
"""Build and run the on-screen controls fixture (touch_pad_fixture.c): modules/libScePad/ps4_touch_pad.h.
Compiled with UBSan at -O0 and -O2. No game data.
"""
from pathlib import Path
import subprocess


def main():
    root = Path(__file__).resolve().parents[2]
    runtime = root / "local/ps4recomp-full/pkg/runtime"
    output = root / "local/p3d/boot/touch-pad-fixture"
    output.mkdir(parents=True, exist_ok=True)
    for optimization in ("-O0", "-O2"):
        binary = output / ("touch_pad_fixture" + optimization)
        subprocess.run(["clang", "-std=gnu11", optimization, "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-I", str(runtime / "core"),
                        "-I", str(runtime / "modules/libScePad"),
                        str(root / "tests/runtime/touch_pad_fixture.c"), "-o", str(binary)], check=True)
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60)
        print(result.stdout.strip())
        assert result.returncode == 0 and "fail=0" in result.stdout, (result.stdout[-4000:], result.stderr[-4000:])
        assert "runtime error:" not in result.stderr, result.stderr[-4000:]
        print(f"PASS {optimization} touch pad fixture")


if __name__ == "__main__":
    main()
