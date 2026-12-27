#!/usr/bin/env python3
"""Build a CPU-only Linux x86-64 executable without running it.

  python3 tools/linux_build.py --smoke --output build/linux/smoke
  python3 tools/linux_build.py --game /path/to/CUSA12636 --output generated/p3d/linux
  python3 tools/linux_build.py --game /path/to/CUSA12380 --output generated/p5d/linux
  python3 tools/linux_build.py --game /path/to/CUSA12636 --check

Use a fresh output directory and an explicit local Go toolchain. Requires the pinned
PS4Recomp checkout (tests/linux/runtime_test.py --fetch). The game path is experimental.
It checks the version and profile instructions, then links the SDL3 window, shadPS4 GPU
library, audio, input and dialogs (tools/linux_runtime.py). Unavailable services stop
execution with a diagnostic if reached. See docs/dev/linux-port.md for the dependencies.

The output may also be a new folder under the player data root ($XDG_DATA_HOME/PS4Recomp, else
~/.local/share/PS4Recomp), where apps/linux-launcher builds. Lines starting with "==> stage" name
the current step for the launcher. --check only validates the game folder and prints one JSON line.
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
import tempfile

import bootstrap
import linux_runtime
from full_boot_build import intake, prepare_game, prepare_other_game, prepare_persona4
from linux_preflight import c_compiler

ROOT = Path(__file__).resolve().parents[1]
# Inside the Linux AppImage (decision 0012) the tools sit next to a prebuilt kit: translator, Ninja,
# libraries and headers (tools/package_linux_app.py). A checkout has none and builds them.
KIT = ROOT / "kit"


def data_root():
    """The player data root of the Linux game (runtime/boot/p3d-boot.patch, docs/dev/linux-port.md)."""
    xdg = os.environ.get("XDG_DATA_HOME", "")
    return Path(xdg if xdg.startswith("/") else Path.home() / ".local/share") / "PS4Recomp"


def stage(name, message):
    print(f"==> stage {name}: {message}", flush=True)


def check_game(game):
    """One JSON line describing a usable game folder; ValueError otherwise. Writes only a temporary file."""
    with tempfile.TemporaryDirectory() as temporary:
        _, record = prepare_game(game, Path(temporary))
    sfo = intake.parse_sfo((game / "sce_sys/param.sfo").read_bytes())
    print(json.dumps({"title": sfo.get("TITLE", ""), "game": record["game"], "title_id": record["title_id"],
                      "app_ver": record["app_ver"], "elf_sha256": record["elf_sha256"]}), flush=True)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def apply_overlay(work, *filters):
    # Treat the export as a standalone tree, even when nested in a checkout.
    # The launcher places it under XDG_DATA_HOME, outside the project.
    subprocess.run(["git", "apply", "--no-index", "--whitespace=nowarn", *filters, bootstrap.OVERLAY],
                   cwd=work, env=dict(os.environ, GIT_CEILING_DIRECTORIES=str(work.parent)), check=True)


def kit_record():
    path = KIT / "kit.json"
    return json.loads(path.read_text()) if path.is_file() else None


def build_translator(work):
    kit = kit_record()
    if kit:
        shutil.copy2(KIT / "translator/ps4-recomp", work / "ps4-recomp")
        shutil.copytree(KIT / "translator/pkg", work / "pkg")
        print(f"kit {kit['source']}: PS4Recomp {kit['translator']['translator']}, overlay SHA256 "
              f"{kit['translator']['overlay_sha256']}", flush=True)
        return {**kit["translator"], "kit": kit["source"]}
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
    apply_overlay(work)
    env = dict(os.environ, GOTOOLCHAIN="local", GOWORK="off", GOPROXY="off", GOSUMDB="off")
    version = subprocess.check_output(["go", "version"], env=env, cwd=work, text=True).strip()
    print(f"{version}, PS4Recomp {pin}, overlay SHA256 {digest(bootstrap.OVERLAY)}", flush=True)
    shutil.copyfile(ROOT / "tests/runtime/jump_bounds_test.go", work / "pkg/disasm/boot_bounds_test.go")
    for args in (["vet", "-mod=vendor", "./pkg/disasm", "./pkg/lifter", "./pkg/cli", "./pkg/emitter", "./pkg/graft"],
                 ["test", "-mod=vendor", "./pkg/cli", "./pkg/emitter", "./pkg/graft"],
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


def other_display(folder, destination, hooks):
    """What the launcher passes as --other-game may be a version without a profile: its songs play with this
    game's display then, and the build goes on."""
    try:
        return prepare_other_game(folder, destination, hooks)
    except (OSError, ValueError) as error:
        print(f"The other game's own display is left out: {error}", flush=True)
        return []


