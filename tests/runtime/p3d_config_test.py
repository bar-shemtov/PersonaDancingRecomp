#!/usr/bin/env python3
"""Exercise the P3D settings callbacks without a game, GPU or real config."""
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
runtime = root / "local/ps4recomp-full/pkg/runtime"
out = root / "local/p3d-config-test/fixture"
out.parent.mkdir(parents=True, exist_ok=True)
includes = [runtime / p for p in ("core", "games/p3d", "modules/libSceVideoOut")]
includes.extend([root / "runtime/linux", root / "runtime/gpu/ps4gpu"])
flags = ["-DPS4_LINUX_CPU"] if sys.platform == "linux" else []
subprocess.run(["cc", "-std=gnu11", "-O2", "-Wall", "-Werror", "-DPS4_GPU_BACKEND_SHADPS4=1",
                *flags, *(f"-I{p}" for p in includes), Path(__file__).with_name("p3d_config_fixture.c"),
                "-o", out], check=True)
subprocess.run([out], check=True)
