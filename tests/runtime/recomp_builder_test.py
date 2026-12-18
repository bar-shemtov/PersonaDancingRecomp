#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the app's Go build driver (tools/recomp_builder) against the developer flow's Python.

The shared macOS app builds the game with recomp-builder (docs/decisions/0010). It ports
ps4_intake.plaintext_image (SELF -> ELF), full_boot_build.tune_ninja, build_ps4gpu.wire_ninja and
ios_build.ios_ninja; this test runs both implementations on the same inputs and requires identical
results. It also runs the Go unit tests and checks that bundle-scan fails on planted game bytes and
translated-code symbols and passes on a clean bundle.

Synthetic inputs need no game files. With the local P3D folder present it also compares the real
eboot.bin and PRX modules (hashes only are printed). Run from the repository root.
"""
import json
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import build_ps4gpu as gpu  # noqa: E402
import full_boot_build as full  # noqa: E402
import ios_build  # noqa: E402
import ps4_intake  # noqa: E402

BUILDER = ROOT / "tools/recomp_builder"
failures = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f": {detail}" if detail and not ok else ""), flush=True)
    if not ok:
        failures.append(name)


def elf(programs, entry, sections=0):
    """ELF64 AMD64 header + program headers; programs are (type, flags, offset, vaddr, filesz, memsz)."""
    header = b"\x7fELF\x02\x01\x01" + bytes(9) + struct.pack("<HHIQQQIHHHHHH", 2, 62, 1, entry, 64, 0, 0, 64, 56,
                                                            len(programs), 64, sections, 0)
    table = b"".join(struct.pack("<IIQQQQQQ", t, f, o, v, v, fs, ms, 0x1000) for t, f, o, v, fs, ms in programs)
    return header + table


def self_file(elf_headers, segments, trailer=b""):
    """SELF: 32-byte header, segment table, embedded ELF headers, payloads; segments are
    (flags, payload, program_index)."""
    count = len(segments)
    base = 32 + count * 32
    offset = base + len(elf_headers)
    table, payloads = b"", b""
    for flags, payload, index in segments:
        table += struct.pack("<QQQQ", flags | (index << 20), offset + len(payloads), len(payload), len(payload))
        payloads += payload
    declared = offset + len(payloads)
    header = b"O\x15=\x1d" + bytes([0, 1, 1, 0x12]) + bytes(8) + struct.pack("<QH", declared, count) + bytes(6)
    return header + table + elf_headers + payloads + trailer


def fixtures():
    code = random.Random(1).randbytes(0x200).replace(b"\0", b"\1")
    data = random.Random(2).randbytes(0x100)
    progs = [(1, 5, 0x1000, 0x400000, len(code), len(code)), (1, 6, 0x1200, 0x600000, len(data), 0x200)]
    headers = elf(progs, 0x400010)
    plain = bytearray(0x1300)
    plain[:len(headers)] = headers
    plain[0x1000:0x1200] = code
    plain[0x1200:0x1300] = data
    blocked = 0x800
    lib = elf(progs + [(0x6fffff01, 0, 0x1300, 0, 16, 0)], 0x400010)
    return {
        "plain-elf": bytes(plain),
        "self": self_file(headers, [(blocked, code, 0), (blocked, data, 1)]),
        "self-libversion-trailer": self_file(lib, [(blocked, code, 0), (blocked, data, 1)], trailer=b"T" * 16),
        "self-encrypted": self_file(headers, [(blocked | 2, code, 0), (blocked, data, 1)]),
        "self-compressed": self_file(headers, [(blocked | 8, code, 0), (blocked, data, 1)]),
        "self-duplicate-mapping": self_file(headers, [(blocked, code, 0), (blocked, code, 0)]),
        "self-missing-segment": self_file(headers, [(blocked, code, 0)]),
        "self-sections": self_file(elf(progs, 0x400010, sections=3), [(blocked, code, 0), (blocked, data, 1)]),
        "entry-outside-code": self_file(elf(progs, 0x700000), [(blocked, code, 0), (blocked, data, 1)]),
        "bad-magic": b"\x00PKG" + bytes(64),
        "truncated": self_file(headers, [(blocked, code, 0), (blocked, data, 1)])[:100],
    }


def go_elf(builder, data, work):
    source, target = work / "in.bin", work / "out.elf"
    source.write_bytes(data)
    target.unlink(missing_ok=True)
    result = subprocess.run([str(builder), "prepare-elf", "--in", str(source), "--out", str(target)],
                            capture_output=True, text=True)
    if result.returncode == 0:
        return target.read_bytes(), None
    return None, result.stderr.strip()


def python_elf(data):
    try:
        return ps4_intake.plaintext_image(data)[0], None
    except ps4_intake.FormatError as error:
        return None, f"FormatError: {error}"


SAMPLE_NINJA = """ninja_required_version = 1.5

