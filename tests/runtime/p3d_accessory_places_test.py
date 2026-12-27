#!/usr/bin/env python3
"""Read where accessories are worn from a file made here, damaged ones too, without a game."""
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[2]
out = root / "local/p3d-config-test/accessories"
out.mkdir(parents=True, exist_ok=True)
subprocess.run(["cc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                f"-I{root / 'local/ps4recomp-full/pkg/runtime/games/p3d'}",
                Path(__file__).with_name("p3d_accessory_places_fixture.c"), "-o", out / "fixture"], check=True)
subprocess.run([out / "fixture"], check=True)
