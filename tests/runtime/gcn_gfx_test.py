#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Builds and runs the gfx (VS/PS) GCN translator fixture.

The fixture compiles ps4_gcn_msl.mm with gcn_gfx_fixture.mm and ps4_gpu_tiling.c.
It translates hand-encoded synthetic VS/PS programs and executes them in Metal over
a host guest-memory window, comparing against independent expectations (CPU encoders
from the C tiling oracle, hand-derived instruction results). It also translates every
captured VS/PS of the attempt-26 P3D graphics dump (read at runtime from the ignored
local/ directory, never copied into the repository), and compiles the generated MSL
with Metal.

The executor's shared MSL prelude (kCommonMsl) is read verbatim from
ps4_gcn_draw.mm so the composition is tested as the executor will emit it.

Usage:
  python3 tests/runtime/gcn_gfx_test.py [--print-msl DIR] [--no-smoke]

Requires macOS with Metal and clang/clang++.
"""

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
LIB_DIR = REPO / "local/ps4recomp-full/pkg/runtime/modules/libSceGnmDriver"
TRANSLATOR = LIB_DIR / "ps4_gcn_msl.mm"
BATCH = LIB_DIR / "ps4_gcn_batch.mm"
TILING_C = LIB_DIR / "ps4_gpu_tiling.c"
EXECUTOR = LIB_DIR / "ps4_gcn_draw.mm"
FIXTURE = REPO / "tests/runtime/gcn_gfx_fixture.mm"
GRAPHICS = REPO / "local/p3d/boot/attempt-26/graphics"

KEYS_U16 = 16


def parse_draw(path):
    kv = {}
    for line in path.read_text(errors="replace").splitlines():
        for tok in line.split():
            if "=" in tok:
                k, _, v = tok.partition("=")
                if k and v and k not in kv:
                    kv[k] = v
    return kv


def hexval(text):
    return int(text.split()[0], 16)


def build_manifest(out_path):
    """Writes one manifest line per captured program. Returns (count, skipped_reason)."""
    if not GRAPHICS.is_dir():
        return 0, "captured graphics dump not present"
    draws = sorted(GRAPHICS.glob("draw-[0-9][0-9][0-9][0-9].txt"))
    seen = {}
    fetch_dump = {}
    for d in draws:
        kv = parse_draw(d)
        num = d.stem.split("-")[1]
        for stage in ("vs", "ps"):
            prog = kv.get(f"{stage}.program")
            if not prog:
                continue
            key = (stage, prog)
            if key in seen:
                continue
            seen[key] = (num, kv)
        if kv.get("vs.program") and (GRAPHICS / f"draw-{num}-ud0.bin").is_file():
            fetch_dump.setdefault(kv["vs.program"], (num, kv))
    lines = []
    for (stage, prog), (num, kv) in sorted(seen.items()):
        addr = int(prog, 16)
        code = GRAPHICS / f"shader-{addr:010x}.bin"
        if not code.is_file():
            continue
        ud = [kv.get(f"{stage}.user_data[{i}]", "0x0") for i in range(16)]
        ud = [str(int(x, 16)) for x in ud]
        rsrc1 = kv[f"{stage}.rsrc1"]
        rsrc2 = kv[f"{stage}.rsrc2"]
        fields = [stage, f"d{num}", f"0x{addr:x}", str(code), rsrc1, rsrc2] + ud
        if stage == "vs":
            fetch_path, fetch_addr = "-", "0"
            if prog in fetch_dump:
                fnum, _ = fetch_dump[prog]
                fetch_path = str(GRAPHICS / f"draw-{fnum}-ud0.bin")
                fetch_addr = str((int(kv[f"{stage}.user_data[1]"], 16) << 32) | int(kv[f"{stage}.user_data[0]"], 16))
            fields += [fetch_path, fetch_addr]
        else:
            ena = kv.get("spi_ps_input_ena", "0x0")
            addr_r = kv.get("spi_ps_input_addr", "0x0")
            in_ctl = kv.get("spi_ps_in_control", "0x0")
            col = kv.get("spi_shader_col_format", "0x0")
            cntl = [str(int(kv.get(f"spi_ps_input_cntl_{i}", "0x0"), 16)) for i in range(32)]
            fields += [str(int(ena, 16)), str(int(addr_r, 16)), str(int(in_ctl, 16)), str(int(col, 16))] + cntl
        lines.append(" ".join(fields))
    out_path.write_text("\n".join(lines) + "\n")
    return len(lines), None


def extract_common_prelude():
    text = EXECUTOR.read_text()
    m = re.search(r'const char \*const kCommonMsl = R"MSL\((.*?)\)MSL";', text, re.S)
    if not m:
        raise RuntimeError("kCommonMsl not found in ps4_gcn_draw.mm")
    return m.group(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--print-msl", type=Path, help="directory to write generated MSL per shader")
    parser.add_argument("--no-smoke", action="store_true", help="skip the captured-shader smoke")
    args = parser.parse_args()

    for required in (TRANSLATOR, TILING_C, EXECUTOR, FIXTURE):
        if not required.is_file():
            print(f"missing {required}", file=sys.stderr)
            return 2
    for tool in ("clang++", "clang"):
        if not shutil.which(tool):
            print(f"{tool} not found", file=sys.stderr)
            return 2

    build_dir = Path(tempfile.mkdtemp(prefix="gcn-gfx-"))
    tiling_obj = build_dir / "ps4_gpu_tiling.o"
    binary = build_dir / "gcn_gfx_fixture"
    r = subprocess.run(["clang", "-c", "-std=c11", "-O1", "-Wall", f"-I{LIB_DIR}", str(TILING_C), "-o", str(tiling_obj)],
                       capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stderr, file=sys.stderr)
        print("BUILD FAILED (tiling)")
        return 1
    r = subprocess.run(["clang++", "-std=c++17", "-fobjc-arc", "-O1", "-Wall", "-Wno-unused-const-variable",
                        f"-I{LIB_DIR}", str(FIXTURE), str(TRANSLATOR), str(BATCH), str(tiling_obj),
                        "-framework", "Foundation", "-framework", "Metal", "-o", str(binary)],
                       capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout)
        print(r.stderr, file=sys.stderr)
        print("BUILD FAILED")
        return 1
    print(f"built {binary.name} ({build_dir})")

    common = build_dir / "common_prelude.msl"
    common.write_text(extract_common_prelude())
    manifest = build_dir / "manifest.txt"
    if args.no_smoke:
        manifest.write_text("")
        smoke_note = "captured-shader smoke skipped (--no-smoke)"
    else:
        count, why = build_manifest(manifest)
        smoke_note = f"captured programs in manifest: {count}" if why is None else f"captured-shader smoke skipped: {why}"
    print(smoke_note)

    run_args = [str(binary), str(common), str(manifest)]
    if args.print_msl:
        args.print_msl.mkdir(parents=True, exist_ok=True)
        run_args.append(str(args.print_msl))
    run = subprocess.run(run_args, capture_output=True, text=True, timeout=900)
    print(run.stdout, end="")
    if run.stderr:
        print(run.stderr, file=sys.stderr, end="")
    passed = sum(1 for line in run.stdout.splitlines() if line.startswith("PASS "))
    failed = sum(1 for line in run.stdout.splitlines() if line.startswith("FAIL "))
    if run.returncode != 0 or failed or passed == 0:
        print(f"RESULT: FAILED (pass={passed} fail={failed} rc={run.returncode})")
        return 1
    print(f"RESULT: PASSED (pass={passed} fail=0)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
