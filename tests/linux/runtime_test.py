#!/usr/bin/env python3
"""Game-free x86-64 Linux tests. Use --fetch once for the pinned PS4Recomp source."""
import argparse
import platform
import resource
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests/runtime"))
sys.path.insert(0, str(ROOT / "tools"))
import bootstrap
from linux_preflight import c_compiler
import fiber_test


def context_header(out, fetch):
    # Use the exact upstream blob even if the reference checkout has local edits.
    name, url, pin = bootstrap.PS4RECOMP
    repo = bootstrap.REFS / name
    if fetch and not repo.exists():
        bootstrap.fetch(repo, url, pin, False)
    if not (repo / ".git").exists():
        raise SystemExit(f"Missing references/{name}. Run with --fetch to fetch {pin}.")
    path = "pkg/runtime/core/recomp_context.h"
    header = out / path
    header.parent.mkdir(parents=True)
    original = subprocess.check_output(["git", "-C", repo, "show", f"{pin}:{path}"])
    header.write_bytes(original)
    subprocess.run(["git", "apply", "--include=" + str(header.relative_to(ROOT)),
                    "--directory=" + str(out.relative_to(ROOT)),
                    bootstrap.OVERLAY], cwd=ROOT, check=True)
    if header.read_bytes() == original:
        raise SystemExit("Translator overlay did not patch recomp_context.h")
    return header.parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fetch", action="store_true", help="fetch only the missing PS4Recomp source")
    parser.add_argument("--memory-only", action="store_true", help="no translator checkout needed")
    args = parser.parse_args()
    if sys.platform != "linux" or platform.machine() != "x86_64":
        parser.error("requires Linux x86-64")
    if not __debug__:
        parser.error("assertions must be enabled")
    compiler, detail = c_compiler()
    if not compiler:
        raise SystemExit(detail)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    build = ROOT / "build/linux"
    build.mkdir(parents=True, exist_ok=True)
    # Trap on undefined behavior even on systems without a separate libubsan package.
    cc = [*compiler, "-std=c11", "-D_DEFAULT_SOURCE", "-Wall", "-Wextra", "-Werror",
          "-fsanitize=undefined", "-fsanitize-undefined-trap-on-error", "-fno-strict-aliasing",
          "-ffp-contract=off", "-Iruntime/linux", "runtime/linux/guest_memory.c"]
    with tempfile.TemporaryDirectory(dir=build) as temp:
        out = Path(temp)
        core = None if args.memory_only else context_header(out, args.fetch)
        for opt in ("-O0", "-O2"):
            memory = out / "memory"
            subprocess.run([*cc, opt, "tests/linux/guest_memory_test.c", "-o", memory], cwd=ROOT, check=True)
            subprocess.run([memory], check=True, timeout=30)
            if core is None:
                continue
            # host_jump deliberately recurses until it escapes via longjmp.
            fiber = out / "fiber"
            subprocess.run([*cc, opt, "-Wno-infinite-recursion", "-pthread", "-I", core,
                            "-Iruntime/modules/libSceFiber", "runtime/modules/libSceFiber/ps4_fiber.c",
                            "tests/runtime/fiber_fixture.c", "tests/linux/fiber_registers.S", "-o", fiber],
                           cwd=ROOT, check=True)
            fiber_test.run_cases("linux " + opt, [str(fiber)], fiber_test.CASES, (-signal.SIGABRT,))


if __name__ == "__main__":
    main()