cflags = -target arm64-apple-darwin -mcpu=apple-m1 -O2 -fvisibility=hidden -Wno-parentheses-equality -I. -Iruntime/core -I/tc/3rdparty/libatrac9/C/src -I/opt/homebrew/opt/freetype/include/freetype2 -I/opt/homebrew/opt/libpng/include/libpng16

rule compile_c
  command = clang -MD -MF $out.d $cflags -c $in -o $out
  depfile = $out.d
  deps = gcc
  description = CC $in

ldflags = -target arm64-apple-darwin -Wl,-dead_strip -Wl,-x -framework Metal -framework Cocoa /tc/3rdparty/libatrac9/libatrac9.a -L/opt/homebrew/opt/freetype/lib -lfreetype

rule link_bin
  command = clang $in $ldflags -o $out
  description = LINK $out

build main.o: compile_c main.c
build code_000.o: compile_c code_000.c
build runtime/core/ps4_config.o: compile_c runtime/core/ps4_config.c
build runtime/modules/libSceVideoOut/ps4_ios_host.o: compile_m runtime/modules/libSceVideoOut/ps4_ios_host.m

build ps4_app: link_bin main.o code_000.o runtime/core/ps4_config.o runtime/modules/libSceVideoOut/ps4_ios_host.o
default ps4_app
"""


def go_ninja(builder, text, ops, work):
    (work / "build.ninja").write_text(text)
    (work / "ops.json").write_text(json.dumps(ops))
    result = subprocess.run([str(builder), "ninja-edit", "--in", str(work / "build.ninja"), "--out", str(work / "out.ninja"),
                             "--ops", str(work / "ops.json")], capture_output=True, text=True)
    if result.returncode != 0:
        return "ERROR: " + result.stderr.strip()
    return (work / "out.ninja").read_text()


def main() -> int:
    environment = full.go_environment()
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        builder, scan = work / "recomp-builder", work / "bundle-scan"
        for command in (["go", "vet", "./..."], ["go", "test", "./..."],
                        ["go", "build", "-trimpath", "-o", str(builder), "./cmd/recomp-builder"],
                        ["go", "build", "-trimpath", "-o", str(scan), "./cmd/bundle-scan"]):
            result = subprocess.run(command, cwd=BUILDER, env=environment, capture_output=True, text=True)
            check(" ".join(command[:2]), result.returncode == 0, result.stdout + result.stderr)
            if result.returncode != 0:
                return 1

        for name, data in fixtures().items():
            go, go_error = go_elf(builder, data, work)
            py, py_error = python_elf(data)
            same = go == py and (go_error is None) == (py_error is None)
            if go_error and py_error:
                same = go_error == py_error
            check(f"SELF/ELF {name}", same, f"go={go_error or len(go)} python={py_error or len(py)}")

        game = full.APP_DIR
        if (game / "eboot.bin").exists():
            for path in [game / "eboot.bin", *sorted((game / "sce_module").glob("*.prx"))]:
                go, go_error = go_elf(builder, path.read_bytes(), work)
                py, py_error = python_elf(path.read_bytes())
                check(f"SELF/ELF local {path.name}", go == py and go_error is None,
                      f"go={go_error} python={py_error}")
        else:
            print("SKIP local game folder comparison (no extracted CUSA12636)")

        stage = {"include": "/tc/macos/include/ps4gpu", "link": ["/tc/macos/lib/libps4gpu_app.a", "-lc++"]}
        for opt, runtime_opt in (("2", ""), ("2", "0"), ("0", "")):
            python = full.tune_ninja(SAMPLE_NINJA, opt, runtime_opt or None) if f" -O{opt} " in SAMPLE_NINJA else None
            if python is None:
                continue
            python = gpu.wire_ninja(python, stage)
            go = go_ninja(builder, SAMPLE_NINJA, [{"op": "tune", "opt": opt, "runtime_opt": runtime_opt},
                                                   {"op": "wire", "stage": stage}], work)
            check(f"tune_ninja+wire_ninja -O{opt} runtime {runtime_opt or 'same'}", go == python)
        go = go_ninja(builder, SAMPLE_NINJA, [{"op": "tune", "opt": "1", "runtime_opt": "0"}], work)
        check("tune_ninja rejects a missing -O flag", go.startswith("ERROR"), go[:80])

        try:
            target = " ".join(ios_build.target_flags("iphoneos"))
        except (OSError, subprocess.CalledProcessError):
            target = None
        if target:
            gpu_ios = {"include": "/tc/macos/include/ps4gpu", "link": ["/tc/ios/lib/libps4gpu_bundle.a", "-lc++"]}
            for gpu_stage in (None, gpu_ios):
                python = ios_build.ios_ninja(full.tune_ninja(SAMPLE_NINJA, "2", None), "iphoneos", Path("/tc/ios/libatrac9.a"),
                                             Path("/tc/ios/freetype"), gpu_stage)
                go = go_ninja(builder, SAMPLE_NINJA, [{"op": "tune", "opt": "2"}, {"op": "ios", "options": {
                    "TargetFlags": target, "Atrac9": "/tc/ios/libatrac9.a", "FreeType": "/tc/ios/freetype",
                    "PrefixMap": str(ROOT), "GPU": gpu_stage}}], work)
                check(f"ios_ninja ({'shadps4' if gpu_stage else 'metal-compute'})", go == python)
        else:
            print("SKIP ios_ninja comparison (no iPhoneOS SDK)")
        mac = go_ninja(builder, SAMPLE_NINJA, [{"op": "tune", "opt": "2"}, {"op": "wire", "stage": stage},
                                                {"op": "mac", "options": {"Target": "arm64-apple-macos26.0",
                                                                          "FreeType": ".toolchain/macos/freetype"}}], work)
        check("app macOS edit drops Homebrew and pins the target",
              "/opt/homebrew" not in mac and "-lfreetype" not in mac and "-target arm64-apple-macos26.0 -mcpu" in mac
              and ".toolchain/macos/freetype/lib/libfreetype.a" in mac and "-DPS4_GPU_BACKEND_SHADPS4=1" in mac, mac[:200])

        # bundle-scan: a clean bundle passes; planted bytes and a translated symbol fail.
        reference = work / "guest_image.bin"
        reference.write_bytes(random.Random(3).randbytes(64 << 10))
        bundle = work / "Clean.app/Contents/Resources"
        bundle.mkdir(parents=True)
        (bundle / "notes.txt").write_text("nothing here\n")
        clean = subprocess.run([str(scan), "--bundle", str(work / "Clean.app"), "--reference", str(reference)],
                               capture_output=True, text=True)
        check("bundle-scan passes a clean bundle", clean.returncode == 0, clean.stdout[-500:])
        planted = work / "Planted.app/Contents/Resources"
        planted.mkdir(parents=True)
        (planted / "data.bin").write_bytes(b"x" * 1001 + reference.read_bytes()[5000:13000] + b"y" * 7)
        result = subprocess.run([str(scan), "--bundle", str(work / "Planted.app"), "--reference", str(reference)],
                                capture_output=True, text=True)
        check("bundle-scan finds 8000 planted game bytes", result.returncode == 1 and "game-bytes" in result.stdout,
              result.stdout[-500:])
        symbol = work / "Symbol.app/Contents/MacOS"
        symbol.mkdir(parents=True)
        (work / "fn.c").write_text("void fn_0x21dc40(void *ctx) { (void)ctx; }\nint main(void) { fn_0x21dc40(0); return 0; }\n")
        subprocess.run(["xcrun", "clang", "-o", str(symbol / "tool"), str(work / "fn.c")], check=True)
        result = subprocess.run([str(scan), "--bundle", str(work / "Symbol.app")], capture_output=True, text=True)
        check("bundle-scan finds a translated-code symbol", result.returncode == 1 and "translated-symbol" in result.stdout,
              result.stdout[-500:])
        named = work / "Named.app/Contents/Resources"
        named.mkdir(parents=True)
        (named / "eboot.bin").write_bytes(b"\0")
        (named / "readme.txt").write_text("CUSA12636\n")
        result = subprocess.run([str(scan), "--bundle", str(work / "Named.app")], capture_output=True, text=True)
        check("bundle-scan finds game file names and title ids",
              result.returncode == 1 and "game-file-name" in result.stdout and "title-id" in result.stdout, result.stdout[-500:])

    print(f"recomp_builder_test: {'FAIL ' + ', '.join(failures) if failures else 'all passed'}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
