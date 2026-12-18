#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Differential test: original x86_64 instructions (Rosetta 2) vs lifted ARM64 C.

Run from the repository root, for example:

  python3 tools/oracle/simd_diff/simd_diff.py \
      --cases tools/oracle/simd_diff/cases_synthetic.txt \
      --cases local/p3d/simd-diff/inventory/cases-priority.txt \
      --out local/p3d/simd-diff/run-1

Every case is assembled by clang, decoded by the translator's x86asm decoder
and lifted by the real lifter (pkg/lifter). Both sides receive identical,
deterministically generated inputs (all GPRs, RFLAGS status bits, all 16 YMM
registers, MXCSR, an x87 stack for x87 cases and a 256-byte memory window) and
the complete resulting state is compared. Outputs stay under ignored local/.
Uses installed Go (offline, vendored), clang and Rosetta only.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
HERE = Path(__file__).resolve().parent
SOURCE = ROOT / "local/ps4recomp-full"
GO_ENV = dict(os.environ, GOTOOLCHAIN="local", GOPROXY="off", GOSUMDB="off", GOWORK="off")


def run(command, **kwargs):
    print("run:", " ".join(map(str, command)), flush=True)
    return subprocess.run(list(map(str, command)), check=True, **kwargs)


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def shard(binaries, out, first, end, inputs, detail):
    x86, arm = binaries
    log = out / f"detail-{first:05d}.log"
    with log.open("w") as err:
        producer = subprocess.Popen(["arch", "-x86_64", str(x86), str(first), str(end), str(inputs)],
                                    stdout=subprocess.PIPE)
        consumer = subprocess.run([str(arm), str(first), str(end), str(inputs), str(detail)],
                                  stdin=producer.stdout, stdout=subprocess.PIPE, stderr=err, text=True)
        producer.stdout.close()
        producer.wait()
    if producer.returncode != 0 or consumer.returncode not in (0, 1):
        raise RuntimeError(f"shard {first}-{end}: x86={producer.returncode} arm={consumer.returncode}, see {log}")
    return consumer.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cases", type=Path, action="append", required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--inputs", type=int, default=6000,
                        help="inputs per case (the first 4866 are structured edge/pair blocks)")
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--detail", type=int, default=3, help="detailed mismatches printed per case")
    parser.add_argument("--opt", default="0", help="ARM64 optimization level (the game build uses -O0)")
    parser.add_argument("--ubsan", action="store_true", help="build lifted code with UBSan (reports, recovers)")
    args = parser.parse_args()
    out = args.out.resolve()
    if not out.is_relative_to(ROOT / "local"):
        raise SystemExit("--out must be under ignored local/")
    out.mkdir(parents=True, exist_ok=True)

    text = "".join(Path(c).read_text() + "\n" for c in args.cases)
    (out / "cases.txt").write_text(text)
    tool = ROOT / "build/simd_diff"
    run(["go", "vet", "-mod=vendor", HERE / "simd_diff.go"], cwd=SOURCE, env=GO_ENV)
    run(["go", "build", "-mod=vendor", "-o", tool, HERE / "simd_diff.go"], cwd=SOURCE, env=GO_ENV)
    run([tool, "asm", "-cases", out / "cases.txt", "-out", out])
    run(["xcrun", "clang", "-arch", "x86_64", "-c", out / "cases.S", "-o", out / "cases.o"])
    run([tool, "emit", "-cases", out / "cases.txt", "-object", out / "cases.o", "-out", out])

    x86 = out / "runner_x86_64"
    arm = out / "runner_arm64"
    run(["xcrun", "clang", "-arch", "x86_64", "-std=c11", "-O1", "-Wall", "-Wextra", "-DSIMD_DIFF_X86",
         "-I", out, "-I", HERE, HERE / "runner.c", HERE / "x86_trampoline.S", out / "cases.o", "-o", x86])
    arm_flags = ["xcrun", "clang", "-arch", "arm64", "-mcpu=apple-m1", "-std=gnu11", f"-O{args.opt}",
                 "-fno-strict-aliasing", "-ffp-contract=off", "-Wno-parentheses-equality",
                 "-Wno-unused-variable", "-Wno-unused-but-set-variable",
                 "-I", SOURCE / "pkg/runtime/core", "-I", out, "-I", HERE]
    if args.ubsan:
        arm_flags += ["-fsanitize=undefined", "-fsanitize-recover=all"]
    # Out-of-line SIMD helpers (e.g. recomp_vpcmpistri) live in the real core
    # runtime. Link it unchanged; its unrelated references to kernel/module
    # services are never called here and stay lazily bound.
    runtime_includes = []
    for directory in sorted(p for p in (SOURCE / "pkg/runtime").rglob("*") if p.is_dir()):
        runtime_includes += ["-I", directory]
    runtime_object = out / "recomp_runtime.o"
    run(arm_flags[:7] + ["-Wno-parentheses-equality", "-I", SOURCE / "pkg/runtime/core"] + runtime_includes +
        ["-c", SOURCE / "pkg/runtime/core/recomp_runtime.c", "-o", runtime_object])
    run(arm_flags + [HERE / "runner.c", runtime_object, "-Wl,-undefined,dynamic_lookup", "-o", arm])

    manifest = [line.split("\t") for line in (out / "manifest.tsv").read_text().splitlines()[1:]]
    count = len(manifest)
    step = max(1, (count + args.jobs * 4 - 1) // (args.jobs * 4))
    ranges = [(a, min(count, a + step)) for a in range(0, count, step)]
    results = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = [pool.submit(shard, (x86, arm), out, a, b, args.inputs, args.detail) for a, b in ranges]
        for future in futures:
            results.append(future.result())
    rows = [line.split("\t") for chunk in results for line in chunk.splitlines() if line]
    rows.sort(key=lambda r: int(r[0]))
    with (out / "results.tsv").open("w") as f:
        f.write("index\tverdict\tinputs\tmismatches\tnan_only\tx86_faults\tcase\tdecoded\tlift_status\n")
        for r in rows:
            m = manifest[int(r[0])]
            f.write("\t".join(r + [m[3], m[4]]) + "\n")
    with (out / "detail.log").open("w") as f:
        for a, _ in ranges:
            part = out / f"detail-{a:05d}.log"
            f.write(part.read_text())
            part.unlink()
    summary = {}
    for r in rows:
        summary[r[1]] = summary.get(r[1], 0) + 1
    provenance = {
        "cases": [str(c) for c in args.cases], "case_count": count, "inputs_per_case": args.inputs,
        "arm_opt": args.opt, "ubsan": args.ubsan, "summary": summary,
        "oracle": "x86_64 original instructions under Rosetta 2 (not physical x86 hardware)",
        "source_hashes": {p: sha256(SOURCE / p) for p in (
            "pkg/lifter/simd.go", "pkg/lifter/simd_avx.go", "pkg/lifter/simd_avx_ext.go",
            "pkg/lifter/fpu.go", "pkg/lifter/lifter.go", "pkg/runtime/core/recomp_context.h")},
        "tool_hashes": {p.name: sha256(p) for p in sorted(HERE.iterdir()) if p.is_file()},
    }
    (out / "provenance.json").write_text(json.dumps(provenance, indent=2) + "\n")
    print(json.dumps(summary))
    for r in rows:
        if r[1] != "PASS":
            print("\t".join(r[:6] + [r[6]]))
    return 0 if set(summary) == {"PASS"} else 1


if __name__ == "__main__":
    sys.exit(main())
