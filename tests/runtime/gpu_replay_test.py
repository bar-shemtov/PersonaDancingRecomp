#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Determinism and negative checks for the GPU capture/replay tool (gpu_replay.py).

Synthetic only: gpu_replay_fixture.mm drives the production command processor with hand-encoded
GFX7 shaders and PM4 (a compute store into window B, then two flips of a RECTLIST draw whose PS the
CPU rewrites between flips) while PS4_GPU_REPLAY_CAPTURE records it. The fixture checks the
presented pixels against the known colours. Then the replay harness must:
  1. reproduce every target and scanout SHA-256 and every window page hash, three iterations in a
     row, identically (exit 0, mismatches=0);
  2. report MISMATCH and exit 1 when a recorded target hash is wrong;
  3. report MISMATCH and exit 1 when a recorded scanout hash is wrong;
  4. report MISMATCH and exit 1 when the CPU delta between the flips (the PS rewrite) is dropped,
     so a replay that ignored deltas could not pass.

Usage: python3 tests/runtime/gpu_replay_test.py
"""

import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gpu_replay  # noqa: E402

REPO = Path(__file__).resolve().parents[2]
FIXTURE = REPO / "tests/runtime/gpu_replay_fixture.mm"


def build_fixture(out: Path) -> Path:
    includes = [f"-I{gpu_replay.RUNTIME / 'core'}", f"-I{gpu_replay.GNM}", f"-I{gpu_replay.VO}"]
    common = ["-O1", "-g", "-fno-strict-aliasing", "-ffp-contract=off", *includes]
    objects = []
    for src in [*gpu_replay.SOURCES, FIXTURE]:
        obj = out / (src.stem + ".o")
        if src.suffix == ".c":
            cmd = ["clang", *common, "-std=c11", "-c", str(src), "-o", str(obj)]
        elif src.suffix == ".cpp":
            cmd = ["clang++", *common, "-std=c++17", "-c", str(src), "-o", str(obj)]
        else:
            cmd = ["clang++", *common, "-std=c++17", "-fobjc-arc", "-c", str(src), "-o", str(obj)]
        subprocess.run(cmd, check=True)
        objects.append(str(obj))
    binary = out / "gpu_replay_fixture"
    subprocess.run(["clang++", *objects, "-framework", "Metal", "-framework", "Foundation", "-o", str(binary)],
                   check=True)
    return binary


def replay(harness: Path, capture: Path, *extra: str) -> subprocess.CompletedProcess:
    env = {"PATH": "/usr/bin:/bin", "PS4_GCN_PIPELINE_CACHE_DIR": "off"}
    return subprocess.run([str(harness), str(capture), *extra], capture_output=True, text=True, env=env)


def main() -> int:
    failures = 0

    def check(name: str, ok: bool, detail: str = "") -> None:
        nonlocal failures
        print(("PASS " if ok else "FAIL ") + name + (f": {detail}" if detail and not ok else ""))
        failures += 0 if ok else 1

    with tempfile.TemporaryDirectory(prefix="gpu-replay-test-") as temp:
        root = Path(temp)
        fixture = build_fixture(root)
        harness = gpu_replay.build("1", root / "harness")
        capture = root / "capture"
        run = subprocess.run([str(fixture), str(capture)], capture_output=True, text=True,
                             env={"PATH": "/usr/bin:/bin", "PS4_GCN_PIPELINE_CACHE_DIR": "off"})
        print(run.stdout, end="")
        check("fixture renders and captures two flips", run.returncode == 0 and
              (capture / "events.tsv").is_file(), run.stderr[-2000:])
        if failures:
            return 1
        events = (capture / "events.tsv").read_text()
        check("capture records a CPU delta between the flips", "delta\t1\t" in events and
              "pages=0" not in next(l for l in events.splitlines() if l.startswith("delta\t1\t")), events)
        check("capture is complete", "complete\tevents=2" in events, events)

        good = replay(harness, capture, "--iterations", "3", "--verify-pages")
        print(good.stdout, end="")
        check("replay reproduces every hash for 3 iterations", good.returncode == 0 and
              "mismatches=0" in good.stdout and good.stdout.count("scanout=match") == 6 and good.stdout.count("detile=gpu=cpu") == 2 and
              "differ 0" not in good.stdout.replace(" 0 differ", "") and
              all(" 0 differ" in l for l in good.stdout.splitlines() if l.startswith("pages event")),
              good.stdout + good.stderr[-2000:])

        checked = [int(l.split()[3]) for l in good.stdout.splitlines() if l.startswith("pages event")]
        # A kernel that writes a no-copy window makes every page of it present, so the pages visited are the
        # two wrapped 256 MiB windows (2 x 16384 pages), not the 2 x 4 GiB the GPU windows could span.
        check("page verification visits only pages the VM holds (not the unwrapped window space)",
              bool(checked) and max(checked) <= 2 * 16384, str(checked))

        def corrupted(name: str, edit) -> Path:
            copy = root / name
            shutil.copytree(capture, copy)
            edit(copy)
            return copy

        def bad_target(d: Path) -> None:
            text = (d / "events.tsv").read_text()
            line = next(l for l in text.splitlines() if l.startswith("target\t0\t"))
            sha = line.split("sha256=")[1]
            (d / "events.tsv").write_text(text.replace(line, line.replace(sha, "0" * 64)))

        def bad_flip(d: Path) -> None:
            text = (d / "events.tsv").read_text()
            line = next(l for l in text.splitlines() if l.startswith("flip\t2\t"))
            sha = line.split("bgra_sha256=")[1]
            (d / "events.tsv").write_text(text.replace(line, line.replace(sha, "f" * 64)))

        def dropped_delta(d: Path) -> None:
            name = next(l for l in (d / "events.tsv").read_text().splitlines()
                        if l.startswith("delta\t1\t")).split("file=")[1].split("\t")[0]
            (d / name).write_bytes(b"P4RPAGE1" + struct.pack("<QQ", 16384, 0))

        for label, edit, needle in (("wrong target hash", bad_target, "MISMATCH event 0 target"),
                                    ("wrong scanout hash", bad_flip, "flip=2"),
                                    ("dropped CPU delta", dropped_delta, "MISMATCH event 1 target")):
            result = replay(harness, corrupted(label.replace(" ", "-"), edit), "--iterations", "1")
            lines = [l for l in result.stdout.splitlines() if needle in l]
            mismatch = any("MISMATCH" in l for l in lines)
            check(f"replay rejects a {label}", result.returncode == 1 and mismatch,
                  result.stdout + result.stderr[-1000:])
    print("gpu_replay_test: " + ("all passed" if not failures else f"{failures} failed"))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
