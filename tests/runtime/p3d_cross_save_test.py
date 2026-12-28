#!/usr/bin/env python3
"""The game's side of CROSS-SAVE without a game."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
runtime = root / "local/ps4recomp-full/pkg/runtime"
folders = ["core", "games/p3d", "modules/libSceRtc", "modules/libSceSaveData"]
with tempfile.TemporaryDirectory() as temp:
    fixture = Path(temp) / "fixture"
    subprocess.run(["cc", "-std=gnu11", "-D_GNU_SOURCE", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    *(f"-I{runtime / folder}" for folder in folders), Path(__file__).with_name("p3d_cross_save_fixture.c"),
                    runtime / "modules/libSceRtc/ps4_rtc.c", "-o", fixture], check=True)
    subprocess.run([fixture], check=True)
