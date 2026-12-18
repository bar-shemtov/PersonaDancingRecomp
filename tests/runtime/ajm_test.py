#!/usr/bin/env python3
"""Build and run the synthetic libSceAjm ATRAC9 fixture (ajm_fixture.c).

Compiles the real local ps4_ajm.c with libatrac9 and minimp3 from
local/ps4recomp-full/3rdparty. The ATRAC9 stream is synthesized by the fixture
from a fixed-seed PRNG (no game data); see the fixture header.
"""
from pathlib import Path
import subprocess


def main():
    root = Path(__file__).resolve().parents[2]
    translator = root / "local/ps4recomp-full"
    runtime = translator / "pkg/runtime"
    module = runtime / "modules/libSceAjm"
    atrac9 = translator / "3rdparty/libatrac9"
    output = root / "local/p3d/boot/ajm-fixture"
    output.mkdir(parents=True, exist_ok=True)
    atrac9_sources = sorted((atrac9 / "C/src").glob("*.c"))
    for optimization in ("-O0", "-O2"):
        binary = output / ("ajm_fixture" + optimization)
        sanitize = ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"]
        objects = []
        for source in atrac9_sources:
            # Third-party decoder: no -Werror and no UBSan (libatrac9 has an out-of-range
            # shift in utility.c), but AddressSanitizer: on some invalid input it reads and
            # writes out of bounds, and the fixture's random frame search feeds it such
            # input. The fixture tries each candidate in a forked child and keeps only
            # memory-clean frames; the decode the test checks then runs under ASan too.
            obj = output / f"{source.stem}{optimization}.o"
            subprocess.run(["clang", "-std=gnu11", optimization, "-g", "-w", "-fsanitize=address", "-c",
                            str(source), "-o", str(obj)], check=True)
            objects.append(obj)
        subprocess.run(["clang", "-std=gnu11", optimization, "-g", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-function", "-Wno-unused-parameter", *sanitize,
                        "-I", str(runtime / "core"), "-I", str(module), "-I", str(atrac9 / "C/src"),
                        "-I", str(translator / "3rdparty/minimp3"),
                        str(module / "ps4_ajm.c"), str(root / "tests/runtime/ajm_fixture.c"),
                        *map(str, objects), "-o", str(binary)], check=True)
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=300)
        print(result.stdout.strip())
        assert result.returncode == 0 and "PASS ajm fixture" in result.stdout, \
            (result.returncode, result.stdout[-4000:], result.stderr[-4000:])
        assert "runtime error:" not in result.stderr, result.stderr[-4000:]
        print(f"PASS {optimization} ajm fixture")


if __name__ == "__main__":
    main()
