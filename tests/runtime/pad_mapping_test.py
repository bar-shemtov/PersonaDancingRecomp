#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build and run tests/runtime/pad_mapping_test.m: PS4 pad remapping through the binding table.

Synthetic host input only (key events, modifier events, raw PS4_PAD_SCRIPT steps); no game, window
or physical controller is used (the starting config selects controller = "keyboard"). Checks the
default and config-file bindings, raw script steps versus logical ones, press-to-bind capture
(conflict question, move / keep both, add, cancel, F1 refused, 5 s timeout), clear, reset and the
controller choice, and that every change is saved to the config file.

Usage: python3 tests/runtime/pad_mapping_test.py
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
RUNTIME = os.path.join(ROOT, "local", "ps4recomp-full", "pkg", "runtime")
SCRIPT = ("pad.B@1000+100,pad.A@2000+100,cross@3000+100,pad.RightTrigger@4000+100,pad.LeftStickLeft@4500+100,"
          "key.H@4700+100,key.K@4800+100,pad.X@6000+200,pad.X@6500+100,key.N@13000+100,pad.X@14500+100,"
          "pad.X@15000+100")
CONFIG = """[input]
controller = "keyboard"

[input.keyboard]
cross = ["H"]
circle = []

[input.pad]
cross = ["B"]
circle = ["A"]
leftStickUp = ["LeftStickUp", "RightTrigger"]
"""


def main():
    work = tempfile.mkdtemp(prefix="pad-mapping-test-")
    out = os.path.join(work, "pad_mapping_test")
    includes = [os.path.join(RUNTIME, d) for d in ("core", "kernel", "modules", "modules/libScePad",
                                                   "modules/libSceVideoOut")]
    cmd = ["clang", "-target", "arm64-apple-darwin", "-O0", "-fobjc-arc", "-Wall", "-Wno-unused-function",
           "-DPS4_GPU_BACKEND_SHADPS4=1", "-I" + os.path.join(ROOT, "runtime", "gpu", "ps4gpu"),
           *["-I" + i for i in includes],
           os.path.join(HERE, "pad_mapping_test.m"), os.path.join(RUNTIME, "core", "ps4_config.c"),
           os.path.join(RUNTIME, "core", "ps4_input_map.c"),
           "-framework", "Cocoa", "-framework", "GameController", "-Wl,-undefined,dynamic_lookup", "-o", out]
    build = subprocess.run(cmd, capture_output=True, text=True)
    if build.returncode != 0:
        sys.stderr.write(build.stderr)
        return build.returncode
    config = os.path.join(work, "config.toml")
    with open(config, "w") as f:
        f.write(CONFIG)
    env = dict(os.environ, PS4_PAD_SCRIPT=SCRIPT, PS4_CONFIG_PATH=config)
    env.pop("PS4_NEO_MODE", None)
    run = subprocess.run([out], env=env, capture_output=True, text=True)
    sys.stdout.write(run.stdout)
    if run.returncode != 0:
        sys.stderr.write(run.stderr)
    summary = [line for line in run.stdout.splitlines() if line.startswith("SUMMARY")]
    if run.returncode != 0 or not summary or " fail=0" not in summary[-1]:
        print("pad mapping checks FAILED (stderr above)")
        return 1
    print("pad mapping checks passed:", summary[-1], "(work dir", work + ")")
    return 0


if __name__ == "__main__":
    sys.exit(main())
