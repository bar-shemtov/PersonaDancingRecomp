#!/usr/bin/env python3
"""Build and run the fixture of the song clocks above 60 Hz (frame_time_fixture.c).

Compiles the real local libSceVideoOut/ps4_frame_time.c, sanitized, at -O0 and -O2; no game data.
"""
from pathlib import Path
import subprocess


def main():
    root = Path(__file__).resolve().parents[2]
    runtime = root / "local/ps4recomp-full/pkg/runtime"
    output = root / "local/p3d/boot/frame-time-fixture"
    output.mkdir(parents=True, exist_ok=True)
    for optimization in ("-O0", "-O2"):
        binary = output / ("frame_time_fixture" + optimization)
        subprocess.run(["clang", "-std=gnu11", optimization, "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined",
                        "-DPS4_GPU_BACKEND_SHADPS4=1", "-I", str(runtime / "modules/libSceVideoOut"),
                        "-I", str(runtime / "core"), "-I", str(runtime / "games/p3d"), "-I", str(root / "runtime/gpu/ps4gpu"),
                        str(runtime / "modules/libSceVideoOut/ps4_frame_time.c"),
                        str(root / "tests/runtime/frame_time_fixture.c"), "-lm", "-o", str(binary)], check=True)
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60)
        assert result.returncode == 0 and "PASS frame time fixture" in result.stdout, \
            (result.returncode, result.stdout[-4000:], result.stderr[-4000:])
        print(f"PASS {optimization} frame time fixture")


if __name__ == "__main__":
    main()
