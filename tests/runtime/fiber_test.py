#!/usr/bin/env python3
"""Compile and run synthetic callbacks against the actual project fiber service.

macOS arm64 runs every case natively. With a booted iOS simulator the same
fixture is compiled for the simulator and run through `xcrun simctl spawn`.
The iphoneos build is a compile and link check only: it cannot run here.
"""
from pathlib import Path
import argparse
import json
import os
import re
import shutil
import signal
import subprocess

# case -> expected diagnostic of a deliberate abort (None: the case must pass)
CASES = {"success": None, "invalid": None, "attach": None, "attach-switch": None, "active-finalize": None,
         "host": None,
         "contextless": "contextless fiber execution unsupported",
         "returning": "fiber entry returned", "missing": "Unresolved indirect jump/call",
         "overflow": "guest fiber stack overflow", "migration": "cross-thread fiber migration unsupported"}
IOS_TARGET = "arm64-apple-ios26.0"


def run_cases(label, command, cases, abort_codes):
    for case, diagnostic in cases.items():
        result = subprocess.run(command + [case], capture_output=True, text=True, timeout=60)
        if diagnostic:
            assert result.returncode in abort_codes, (label, case, result.returncode, result.stderr)
            assert diagnostic in result.stderr, (label, case, result.stderr)
        else:
            assert result.returncode == 0 and "PASS" in result.stdout, (label, case, result.returncode, result.stderr)
        assert "runtime error:" not in result.stderr, (label, case, result.stderr)
        print(f"PASS {label} {case}: exit={result.returncode}")


