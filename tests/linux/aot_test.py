#!/usr/bin/env python3
"""Translate two synthetic AMD64 guests and run both the dispatch harness and generated Linux executable."""
import json
import os
from pathlib import Path
import resource
import shutil
import signal
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import linux_build
from linux_preflight import c_compiler


def translate(work, compiler):
    guest = linux_build.assemble(work, compiler, "aot_guest")
    print(f"Synthetic guest [0x401000,0x401014), SHA256 {linux_build.digest(guest)}")
    subprocess.run(["./ps4-recomp", "-compile=false", "-o", "dispatch", guest], cwd=work, check=True)
    return work / "dispatch"


def check_start(work, compiler):
    guest = linux_build.assemble(work, compiler, "start_guest")
    sha = linux_build.digest(guest)
    print(f"Synthetic entry [0x401000,0x401064), SHA256 {sha}")
    profile = work / "profile.json"
    hook = {"address": "0x401000", "expect": "ret", "function": "fixtureUI"}
    profile.write_text(json.dumps({"executable_sha256": sha, "hooks": [hook]}))
    failed = subprocess.run(["./ps4-recomp", "-compile=false", "-linux-cpu", ROOT / "runtime/linux",
                             "-check-hooks", profile, "-o", "invalid", guest], cwd=work,
                            text=True, capture_output=True, timeout=30)
    assert failed.returncode and "expected" in failed.stderr and "0x401000" in failed.stderr, failed
    hook["expect"] = "mov eax, 0x510000"
    profile.write_text(json.dumps({"executable_sha256": sha, "hooks": [hook]}))
    out = linux_build.build_cpu(work, compiler, guest, profile)
    graph = (out / "build.ninja").read_text()
    for forbidden in (".m.o", ".mm.o", "-framework", "-lc++", "/opt/homebrew", "Metal"):
        assert forbidden not in graph, forbidden

    # Link a second main against the same graph to inspect the runtime directly.
    shutil.copyfile(ROOT / "tests/linux/cpu_services.c", out / "cpu_services.c")
    link = next(line for line in graph.splitlines() if line.startswith("build ps4_app: link "))
    services = link.replace("ps4_app:", "services:").replace("main.c.o", "cpu_services.c.o")
    (out / "services.ninja").write_text("include build.ninja\nbuild cpu_services.c.o: cc cpu_services.c\n"
                                        + services + "\n")
    env = dict(os.environ, CC="./cc-linux")
    subprocess.run(["ninja", "-f", "services.ninja", "services"], cwd=out, env=env, check=True)
    subprocess.run(["./services"], cwd=out, env={}, check=True, timeout=15)
    missing = subprocess.run(["./services", "signal"], cwd=out, env={}, capture_output=True, text=True, timeout=15)
    assert missing.returncode == -signal.SIGABRT and "shim_pthread_sigmask" in missing.stderr, missing

    def run(status, message, argument="ok", **env):
        result = subprocess.run(["./ps4_app", argument], cwd=out, text=True, capture_output=True,
                                env={"PS4_RECOMP_MEM": "128M", **env}, timeout=15)
        assert result.returncode == status, result
        assert message in (result.stderr if status else result.stdout), result
        if status != -signal.SIGABRT and status:
            assert "Executing _start" not in result.stdout, result
        print(f"PASS generated entry ({status}) {message}")

    run(0, "Execution complete.")
    run(-signal.SIGABRT, "Unresolved indirect jump/call to 0x510000", "no")
    run(2, "guest argument 1 exceeds 255 bytes", "x" * 256)
    run(3, "guest views and guards", PS4_ADDRESS_BUDGET_GIB="0.20")
    run(1, "Invalid Linux guest window", PS4_RECOMP_MEM="64M")
    image = out / "guest_image.bin"
    with image.open("r+b") as stream:
        stream.write(b"X")
    run(1, "Guest image does not match translated code")
    image.write_bytes(b"X")
    run(1, "Invalid guest image size")
    image.unlink()
    run(1, "Failed to open guest image file")


def main():
    if not __debug__ or sys.platform != "linux" or os.uname().machine != "x86_64":
        raise SystemExit("Run with assertions enabled on x86-64 Linux")
    compiler, detail = c_compiler()
    if not compiler:
        raise SystemExit(detail)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    build = ROOT / "build/linux"
    build.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=build) as directory:
        work = Path(directory)
        linux_build.build_translator(work)
        check_start(work, compiler)
        out = translate(work, compiler)
        # Only the actual registration, dispatch and unresolved-import paths are needed.
        # Drop unrelated services at link time. Any new dependency on one must fail the link.
        for opt in ("-O0", "-O2"):
            exe = out / "host"
            cc = [*compiler, "-std=gnu11", opt, "-fno-strict-aliasing", "-ffp-contract=off",
                  "-ffunction-sections", "-fdata-sections", "-pthread", "-Iruntime/core"]
            subprocess.run([*cc, "-Iruntime/kernel/memory",
                            "-Iruntime/kernel/vfs", "-Iruntime/modules/libkernel",
                            "-c", "runtime/core/recomp_runtime.c", "-o", "dispatch.o"], cwd=out, check=True)
            subprocess.run([*cc, "-Wl,--gc-sections", "-I", ROOT / "runtime/linux", "code_000.c",
                            "dispatch.o", ROOT / "runtime/linux/guest_memory.c", ROOT / "tests/linux/aot_host.c",
                            "-o", exe], cwd=out, check=True)
            subprocess.run([exe], check=True, timeout=10)
            for mode, diagnostic in (("dispatch", "Unresolved indirect jump/call to 0x500000"),
                                     ("import", "fixtureMissing")):
                result = subprocess.run([exe, mode], capture_output=True, text=True, timeout=10)
                assert result.returncode == -signal.SIGABRT, (mode, result.returncode, result.stderr)
                assert diagnostic in result.stderr and "0x401012" in result.stderr, result.stderr
                print(f"PASS {opt} {mode} rejected with guest return address")


if __name__ == "__main__":
    main()
