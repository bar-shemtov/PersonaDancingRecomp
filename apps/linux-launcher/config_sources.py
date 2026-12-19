#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Export only the game's config reader/writer and its headers into the launcher build."""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import bootstrap
import linux_build


def export(output):
    name, _, pin = bootstrap.PS4RECOMP
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as temp:
        tree = Path(temp)
        linux_build.apply_overlay(tree, "--include=pkg/runtime/core/ps4_config.*",
                                  "--include=pkg/runtime/core/ps4_input_map.*")
        core = tree / "pkg/runtime/core"
        (core / "ps4_sfo.h").write_bytes(subprocess.check_output(
            ["git", "-C", bootstrap.REFS / name, "show", f"{pin}:pkg/runtime/core/ps4_sfo.h"]))
        for item in core.iterdir():
            item.replace(output / item.name)


if __name__ == "__main__":
    export(Path(sys.argv[1]).resolve())
