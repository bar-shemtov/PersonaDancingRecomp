#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compile and exercise strict graphics with synthetic PM4, without launching P3D."""
import argparse
import os
from pathlib import Path
import shlex
import signal
import subprocess
import tempfile

import game_build

BASE = "63510f6384ba362af89491900f631172483b5eea"
NAMES = ("ps4_gnm_metal.mm", "ps4_gnmdriver.c", "ps4_gcn_msl.mm", "ps4_gcn_draw.mm", "ps4_gpu_tiling.c",
         "ps4_gcn_batch.mm", "ps4_gpu_replay.cpp")
PREFIX = "pkg/runtime/modules/libSceGnmDriver/"


def run(command, **kwargs):
    print("+", shlex.join(map(str, command)), flush=True)
    return subprocess.run(command, check=True, **kwargs)


def latest_debug_dir(generated):
    """Newest generated P3D build directory that has a ninja file (flags source)."""
    candidates = [p for p in game_build.builds(generated.parents[1]) if (p / "build.ninja").is_file()]
    if not candidates:
        game_build.missing(f"no {generated}/<build>/build.ninja; run the P3D build first")
    return max(candidates, key=lambda p: (p / "build.ninja").stat().st_mtime)


def ninja_cflags(build_ninja):
    return shlex.split(next(line.removeprefix("cflags = ") for line in
                            build_ninja.read_text().splitlines()
                            if line.startswith("cflags = ")))


def metal_compute_flags(flags):
    """Drop the shadPS4 backend selection (decision 0003: this fixture tests the Metal-compute
    fallback). The shadPS4 build adds -DPS4_GPU_BACKEND_SHADPS4=1 and -I .../runtime/gpu/ps4gpu;
    the Metal-compute build defines neither, so the ps4_gpu_shadps4_* symbols are not needed."""
    kept = [token for token in flags
            if not token.startswith("-DPS4_GPU_BACKEND_SHADPS4")
            and not (token.startswith("-I") and token.endswith("runtime/gpu/ps4gpu"))]
    assert not any("PS4_GPU_BACKEND_SHADPS4" in t for t in kept), "shadPS4 define still present"
    return kept


def ninja_frameworks(build_ninja):
    tokens = shlex.split(next(line.removeprefix("ldflags = ") for line in
                              build_ninja.read_text().splitlines()
                              if line.startswith("ldflags = ")))
    return [item for index, token in enumerate(tokens[:-1]) if token == "-framework"
            for item in (token, tokens[index + 1])]


def overlay_owned_files(patch):
    prefix = "diff --git a/" + PREFIX
    return [line.removeprefix("diff --git a/").split(" b/")[0]
            for line in patch.read_text().splitlines() if line.startswith(prefix)]


