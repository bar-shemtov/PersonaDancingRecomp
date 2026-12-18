#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Replays a captured P3D GPU frame range offline through the production GPU runtime.

Capture (in the game, development only):
  PS4_GPU_REPLAY_CAPTURE=$PWD/local/p3d/replay/<name> PS4_GPU_REPLAY_FLIPS=85-87 \\
    python3 tools/boot_probe.py ...
writes every submission and compute ring of flips 85..87, the GPU window pages they read (first
delta: all nonzero resident pages; later deltas: pages the CPU changed between events), the
register state, the SHA-256 of every written render/depth target and of each presented scanout.

Replay builds tests/runtime/gpu_replay_harness.mm with the runtime GPU sources
(ps4_gnm_metal.mm, ps4_gcn_msl.mm, ps4_gcn_draw.mm, ps4_gcn_batch.mm, ps4_gpu_tiling.c,
ps4_videoout_scanout.c, ps4_gpu_replay.cpp) from local/ps4recomp-full, maps the pages at their guest addresses, runs the
events through Parse() --iterations times and checks every hash against the capture (and the
iterations against each other). Exit status 0 only when everything matches.

Usage:
  python3 tests/runtime/gpu_replay.py local/p3d/replay/<name> [--iterations N] [--opt 0|2]
      [--verify-pages] [--png-dir DIR] [--profile] [--no-check]
"""

import argparse
import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
RUNTIME = REPO / "local/ps4recomp-full/pkg/runtime"
GNM = RUNTIME / "modules/libSceGnmDriver"
VO = RUNTIME / "modules/libSceVideoOut"
HARNESS = REPO / "tests/runtime/gpu_replay_harness.mm"
SOURCES = [GNM / "ps4_gnm_metal.mm", GNM / "ps4_gcn_msl.mm", GNM / "ps4_gcn_draw.mm", GNM / "ps4_gcn_batch.mm",
           GNM / "ps4_gpu_tiling.c", GNM / "ps4_gpu_replay.cpp", VO / "ps4_videoout_scanout.c"]


def build(opt: str, build_root: Path) -> Path:
    """Compiles the harness; the build directory is keyed by the source hash and flags."""
    digest = hashlib.sha256(opt.encode())
    for path in [HARNESS, *SOURCES, *sorted(GNM.glob("*.h")), *sorted(VO.glob("*.h")),
                 RUNTIME / "core/recomp_context.h", RUNTIME / "core/recomp_runtime.h"]:
        digest.update(path.name.encode())
        digest.update(path.read_bytes())
    out = build_root / f"harness-O{opt}-{digest.hexdigest()[:16]}"
    binary = out / "gpu_replay_harness"
    if binary.is_file():
        return binary
    out.mkdir(parents=True, exist_ok=True)
    includes = [f"-I{RUNTIME / 'core'}", f"-I{GNM}", f"-I{VO}"]
    common = ["-target", "arm64-apple-darwin", "-mcpu=apple-m1", f"-O{opt}", "-g",
              "-fno-strict-aliasing", "-ffp-contract=off", *includes]
    objects = []
    jobs = []
    for src in [*SOURCES, HARNESS]:
        obj = out / (src.stem + ".o")
        if src.suffix == ".c":
            cmd = ["clang", *common, "-std=c11", "-c", str(src), "-o", str(obj)]
        elif src.suffix == ".cpp":
            cmd = ["clang++", *common, "-std=c++17", "-c", str(src), "-o", str(obj)]
        else:
            cmd = ["clang++", *common, "-std=c++17", "-fobjc-arc", "-c", str(src), "-o", str(obj)]
        jobs.append(subprocess.Popen(cmd))
        objects.append(obj)
    if any(job.wait() != 0 for job in jobs):
        raise SystemExit("gpu_replay: build failed")
    link = ["clang++", *[str(o) for o in objects], "-framework", "Metal", "-framework", "Foundation",
            "-framework", "CoreGraphics", "-framework", "ImageIO", "-o", str(binary)]
    subprocess.run(link, check=True)
    return binary


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--iterations", type=int, default=3)
    parser.add_argument("--opt", choices=("0", "1", "2"), default="2",
                        help="optimization of the runtime sources in the harness (default 2)")
    parser.add_argument("--verify-pages", action="store_true",
                        help="also compare every GPU window page with the capture after each event")
    parser.add_argument("--png-dir", type=Path, help="write the replayed scanout of each flip as PNG")
    parser.add_argument("--profile", action="store_true", help="print the [gpu-prof] line per flip")
    parser.add_argument("--no-check", action="store_true", help="time only; do not compare hashes")
    parser.add_argument("--pipeline-cache", type=Path,
                        help="PS4_GCN_PIPELINE_CACHE_DIR for the replay (default: <capture>/../pipecache)")
    parser.add_argument("--env", action="append", default=[], metavar="KEY=VALUE",
                        help="extra environment for the harness (e.g. PS4_GPU_BATCH=0, PS4_GCN_TRACE_DRAW_TIME=1)")
    parser.add_argument("--build-root", type=Path, default=REPO / "local/p3d/replay/.build")
    args = parser.parse_args()
    capture = args.capture.resolve()
    if not (capture / "events.tsv").is_file():
        print(f"gpu_replay: no events.tsv in {capture}", file=sys.stderr)
        return 2
    binary = build(args.opt, args.build_root.resolve())
    env = dict(os.environ)
    env["PS4_GCN_PIPELINE_CACHE_DIR"] = str((args.pipeline_cache or capture.parent / "pipecache").resolve())
    for key in ("PS4_GPU_REPLAY_CAPTURE", "PS4_GPU_REPLAY_FLIPS", "PS4_GRAPHICS_CAPTURE_DIR"):
        env.pop(key, None)
    if args.profile:
        env["PS4_GPU_PROFILE"] = "1"
    for item in args.env:
        key, _, value = item.partition("=")
        env[key] = value
    command = [str(binary), str(capture), "--iterations", str(args.iterations)]
    if args.verify_pages:
        command.append("--verify-pages")
    if args.no_check:
        command.append("--no-check")
    if args.png_dir:
        args.png_dir.mkdir(parents=True, exist_ok=True)
        command += ["--png-dir", str(args.png_dir.resolve())]
    result = subprocess.run(command, env=env, capture_output=True, text=True)
    keep = re.compile(r"^(\[gpu-prof\]|\[draw-time\]|\[ps4-graphics\] FATAL|\[videoout\]|gpu_replay:)")
    for line in result.stderr.splitlines():
        if keep.match(line):
            print(line)
    print(result.stdout, end="")
    return result.returncode


if __name__ == "__main__":
    raise SystemExit(main())
