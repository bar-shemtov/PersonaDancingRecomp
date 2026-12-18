#!/usr/bin/env python3
"""Build and run the VideoOut vblank schedule fixture (vblank_clock_fixture.c).

Compiles against the real local libSceVideoOut/ps4_vblank_clock.h and the real
core/ps4_host_pause.c (host pause: frozen game clock), sanitized, at -O0 and -O2.
Runs in real time (about 8 s per build); no game data.
"""
from pathlib import Path
import subprocess


def main():
    root = Path(__file__).resolve().parents[2]
    module = root / "local/ps4recomp-full/pkg/runtime/modules/libSceVideoOut"
    core = root / "local/ps4recomp-full/pkg/runtime/core"
    output = root / "local/p3d/boot/vblank-clock-fixture"
    output.mkdir(parents=True, exist_ok=True)
    for optimization in ("-O0", "-O2"):
        binary = output / ("vblank_clock_fixture" + optimization)
        subprocess.run(["clang", "-std=gnu11", optimization, "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined",
                        "-I", str(module), "-I", str(core), str(core / "ps4_host_pause.c"),
                        str(root / "tests/runtime/vblank_clock_fixture.c"),
                        "-o", str(binary)], check=True)
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60)
        print(result.stdout.strip())
        assert result.returncode == 0 and "PASS vblank clock fixture" in result.stdout, \
            (result.returncode, result.stdout[-4000:], result.stderr[-4000:])
        assert "runtime error:" not in result.stderr, result.stderr[-4000:]
        print(f"PASS {optimization} vblank clock fixture")


if __name__ == "__main__":
    main()
