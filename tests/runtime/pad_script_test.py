#!/usr/bin/env python3
"""Build and run the synthetic PS4_PAD_SCRIPT timing test (pad_script_test.m).

Compiles the test with the same arm64 target as the generated app and includes
the real local ps4_pad.m, so only the clock is faked. Runs the test once with a
script covering a one-shot, a bounded repeat, and an unbounded repeat.
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
PAD_DIR = os.path.join(ROOT, "local", "ps4recomp-full", "pkg", "runtime", "modules", "libScePad")
SCRIPT = "cross@100+50,circle@1000+100/1000*3,square@500+10/200,l3@100000+20,r3@100000+20"


def main():
    out = os.path.join(tempfile.mkdtemp(prefix="pad-script-test-"), "pad_script_test")
    cmd = [
        "clang", "-target", "arm64-apple-darwin", "-mcpu=apple-m1", "-O0", "-fobjc-arc",
        "-Wno-unused-function", "-Wno-unused-variable",
        "-I" + PAD_DIR, "-I" + os.path.join(ROOT, "local", "ps4recomp-full", "pkg", "runtime", "modules"),
        "-I" + os.path.join(ROOT, "local", "ps4recomp-full", "pkg", "runtime", "core"),
        "-I" + os.path.join(ROOT, "local", "ps4recomp-full", "pkg", "runtime", "kernel"),
        "-I" + os.path.join(ROOT, "local", "ps4recomp-full", "pkg", "runtime", "modules", "libSceVideoOut"),
        os.path.join(HERE, "pad_script_test.m"),
        "-framework", "Cocoa", "-framework", "GameController",
        "-Wl,-undefined,dynamic_lookup",
        "-o", out,
    ]
    build = subprocess.run(cmd, capture_output=True, text=True)
    if build.returncode != 0:
        sys.stderr.write(build.stderr)
        return build.returncode
    env = dict(os.environ, PS4_PAD_SCRIPT=SCRIPT)
    run = subprocess.run([out], env=env, capture_output=True, text=True)
    sys.stdout.write(run.stdout)
    sys.stderr.write(run.stderr)
    return run.returncode


if __name__ == "__main__":
    sys.exit(main())
