#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Cold compile benchmark for translated P3D draw pipelines (development tool).

For every captured draw pair (VS, PS) in the attempt-26 P3D graphics dump, the bench
translates both stages with the translator, composes the draw library through the
executor's own composition (ps4_gcn_compose_draw_msl), and compiles it cold with
Metal: a unique salt comment defeats the Metal disk cache, and each library is compiled
from source and both draw pipelines are created. Timings are reported per job.

--old builds the same bench against the committed (HEAD) translator and executor, so the
old and new emission can be compared. --dumps adds the composed executor MSL dumps of an
earlier run (for example local/p3d/boot/msl-59) as cold compiles of the old form.

Captured dumps are read at runtime from local/ and never copied into the repository.
Results go to stdout and to the --out directory (a temporary directory by default).

Usage:
  python3 tools/boot_tests/gcn_compile_bench.py [--old] [--dumps DIR] [--out DIR]
                                                [--limit N] [--timeout SEC]
Requires macOS with Metal and clang++.
"""

import argparse
import importlib.util
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
LIB_REL = "local/ps4recomp-full/pkg/runtime/modules/libSceGnmDriver"
LIB_DIR = REPO / LIB_REL
FIXTURE = HERE / "gcn_compile_bench.mm"
GRAPHICS = REPO / "local/p3d/boot/attempt-26/graphics"
SOURCES = ["ps4_gcn_msl.mm", "ps4_gcn_draw.mm", "ps4_gcn_draw.h", "ps4_gcn_msl.h",
           "ps4_gpu_tiling.c", "ps4_gpu_tiling.h"]
TRANSLATOR_SRC = "ps4_gcn_msl.mm"
EXECUTOR_SRC = "ps4_gcn_draw.mm"

# Appended to the HEAD executor copy so the old build exposes the same composition entry.
COMPOSE_WRAPPER = """
std::string ps4_gcn_compose_draw_msl(const char *vs_msl, const char *vs_fn, const char *ps_msl,
                                      const char *ps_fn) {
    return ComposeMsl(vs_msl, vs_fn, ps_msl, ps_fn);
}
"""


def load_gfx_test():
    spec = importlib.util.spec_from_file_location("gcn_gfx_test", HERE / "gcn_gfx_test.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def head_copy(dst: Path):
    """Copies the pre-change runtime sources into dst, adding the composition wrapper.

    local/ is git-ignored, so the committed sources are not available through git. The
    generated build tree (generated/p3d/boot-debug-11) mirrors the runtime from before the
    compile-time changes; the caller must verify that mirror is the old form (the bench
    prints the marker check result).
    """
    dst.mkdir(parents=True, exist_ok=True)
    src = REPO / "generated/p3d/boot-debug-11/runtime/modules/libSceGnmDriver"
    for name in SOURCES:
        if not (src / name).is_file():
            raise RuntimeError(f"missing pre-change source {src / name}")
        (dst / name).write_bytes((src / name).read_bytes())
    marks = (dst / TRANSLATOR_SRC).read_text().count("EmitStructuredBody") + \
        (dst / EXECUTOR_SRC).read_text().count("PipelineArchive")
    if marks:
        raise RuntimeError("generated mirror already contains the new emission; cannot build the old form")
    # The HEAD executor has no composition entry; add the same wrapper as the working tree.
    with (dst / EXECUTOR_SRC).open("a") as fh:
        fh.write(COMPOSE_WRAPPER)
    # The HEAD header lacks the declaration; declare it before use.
    hdr = dst / "ps4_gcn_draw.h"
    text = hdr.read_text()
    decl = ("std::string ps4_gcn_compose_draw_msl(const char *vs_msl, const char *vs_fn, const char *ps_msl,\n"
            "                                      const char *ps_fn);\n")
    text = text.replace("#endif  // PS4_GCN_DRAW_H", decl + "\n#endif  // PS4_GCN_DRAW_H")
    text = text.replace("#include <cstdint>\n", "#include <cstdint>\n#include <string>\n", 1)
    hdr.write_text(text)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--old", action="store_true", help="bench the committed HEAD translator and executor")
    ap.add_argument("--dumps", type=Path, help="directory of composed executor MSL dumps (draw-*.metal)")
    ap.add_argument("--out", type=Path, help="directory for composed libraries (default: temporary)")
    ap.add_argument("--limit", type=int, default=0, help="only the first N raster pairs (0 = all)")
    ap.add_argument("--timeout", type=int, default=3600, help="seconds for the whole bench")
    ap.add_argument("--cap", type=int, default=240, help="seconds one cold compile may take before it is reported over budget")
    args = ap.parse_args()

    if not shutil.which("clang++"):
        print("clang++ not found", file=sys.stderr)
        return 2
    if not GRAPHICS.is_dir():
        print(f"captured graphics dump not present: {GRAPHICS}", file=sys.stderr)
        return 2

    work = Path(tempfile.mkdtemp(prefix="gcn-bench-"))
    out_dir = args.out or (work / "libs")
    out_dir.mkdir(parents=True, exist_ok=True)
    if args.old:
        src_dir = work / "head-src"
        head_copy(src_dir)
    else:
        src_dir = LIB_DIR

    gfx = load_gfx_test()
    manifest = work / "manifest.txt"
    count, why = gfx.build_manifest(manifest)
    if why is not None:
        print(f"manifest: {why}", file=sys.stderr)
        return 2
    lines = [ln.split() for ln in manifest.read_text().splitlines() if ln.strip()]
    index = {}
    for i, t in enumerate(lines):
        index[(t[0], int(t[2], 16))] = i

    jobs = []
    seen = set()
    for d in sorted(GRAPHICS.glob("draw-[0-9][0-9][0-9][0-9].txt")):
        kv = gfx.parse_draw(d)
        vs, ps = kv.get("vs.program"), kv.get("ps.program")
        if not vs or not ps:
            continue
        key = (int(vs, 16), int(ps, 16))
        if key in seen:
            continue
        seen.add(key)
        vi, pi = index.get(("vs", key[0])), index.get(("ps", key[1]))
        if vi is None or pi is None:
            continue
        label = f"{d.stem}_vs{key[0]:x}_ps{key[1]:x}"
        jobs.append(f"raster {vi} {pi} {label}")
    if args.limit:
        jobs = jobs[: args.limit]
    if args.dumps:
        for dump in sorted(args.dumps.glob("draw-*.metal")):
            jobs.append(f"file {dump} old-dump-{dump.stem}")
    jobs_path = work / "jobs.txt"
    jobs_path.write_text("\n".join(jobs) + "\n")

    binary = work / "gcn_compile_bench"
    build_cmd = ["clang++", "-std=c++17", "-fobjc-arc", "-O2", "-Wall", "-Wno-unused-const-variable",
                 f"-I{src_dir}", str(FIXTURE), str(src_dir / TRANSLATOR_SRC), str(src_dir / EXECUTOR_SRC),
                 str(src_dir / "ps4_gpu_tiling.c"),
                 *([str(src_dir / "ps4_gcn_batch.mm")] if (src_dir / "ps4_gcn_batch.mm").is_file() else []),
                 "-framework", "Foundation", "-framework", "Metal",
                 "-o", str(binary)]
    res = subprocess.run(build_cmd, capture_output=True, text=True)
    if res.returncode != 0:
        print(res.stdout)
        print(res.stderr, file=sys.stderr)
        print("BUILD FAILED")
        return 1
    print(f"built bench ({'HEAD' if args.old else 'working tree'}) from {src_dir}")
    print(f"manifest lines: {count}; jobs: {len(jobs)}; libraries in {out_dir}")

    # Stream each RESULT line as its job finishes. A job that exceeds the per-compile cap makes the
    # fixture exit with status 3 after reporting it; the remaining jobs are then run in a new process.
    all_rows = []
    rc = 0
    remaining = list(jobs)
    total_start = time.monotonic()
    while remaining:
        jobs_path.write_text("\n".join(remaining) + "\n")
        proc = subprocess.Popen([str(binary), str(manifest), str(jobs_path), str(out_dir), str(args.cap)],
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        seg = []
        for line in proc.stdout:
            seg.append(line)
            if line.startswith("RESULT\t"):
                f = line.rstrip("\n").split("\t")
                print(f"[{time.monotonic() - total_start:7.1f}s] {f[1]} {f[2]} lib={f[5]} vs={f[6]} "
                      f"raster={f[7]} ms {f[8]}", flush=True)
            if time.monotonic() - total_start > args.timeout:
                proc.kill()
                print("BENCH TIMED OUT", flush=True)
                break
        proc.wait()
        err_text = proc.stderr.read()
        if err_text:
            print(err_text, end="", file=sys.stderr)
        seg_rows = [ln.rstrip("\n").split("\t") for ln in seg if ln.startswith("RESULT\t")]
        all_rows.extend(seg_rows)
        rc = proc.returncode
        if rc == 3 and seg_rows and seg_rows[-1][-1].startswith("over budget"):
            remaining = remaining[len(seg_rows):]  # each segment consumes one job per RESULT line
            continue
        break
    rows = all_rows
    print("label\tkind\tmsl_bytes\ttranslate_ms\tlib_ms\tvs_pipe_ms\traster_pipe_ms\tstatus")
    failures = 0
    for r in rows:
        print("\t".join(r[1:]))
        if r[-1] != "ok":
            failures += 1
    raster = [r for r in rows if r[2] == "raster"]
    if raster:
        # Cold total of a raster job: library compile plus both pipelines (columns 5..7).
        ok_totals = [float(r[5]) + float(r[6]) + float(r[7]) for r in raster if r[-1] == "ok"]
        worst = max(ok_totals) if ok_totals else 0.0
        over = [r[1] for r in raster if r[-1].startswith("over budget") or
                (r[-1] == "ok" and float(r[5]) + float(r[6]) + float(r[7]) >= 3000.0)]
        print(f"SUMMARY rows={len(rows)} failed={failures} worst_raster_cold_ms={worst:.0f} "
              f"over_3000ms={len(over)}")
    if rc != 0 or len(rows) != len(jobs):
        print(f"RESULT: FAILED (rc={rc} rows={len(rows)} jobs={len(jobs)})")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
