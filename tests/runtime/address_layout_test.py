#!/usr/bin/env python3
"""Build and run the address-layout fixture (address_layout_fixture.c, decision 0008).

Compiles the real local core/ps4_address_layout.c and kernel/memory/ps4_direct_mem.c with UBSan at -O0
and -O2 (not ASan: its shadow reservation is address space in use, the quantity under test). Covers the
address space in use, the development budget (PS4_ADDRESS_BUDGET_GIB; malformed values exit 2,
exceeding it exits 3), the layout choice (16G without a budget, compact under an iOS-like one, none
when nothing fits, values preset in the environment kept), and P3D's GPU pool override
(PS4_GPU_POOL_SIZE) on a synthesized image, including rejected values and other executables. No game data.
"""
from pathlib import Path
import subprocess


def main():
    root = Path(__file__).resolve().parents[2]
    runtime = root / "local/ps4recomp-full/pkg/runtime"
    output = root / "local/p3d/boot/address-layout-fixture"
    output.mkdir(parents=True, exist_ok=True)
    for optimization in ("-O0", "-O2"):
        binary = output / ("address_layout_fixture" + optimization)
        subprocess.run(["clang", "-std=gnu11", optimization, "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                        "-I", str(runtime / "core"), "-I", str(runtime / "kernel/memory"),
                        str(runtime / "core/ps4_address_layout.c"),
                        str(runtime / "kernel/memory/ps4_direct_mem.c"),
                        str(root / "tests/runtime/address_layout_fixture.c"),
                        "-o", str(binary)], check=True)
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=120)
        print(result.stdout.strip())
        assert result.returncode == 0 and "PASS address layout fixture" in result.stdout, \
            (result.returncode, result.stdout[-4000:], result.stderr[-4000:])
        assert "runtime error:" not in result.stderr, result.stderr[-4000:]
        for line in ("FATAL PS4_ADDRESS_BUDGET_GIB='abc'", "FATAL development address-space budget exceeded",
                     "the largest run is 0.25 GiB", "FATAL PS4_GPU_POOL_SIZE='1537M'",
                     "FATAL PS4_GPU_POOL_SIZE is only defined for the P3D CUSA12636 executable",
                     "address-space layout 'compact'", "address-space layout: none fits"):
            assert line in result.stderr, (line, result.stderr[-4000:])
        print(f"PASS {optimization} address layout fixture")


if __name__ == "__main__":
    main()
