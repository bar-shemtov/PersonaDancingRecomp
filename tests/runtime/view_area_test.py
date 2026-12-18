#!/usr/bin/env python3
"""Build and run the view-area fixture (view_area_fixture.c): core/ps4_view_area.h, the image area of the
game view that keeps the 16:9 image out of reserved regions (iPhone Duo's camera and fold), with the view
sizes and regions measured in the iPhone Duo simulator. Compiled with UBSan at -O0 and -O2. No game data.
"""
from pathlib import Path
import subprocess


def main():
    root = Path(__file__).resolve().parents[2]
    runtime = root / "local/ps4recomp-full/pkg/runtime"
    output = root / "local/p3d/boot/view-area-fixture"
    output.mkdir(parents=True, exist_ok=True)
    for optimization in ("-O0", "-O2"):
        binary = output / ("view_area_fixture" + optimization)
        subprocess.run(["clang", "-std=gnu11", optimization, "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-I", str(runtime / "core"),
                        str(root / "tests/runtime/view_area_fixture.c"), "-o", str(binary)], check=True)
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60)
        print(result.stdout.strip())
        assert result.returncode == 0 and "fail=0" in result.stdout, (result.stdout[-4000:], result.stderr[-4000:])
        assert "runtime error:" not in result.stderr, result.stderr[-4000:]
        print(f"PASS {optimization} view area fixture")


if __name__ == "__main__":
    main()
