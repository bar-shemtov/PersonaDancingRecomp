#!/usr/bin/env python3
"""Build the libSceVideodec shims with a synthetic VideoToolbox-encoded H.264 fixture and check them.

The stream is encoded at test time from generated frames (no game data). The
fixture drives every shim through guest-addressed structures, compares the
decoded NV12 planes with the source frames (PSNR >= 35 dB, display order via
attachedData), and checks negative/error paths. Host-unsupported streams must
abort with a diagnostic instead of returning a picture.
"""
from pathlib import Path
import subprocess

FATAL_CASES = {
    "fatal-multi": "access unit contains more than one picture",
    "fatal-avcc": "is not an Annex-B stream",
    "fatal-nonidr": "non-IDR picture before the first IDR picture",
}


def main():
    root = Path(__file__).resolve().parents[2]
    output = root / "local/p3d/boot/videodec-fixture"
    output.mkdir(parents=True, exist_ok=True)
    runtime = root / "local/ps4recomp-full/pkg/runtime"
    module = runtime / "modules/libSceVideodec"
    sources = [module / "ps4_videodec.c", module / "ps4_videodec_h264.c",
               root / "tests/runtime/videodec_fixture.c"]
    frameworks = ["-framework", "VideoToolbox", "-framework", "CoreMedia", "-framework", "CoreVideo",
                  "-framework", "CoreFoundation"]
    for optimization in ("-O0", "-O2"):
        binary = output / ("videodec_fixture" + optimization)
        subprocess.run(["clang", "-std=c11", optimization, "-g", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-function", "-Wno-unused-parameter",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined",
                        "-I", str(runtime / "core"), "-I", str(module),
                        *map(str, sources), *frameworks, "-o", str(binary)], check=True)
        result = subprocess.run([str(binary), "run"], capture_output=True, text=True, timeout=120)
        assert result.returncode == 0 and "PASS videodec fixture" in result.stdout, \
            (result.returncode, result.stdout, result.stderr[-4000:])
        assert "runtime error:" not in result.stderr, result.stderr
        print(result.stdout.strip())
        for mode, message in FATAL_CASES.items():
            fatal = subprocess.run([str(binary), mode], capture_output=True, text=True, timeout=120)
            assert fatal.returncode < 0 and "[ps4-videodec] FATAL" in fatal.stderr and message in fatal.stderr, \
                (mode, fatal.returncode, fatal.stdout, fatal.stderr[-2000:])
            print(f"{mode}: aborted with diagnostic")
        print(f"PASS {optimization} videodec fixture")


if __name__ == "__main__":
    main()
