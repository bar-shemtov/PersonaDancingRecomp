#!/usr/bin/env python3
"""Make a face of a picture made for it, as for Persona 4's dancers, and read each kind of block, without a game."""
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[2]
out = root / "local/p3d-config-test/face"
out.mkdir(parents=True, exist_ok=True)
subprocess.run(["cc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                f"-I{root / 'local/ps4recomp-full/pkg/runtime/games/p3d'}",
                Path(__file__).with_name("p3d_face_badge_fixture.c"), "-lm", "-o", out / "fixture"], check=True)
subprocess.run([out / "fixture"], check=True)
