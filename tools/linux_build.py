#!/usr/bin/env python3
"""Build a CPU-only Linux x86-64 executable without running it.

  python3 tools/linux_build.py --smoke --output build/linux/smoke
  python3 tools/linux_build.py --game /path/to/CUSA12636 --output generated/p3d/linux

Use a fresh output directory and an explicit local Go toolchain. Requires the pinned
PS4Recomp checkout (tests/linux/runtime_test.py --fetch). The game path is experimental.
It checks the version and profile instructions, then links the SDL3 window, shadPS4 GPU
library, audio, input and dialogs (tools/linux_runtime.py). Unavailable services stop
execution with a diagnostic if reached. See docs/dev/linux-port.md for the dependencies.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tarfile

import bootstrap
import linux_runtime
from full_boot_build import DEFAULT_HOOKS, prepare_game
from linux_preflight import c_compiler

ROOT = Path(__file__).resolve().parents[1]


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def build_translator(work):
    name, _, pin = bootstrap.PS4RECOMP
    repo = bootstrap.REFS / name
    if not (repo / ".git").exists():
        raise ValueError("Fetch the pinned translator with python3 tests/linux/runtime_test.py --fetch")
    # Export committed inputs so local reference edits cannot affect translation.
    archive = work / "source.tar"
    subprocess.run(["git", "-C", repo, "archive", "-o", archive, pin,
                    "go.mod", "go.sum", "vendor", "cmd", "pkg"], check=True)
    with tarfile.open(archive) as source:
        source.extractall(work, filter="data")
    archive.unlink()
    subprocess.run(["git", "apply", "--whitespace=nowarn", "--directory=" + str(work.relative_to(ROOT)),
                    bootstrap.OVERLAY], cwd=ROOT, check=True)
    env = dict(os.environ, GOTOOLCHAIN="local", GOWORK="off", GOPROXY="off", GOSUMDB="off")
    version = subprocess.check_output(["go", "version"], env=env, cwd=work, text=True).strip()
    print(f"{version}, PS4Recomp {pin}, overlay SHA256 {digest(bootstrap.OVERLAY)}", flush=True)
    shutil.copyfile(ROOT / "tests/runtime/jump_bounds_test.go", work / "pkg/disasm/boot_bounds_test.go")
    for args in (["vet", "-mod=vendor", "./pkg/disasm", "./pkg/lifter", "./pkg/cli", "./pkg/emitter"],
                 ["test", "-mod=vendor", "./pkg/cli", "./pkg/emitter"],
                 ["test", "-mod=vendor", "./pkg/disasm", "-run",
                  "Test(CopiedIndexBeforeGuard|ChangedSourceDoesNotBound|PartialByteCopy|CopiedTableBaseBeforeLoad)"],
                 ["build", "-mod=vendor", "-o", "ps4-recomp", "./cmd/ps4-recomp"]):
        subprocess.run(["go", *args], cwd=work, env=env, check=True)
    return {"go": version, "translator": pin, "overlay_sha256": digest(bootstrap.OVERLAY)}


def assemble(work, compiler, fixture):
    guest = work / (fixture + ".elf")
    subprocess.run([*compiler, "-nostdlib", "-static", "-Wl,--build-id=none", "-Wl,-Ttext=0x401000",
                    ROOT / "tests/linux" / (fixture + ".S"), "-o", guest], check=True)
    return guest


def build_cpu(work, compiler, guest, profile=None, game=None, opt="2", jobs=4):
    out = work / "translated"
    command = ["./ps4-recomp", "-compile=false", "-linux-cpu", str(ROOT / "runtime/linux"),
               "-opt", opt, "-out", str(out), "-elf", str(guest)]
    if profile:
        command.extend(["-check-hooks", str(profile)])
    if game:
        command.extend(["-app-dir", str(game)])
    print(shlex.join(command), flush=True)
    subprocess.run(command, cwd=work, check=True)
    if game:
        # Add the window, GPU, audio, input and remaining game services.
        graph = (out / "build.ninja").read_text()
        (out / "base.ninja").write_text(graph)
        linux_runtime.configure(out, graph)
    # Preserve CC arguments and quoting when Ninja invokes the compiler via sh.
    wrapper = out / "cc-linux"
    wrapper.write_text('#!/bin/sh\nexec ' + shlex.join(compiler) + ' "$@"\n')
    wrapper.chmod(0o700)
    subprocess.run(["ninja", "-C", out, "-j", str(jobs)], env=dict(os.environ, CC="./cc-linux"), check=True)
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--game", type=Path)
    source.add_argument("--smoke", action="store_true")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--opt", choices=("0", "1", "2", "3", "s"), default="2")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if sys.platform != "linux" or os.uname().machine != "x86_64" or args.jobs < 1:
        parser.error("requires Linux x86-64 and a positive job count")
    compiler, detail = c_compiler()
    if not compiler:
        parser.error(detail)
    work = args.output.resolve()
    if not any(root in work.parents for root in (ROOT / "build", ROOT / "generated")):
        parser.error("choose a new output directory under build/ or generated/")
    game = args.game.resolve() if args.game else None
    if game and game in work.parents:
        parser.error("keep the output outside the game folder")
    try:
        work.mkdir(parents=True, exist_ok=False)
        profile = DEFAULT_HOOKS if game else None
        if game:
            guest, _ = prepare_game(game, work / "input", profile)
        else:
            guest = assemble(work, compiler, "start_guest")
        record = build_translator(work)
        record.update(elf_sha256=digest(guest), profile_sha256=digest(profile) if profile else None,
                      compiler=compiler, opt=args.opt, target="linux-amd64-cpu")
        (work / "build.json").write_text(json.dumps(record, indent=2) + "\n")
        out = build_cpu(work, compiler, guest, profile, game, args.opt, args.jobs)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Linux CPU build failed: {error}\n")
    print(f"Built {out / 'ps4_app'}")
    if args.smoke:
        print(f"Run the synthetic guest with (cd {shlex.quote(str(out))} && ./ps4_app ok)")


if __name__ == "__main__":
    main()