def build_cpu(work, compiler, guest, profile=None, game=None, opt="2", jobs=4, other=()):
    out = work / "translated"
    command = ["./ps4-recomp", "-compile=false", "-linux-cpu", str(ROOT / "runtime/linux"),
               "-opt", opt, "-out", str(out), "-elf", str(guest)]
    if profile:
        # A game build links the host side of every hook; other builds only verify the sites.
        command.extend(["-hooks" if game else "-check-hooks", str(profile)])
    if game:
        command.extend(["-app-dir", str(game), *other])
    stage("translate", "Translating the game code")
    print(shlex.join(command), flush=True)
    subprocess.run(command, cwd=work, check=True)
    if game:
        # Add the window, GPU, audio, input and remaining game services.
        graph = (out / "build.ninja").read_text()
        (out / "base.ninja").write_text(graph)
        stage("configure", "Configuring the graphics, audio and input services")
        linux_runtime.configure(out, graph)
    # Preserve CC arguments and quoting when Ninja invokes the compiler via sh.
    wrapper = out / "cc-linux"
    wrapper.write_text('#!/bin/sh\nexec ' + shlex.join(compiler) + ' "$@"\n')
    wrapper.chmod(0o700)
    stage("compile", "Compiling and linking")
    subprocess.run(["ninja", "-C", out, "-j", str(jobs)], env=dict(os.environ, CC="./cc-linux"), check=True)
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--game", type=Path)
    source.add_argument("--smoke", action="store_true")
    parser.add_argument("--other-game", type=Path, help="folder of the other game, for the display of its songs and events")
    parser.add_argument("--persona4", type=Path, help="folder of Persona 4: Dancing All Night, for its songs (P3D only)")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--check", action="store_true", help="only validate the --game folder")
    parser.add_argument("--opt", choices=("0", "1", "2", "3", "s"), default="2")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if sys.platform != "linux" or os.uname().machine != "x86_64" or args.jobs < 1:
        parser.error("requires Linux x86-64 and a positive job count")
    if args.check:
        if not args.game:
            parser.error("--check needs --game")
        try:
            check_game(args.game.resolve())
        except (OSError, ValueError) as error:
            parser.exit(1, f"{error}\n")
        return
    if not args.output:
        parser.error("--output is required")
    if kit_record():
        os.environ["PATH"] = f"{KIT / 'bin'}:{os.environ.get('PATH', '/usr/bin:/bin')}"
    compiler, detail = c_compiler()
    if not compiler:
        parser.error(detail)
    work = args.output.resolve()
    if not any(root in work.parents for root in (ROOT / "build", ROOT / "generated", data_root().resolve())):
        parser.error(f"choose a new output directory under build/, generated/ or {data_root()}")
    game = args.game.resolve() if args.game else None
    if game and game in work.parents:
        parser.error("keep the output outside the game folder")
    try:
        work.mkdir(parents=True, exist_ok=False)
        profile, other = None, []
        if game:
            stage("prepare", "Preparing the executable")
            guest, prepared = prepare_game(game, work / "input")
            profile = Path(prepared["hooks"])
            if args.other_game:
                other = other_display(args.other_game.resolve(), work / "input/other", profile)
            if args.persona4:
                other = [*other, *prepare_persona4(args.persona4.resolve(), work / "input/persona4", profile)]
        else:
            guest = assemble(work, compiler, "start_guest")
        stage("translator", "Building the translator")
        record = build_translator(work)
        record.update(elf_sha256=digest(guest), profile_sha256=digest(profile) if profile else None,
                      compiler=compiler, opt=args.opt, target="linux-amd64-cpu")
        (work / "build.json").write_text(json.dumps(record, indent=2) + "\n")
        out = build_cpu(work, compiler, guest, profile, game, args.opt, args.jobs, other)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Linux CPU build failed: {error}\n")
    print(f"Built {out / 'ps4_app'}")
    if args.smoke:
        print(f"Run the synthetic guest with (cd {shlex.quote(str(out))} && ./ps4_app ok)")


if __name__ == "__main__":
    main()
