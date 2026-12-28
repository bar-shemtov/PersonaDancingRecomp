#!/usr/bin/env python3
"""Put a dancer with drawn bones into the poses of Persona 4's cast before a song, without a game."""
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[2]
games = root / "local/ps4recomp-full/pkg/runtime/games/p3d"
out = root / "local/p3d-config-test/pose"
out.mkdir(parents=True, exist_ok=True)
subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-Wall", "-Wextra", "-Werror", f"-I{games}", Path(__file__).with_name("p3d_pose_fixture.c"),
                games / "p3d_pose_data.c", "-lm", "-o", out / "fixture"], check=True)
subprocess.run([out / "fixture"], check=True)
