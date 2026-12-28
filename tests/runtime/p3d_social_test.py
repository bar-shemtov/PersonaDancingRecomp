#!/usr/bin/env python3
"""Exercise SOCIAL with both titles' boards without a game or GPU."""
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
runtime = root / "local/ps4recomp-full/pkg/runtime"
out = root / "local/p3d-config-test/social-fixture"
out.parent.mkdir(parents=True, exist_ok=True)
flags = ["-DPS4_LINUX_CPU"] if sys.platform == "linux" else []
subprocess.run(["cc", "-std=gnu11", "-O2", "-Wall", "-Werror", *flags,
                *(f"-I{runtime / p}" for p in ("core", "games/p3d", "modules/libScePad", "modules/libSceVideoOut", "kernel/vfs")),
                Path(__file__).with_name("p3d_social_fixture.c"), "-o", out], check=True)
subprocess.run([out], check=True)