def booted_simulator():
    listing = subprocess.run(["xcrun", "simctl", "list", "devices", "booted", "--json"],
                             capture_output=True, text=True)
    if listing.returncode:
        return None
    for devices in json.loads(listing.stdout).get("devices", {}).values():
        for device in devices:
            if device.get("state") == "Booted":
                return device["udid"]
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sync", action="store_true", help="mirror the two owned runtime sources into the local translator")
    parser.add_argument("--simulator", default="auto",
                        help="simulator UDID, 'auto' (first booted simulator, skip when none) or 'none'")
    parser.add_argument("--skip-go", action="store_true", help="skip the emitter binding test and go vet")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    output = root / "local/p3d/boot/fiber-fixture"
    output.mkdir(parents=True, exist_ok=True)
    module = root / "runtime/modules/libSceFiber"
    core = root / "local/ps4recomp-full/pkg/runtime/core"
    mirror = core.parent / "modules/libSceFiber"
    fixture = root / "tests/runtime/fiber_fixture.c"
    if args.sync:
        mirror.mkdir(exist_ok=True)
        for name in ("ps4_fiber.c", "ps4_fiber.h"):
            shutil.copy2(module / name, mirror / name)
    for name in ("ps4_fiber.c", "ps4_fiber.h"):
        assert (mirror / name).read_bytes() == (module / name).read_bytes(), "fiber runtime mirror differs"
    # The NID bindings live in the local translator (tracked as part of
    # runtime/boot/p3d-boot.patch); the tracked Go test is shown to it by overlay.
    if not args.skip_go:
        overlay = output / "fiber_go_overlay.json"
        overlay.write_text(json.dumps({"Replace": {
            str(root / "local/ps4recomp-full/pkg/emitter/fiber_bindings_test.go"):
            str(root / "tests/runtime/fiber_bindings_test.go")}}))
        environment = dict(os.environ, GOTOOLCHAIN="local", GOPROXY="off", GOSUMDB="off")
        for command in (["go", "test", "-overlay", str(overlay), "./pkg/emitter", "-run", "^TestFiberBindings$", "-count=1"],
                        ["go", "vet", "-overlay", str(overlay), "./pkg/emitter"]):
            subprocess.run(command, cwd=root / "local/ps4recomp-full", env=environment, check=True)
    common = ["-std=c11", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-deprecated-declarations", "-pthread",
              "-I", str(module), "-I", str(core)]
    sources = [str(module / "ps4_fiber.c"), str(fixture)]
    aborts = (-signal.SIGABRT,)

    # 1. macOS, the production host switch, with UBSan.
    for optimization in ("-O0", "-O2"):
        binary = output / ("fiber_fixture" + optimization)
        subprocess.run(["clang", optimization, "-fsanitize=undefined", *common, *sources, "-o", str(binary)], check=True)
        run_cases("macos " + optimization, [str(binary)], CASES, aborts)
    listing = subprocess.run(["nm", str(output / "fiber_fixture-O2")], capture_output=True, text=True, check=True).stdout
    assert "ps4_fiber_host_switch" in listing, "the AArch64 host switch is not in the macOS fixture"
    assert not re.search(r"\b_(getcontext|makecontext|swapcontext)\b", listing), "ucontext is still referenced"

    # 2. Negative path: a switch that drops two register restores must fail the host case.
    text = (module / "ps4_fiber.c").read_text()
    for line in ('    "    ldp x27, x28, [x1, #64]\\n"\n', '    "    ldp d14, d15, [x1, #160]\\n"\n'):
        assert text.count(line) == 1, line
        text = text.replace(line, "")
    broken_source = output / "broken_fiber.c"
    broken_source.write_text(text)
    broken = output / "fiber_fixture_broken"
    subprocess.run(["clang", "-O2", *common, str(broken_source), str(fixture), "-o", str(broken)], check=True)
    result = subprocess.run([str(broken), "host"], capture_output=True, text=True, timeout=60)
    assert result.returncode != 0 and "fixture_callee_saved" in result.stderr, (result.returncode, result.stderr)
    print(f"PASS negative: host case rejects a switch without x27/x28/d14/d15 restore (exit={result.returncode})")

    # 3. macOS, the ucontext fallback kept for other hosts.
    probe = output / "fiber_ucontext_probe"
    subprocess.run(["clang", "-O2", "-Wno-deprecated-declarations",
                    str(root / "tests/runtime/fiber_ucontext_probe.c"), "-o", str(probe)], check=True)
    subprocess.run([str(probe)], check=True, timeout=10)
    fallback = output / "fiber_fixture_ucontext"
    subprocess.run(["clang", "-O2", "-DPS4_FIBER_UCONTEXT", *common, *sources, "-o", str(fallback)], check=True)
    run_cases("macos ucontext-fallback", [str(fallback)],
              {case: CASES[case] for case in ("success", "host", "returning")}, aborts)

    # 4. iphoneos: compile and link only (the device runs it inside the app).
    device = output / "fiber_fixture_iphoneos"
    subprocess.run(["xcrun", "--sdk", "iphoneos", "clang", "-target", IOS_TARGET, "-O2", *common, *sources,
                    "-o", str(device)], check=True)
    listing = subprocess.run(["nm", str(device)], capture_output=True, text=True, check=True).stdout
    assert "ps4_fiber_host_switch" in listing
    assert not re.search(r"\b_(getcontext|makecontext|swapcontext)\b", listing), "iphoneos build references ucontext"
    print("PASS iphoneos: fixture compiles and links without ucontext (not executed)")

    # 5. iOS simulator: the same fixture executed as iOS-simulator code.
    simulator = None if args.simulator == "none" else booted_simulator() if args.simulator == "auto" else args.simulator
    if not simulator:
        print("SKIP ios-simulator: no booted simulator" if args.simulator == "auto" else "SKIP ios-simulator: disabled")
        return
    for optimization in ("-O0", "-O2"):
        binary = output / ("fiber_fixture_iossim" + optimization)
        subprocess.run(["xcrun", "--sdk", "iphonesimulator", "clang", "-target", IOS_TARGET + "-simulator",
                        optimization, *common, *sources, "-o", str(binary)], check=True)
        run_cases(f"ios-simulator {optimization}", ["xcrun", "simctl", "spawn", simulator, str(binary)], CASES,
                  (-signal.SIGABRT, 128 + signal.SIGABRT))


if __name__ == "__main__":
    main()
