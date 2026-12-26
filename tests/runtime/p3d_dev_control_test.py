#!/usr/bin/env python3
"""Builds and runs the fixture of the development control (games/p3d/p3d_dev_control.c); no game data."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = root / "local/ps4recomp-full/pkg/runtime"
with tempfile.TemporaryDirectory() as temp:
    out, control = Path(temp) / "dev-control-fixture", Path(temp) / "control"
    subprocess.run(["cc", "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", f"-I{source / 'core'}", f"-I{source / 'games/p3d'}",
                    Path(__file__).with_name("p3d_dev_control_fixture.c"), source / "games/p3d/p3d_dev_control.c",
                    "-lpthread", "-o", out], check=True)
    env = {key: value for key, value in os.environ.items() if key not in ("PS4_DEV_CONTROL", "P3D_DEV_SONGS")}
    subprocess.run([out, control], check=True, env=env)
    subprocess.run([out, control], check=True, env=dict(env, PS4_DEV_CONTROL=str(control)))