def main():
    argparse.ArgumentParser(description=__doc__).parse_args()
    root = Path(__file__).resolve().parents[2]
    local = root / "local/ps4recomp-full"
    pkg = local / "pkg"
    module = local / PREFIX
    reference = root / "references/PS4Recomp"
    patch = root / "runtime/boot/p3d-boot.patch"
    debug = latest_debug_dir(root / "generated/p3d")
    print("+ build flags from", debug.relative_to(root) / "build.ninja", flush=True)
    output = root / "local/p3d/boot/graphics-fixture"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="pristine-", dir=output) as temp:
        tree = Path(temp)
        archive = subprocess.run(["git", "-C", str(reference), "archive", BASE, "pkg"],
                                 check=True, capture_output=True).stdout
        subprocess.run(["tar", "-x", "-C", str(tree)], input=archive, check=True)
        run(["git", "init", "-q"], cwd=tree)
        run(["git", "apply", "--check", str(patch)], cwd=tree)
        run(["git", "apply", str(patch)], cwd=tree)
        differing = [path for path in overlay_owned_files(patch)
                     if (tree / path).read_bytes() != (local / path).read_bytes()]
    if differing:
        print("WARNING: local runtime differs from committed overlay: " + ", ".join(differing),
              flush=True)
    else:
        print("PASS overlay applies to pristine PS4Recomp and matches local libSceGnmDriver",
              flush=True)
    flags = metal_compute_flags(ninja_cflags(debug / "build.ninja"))
    run(["clang", *flags, "-std=c11", "-fsyntax-only", str(module / NAMES[1])], cwd=pkg)
    run(["clang++", *flags, "-std=c++17", "-fobjc-arc", "-fsyntax-only", str(module / NAMES[0])],
        cwd=pkg)
    run(["clang++", *flags, "-std=c++17", "-fobjc-arc", "-fsyntax-only", str(module / NAMES[2])],
        cwd=pkg)
    fixture = output / "fixture.o"
    backend = output / "backend.o"
    binary = output / "graphics_fixture"
    run(["clang", *flags, "-std=c11", "-O0", "-g", "-fsanitize=undefined", "-c",
         str(root / "tests/runtime/graphics_fixture.c"), "-o", str(fixture)], cwd=pkg)
    run(["clang++", *flags, "-std=c++17", "-fobjc-arc", "-O0", "-g", "-fsanitize=undefined", "-c",
         str(module / NAMES[0]), "-o", str(backend)], cwd=pkg)
    gcn = output / "gcn_msl.o"
    run(["clang++", *flags, "-std=c++17", "-fobjc-arc", "-O0", "-g", "-fsanitize=undefined", "-c",
         str(module / NAMES[2]), "-o", str(gcn)], cwd=pkg)
    draw = output / "gcn_draw.o"
    run(["clang++", *flags, "-std=c++17", "-fobjc-arc", "-O0", "-g", "-fsanitize=undefined", "-c",
         str(module / NAMES[3]), "-o", str(draw)], cwd=pkg)
    tiling = output / "gpu_tiling.o"
    run(["clang", *flags, "-std=c11", "-O0", "-g", "-fsanitize=undefined", "-c",
         str(module / NAMES[4]), "-o", str(tiling)], cwd=pkg)
    batch = output / "gcn_batch.o"
    run(["clang++", *flags, "-std=c++17", "-fobjc-arc", "-O0", "-g", "-fsanitize=undefined", "-c",
         str(module / NAMES[5]), "-o", str(batch)], cwd=pkg)
    replay = output / "gpu_replay.o"
    run(["clang++", *flags, "-std=c++17", "-O0", "-g", "-fsanitize=undefined", "-c",
         str(module / NAMES[6]), "-o", str(replay)], cwd=pkg)
    run(["clang++", "-fsanitize=undefined", "-Wl,-dead_strip", str(fixture), str(backend), str(gcn),
         str(draw), str(tiling), str(batch), str(replay), "-lobjc", *ninja_frameworks(debug / "build.ninja"), "-o", str(binary)])
    cases = {"inert": (0, "no draw/render"), "type2": (0, "no draw/render"),
             "marker-pop": (0, "no draw/render"),
             "marker-push": (0, "no draw/render"), "marker-invalid": (0, "not a known marker"),
             "draw": (1, "without a vertex shader program"), "compute": (1, "payload is not 4 dwords"),
             "draw-exec": (0, "PASS draw: RECTLIST"),
             "compute-exec": (0, "compute dispatch executed"),
             "unknown": (1, "unimplemented PM4"), "register": (0, "registers stored"),
             "truncated": (1, "truncated PM4"), "ccb-truncated": (1, "stream=ccb"),
             "type0": (1, "packet type"), "zero-padding": (1, "zero dword is a type-0 header"), "type2-invalid": (1, "noncanonical"),
             "predicate": (1, "header bits"),              "flip-nop": (0, "not a known marker"),
             "outside": (1, "span outside"), "overflow": (1, "span outside"),
             "unaligned": (1, "size/alignment"), "odd-size": (1, "size/alignment"),
             "zero-size": (1, "size/alignment"), "unreadable": (1, "unreadable"),
             "array-unreadable": (1, "descriptor arrays"), "count": (1, "64-buffer"),
             "aggregate": (1, "aggregate"), "latch": (1, "already latched"),
             "submit": (-signal.SIGABRT, "without a vertex shader program"),
             "builders": (0, "PASS builders: every fixed-footprint"),
             "flip": (-signal.SIGABRT, "without a vertex shader program"),
             "inert-flip": (99, "presenting scanout"),
             "stack-overflow": (-signal.SIGABRT, "stack argument")}
    cases.update({"queue": (0, "registration only"),
                  "queue-registry": (0, "64 IDs"),
                  "queue-invalid": (0, "invalid ABI values"),
                  "queue-wrap": (0, "split packet joined"),
                  "queue-worker": (0, "same-process worker"),
                  "queue-owner": (-signal.SIGABRT, "invalid/unowned vqueue"),
                  "queue-producer": (-signal.SIGABRT, "invalid producer/read pointer"),
                  "queue-read-corrupt": (-signal.SIGABRT, "invalid producer/read pointer"),
                  "queue-unsupported": (-signal.SIGABRT, "GCN compute dispatch has no program address"),
                  "queue-wrap-unsupported": (-signal.SIGABRT, "GCN compute dispatch has no program address"),
                  "dingdong": (-signal.SIGABRT, "invalid/unowned vqueue"),
                  "array-span": (-signal.SIGABRT, "descriptor span")})
    env = dict(os.environ)
    env.pop("PS4_GRAPHICS_CAPTURE_DIR", None)
    for mode, (status, text) in cases.items():
        result = subprocess.run([str(binary), mode], env=env, capture_output=True, text=True)
        assert result.returncode == status and text in result.stderr + result.stdout, (mode, result.returncode, result.stderr)
        if mode in ("draw", "submit", "flip"):
            assert "presenting scanout" not in result.stderr, (mode, result.stderr)
        if mode in ("dingdong", "queue-unsupported"):
            assert "RIP=0x123456" in result.stderr and "sceGnmDingDong/bX5IbRvECXk" in result.stderr
        assert "runtime error:" not in result.stderr, result.stderr
        print(f"PASS {mode}: exit={result.returncode}")
    with tempfile.TemporaryDirectory(prefix="synthetic-capture-", dir=output) as temp:
        capture = Path(temp)
        env["PS4_GRAPHICS_CAPTURE_DIR"] = str(capture)
        run([str(binary), "capture"], env=env)
        assert (capture / "first-dcb-000.bin").read_bytes() == bytes.fromhex("001000c000000000")
        assert (capture / "first-ccb-000.bin").read_bytes() == (capture / "first-dcb-000.bin").read_bytes()
        assert "capture_complete=true" in (capture / "first-submission.txt").read_text()
        result = subprocess.run([str(binary), "capture"], env=env, capture_output=True, text=True)
        assert result.returncode == 1 and "capture failed" in result.stderr
        print("PASS capture: exact DCB/CCB snapshots; existing evidence not overwritten")
    with tempfile.TemporaryDirectory(prefix="synthetic-draw-", dir=output) as temp:
        env["PS4_GRAPHICS_CAPTURE_DIR"] = temp
        result = subprocess.run([str(binary), "draw"], env=env, capture_output=True, text=True)
        assert result.returncode == 1 and "without a vertex shader program" in result.stderr
        assert (Path(temp) / "first-dcb-000.bin").read_bytes() == bytes.fromhex("002d01c00300000002000000")
        assert (Path(temp) / "first-ccb-000.bin").exists()
        print("PASS rejected draw captured before semantic rejection")
    with tempfile.TemporaryDirectory(prefix="synthetic-ring-", dir=output) as temp:
        env["PS4_GRAPHICS_CAPTURE_DIR"] = temp
        result = subprocess.run([str(binary), "queue-unsupported"], env=env, capture_output=True, text=True)
        assert result.returncode == -signal.SIGABRT, result.stderr
        capture = Path(temp)
        ring = (capture / "compute-q001-000000-ring.bin").read_bytes()
        assert len(ring) == 64 and ring[:20] == bytes.fromhex("021503c001000000010000000100000001000000")
        metadata = (capture / "compute-q001-000000.txt").read_text()
        assert "RIP=0x123456" in metadata and "read_pointer_advanced=false" in metadata
        assert "capture_complete=true" in metadata and "next_dw=5" in metadata
        assert "PASS abort: no frame count or flip" in result.stderr
        assert "DingDong strict compute ring rejected" in result.stderr
        print("PASS unsupported compute: actual wrapper RIP/import; ring captured; read pointer remains zero")
    with tempfile.TemporaryDirectory(prefix="synthetic-wrap-ring-", dir=output) as temp:
        env["PS4_GRAPHICS_CAPTURE_DIR"] = temp
        result = subprocess.run([str(binary), "queue-wrap-unsupported"], env=env, capture_output=True, text=True)
        assert result.returncode == -signal.SIGABRT and "GCN compute" in result.stderr
        metadata = (Path(temp) / "compute-q001-000001.txt").read_text()
        assert "tail_dw=2" in metadata and "head_dw=3" in metadata
        assert "consumer_dw=14" in metadata and "read_pointer_advanced=false" in metadata
        assert "PASS abort: no frame count or flip" in result.stderr
        print("PASS wrapped unsupported dispatch captured; prior read pointer remains 14")


if __name__ == "__main__":
    main()
