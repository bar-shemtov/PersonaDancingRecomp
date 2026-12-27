"""Build the patched full translator and a fresh macOS boot attempt offline.

The input is your own decrypted, extracted game folder (the one with eboot.bin and
sce_sys/param.sfo): pass it with --game, and the prepared executable is written into the build
output first. Without --game the intake layout of tools/ps4_intake.py is used
(local/p3d/intake-1/elf-v4/eboot.elf and local/p3d/intake-1/extracted/CUSA12636).
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import game_profiles
import ps4_intake as intake

ROOT = Path(__file__).resolve().parents[1]


def execute(command: list[str], cwd: Path, log: Path, environment: dict) -> None:
    print("Running:", " ".join(command), flush=True)
    with log.open("w") as stream:
        subprocess.run(command, cwd=cwd, env=environment, stdout=stream,
                       stderr=subprocess.STDOUT, check=True)


def runtime_cflags(text: str, opt: str, runtime_opt: str) -> str:
    """Gives every runtime/ compile its own cflags with -O<runtime_opt>; generated code keeps -O<opt>."""
    lines = text.splitlines()
    cflags = next(line for line in lines if line.startswith("cflags = "))
    if f" -O{opt} " not in cflags:
        raise ValueError("build.ninja cflags do not carry the expected -O flag")
    override = "  " + cflags.replace(f" -O{opt} ", f" -O{runtime_opt} ", 1)
    out = []
    for line in lines:
        out.append(line)
        if line.startswith("build runtime/") and ": compile_" in line:
            out.append(override)
    return "\n".join(out) + "\n"


SOURCE = ROOT / "local/ps4recomp-full"
TRANSLATOR = ROOT / "build/ps4-recomp-boot"
ELF = ROOT / "local/p3d/intake-1/elf-v4/eboot.elf"
APP_DIR = ROOT / "local/p3d/intake-1/extracted/CUSA12636"
# The default layout above is P3D's; a --game folder picks its profile from param.sfo (game_profiles).
DEFAULT_HOOKS = game_profiles.for_key("p3d").hooks
PROVENANCE_PATHS = ("pkg/disasm/jumptable.go", "pkg/lifter/alu.go", "pkg/emitter/hooks.go",
                    "pkg/runtime/modules/libSceVideoOut/ps4_render_size.c",
                    "pkg/runtime/core/recomp_runtime.c", "pkg/runtime/core/recomp_context.h",
                    "pkg/runtime/modules/libSceGnmDriver/ps4_gnmdriver.c",
                    "pkg/runtime/modules/libSceGnmDriver/ps4_gnm_metal.mm",
                    "pkg/runtime/modules/libSceGnmDriver/ps4_gpu_shadps4.c")


def go_environment() -> dict:
    return dict(os.environ, GOTOOLCHAIN="local", GOPROXY="off", GOSUMDB="off", GOWORK="off")


def prepare_game(game: Path, destination: Path, hooks: Path | None = None,
                 profile: game_profiles.GameProfile | None = None) -> tuple[Path, dict]:
    """The prepared executable of an extracted, decrypted game folder, written to destination.

    The same reconstruction as `ps4_intake.py prepare` and the app's `recomp-builder prepare-elf`
    (a Go port of ps4_intake.plaintext_image, checked by tests/runtime/recomp_builder_test.py):
    an ELF is kept, a SELF with plaintext segments is rebuilt as an ELF, an encrypted or compressed
    segment is refused. Only eboot.bin is prepared; the translator reads the game's modules from the
    folder itself. The title in param.sfo selects the game profile (tools/game_profiles.py); hooks
    defaults to that profile's file. The result must be the executable the hooks file is pinned to. With
    profile the folder must be that game."""
    game = game.resolve()
    for name in ("eboot.bin", "sce_sys/param.sfo"):
        if not (game / name).is_file():
            raise ValueError(f"{game} is not an extracted game folder: {name} is missing "
                             "(choose the folder that contains eboot.bin and sce_sys)")
    sfo = intake.parse_sfo((game / "sce_sys/param.sfo").read_bytes())
    if profile and sfo.get("TITLE_ID") != profile.title_id:
        raise ValueError(f"{game} is {sfo.get('TITLE_ID')!r}, not {profile.title_id} ({profile.name})")
    profile = profile or game_profiles.for_title(sfo.get("TITLE_ID"))
    pinned = json.loads(hooks.read_text()).get("executable_sha256") if hooks else profile.executable_sha256()
    hooks = hooks or profile.hooks
    eboot = game / "eboot.bin"
    if eboot.stat().st_size > intake.MAX_ELF:
        raise ValueError(f"{eboot} exceeds the input budget")
    try:
        image, _ = intake.plaintext_image(eboot.read_bytes())
    except intake.FormatError as error:
        raise ValueError(f"{eboot} is encrypted or not a supported PS4 executable ({error}); "
                         "decrypted game files are required") from error
    # Dump tools differ in whether they name the section table, which no loaded code or data depends on.
    image = bytes(image[:40]) + bytes(8) + bytes(image[48:58]) + bytes(6) + bytes(image[64:])
    digest = hashlib.sha256(image).hexdigest()
    if pinned and digest != pinned:
        raise ValueError(f"the prepared executable ({digest[:16]}..., APP_VER {sfo.get('APP_VER')!r}) is not "
                         f"the one {hooks.name} supports ({pinned[:16]}...): only {profile.name} 01.00 is supported")
    destination.mkdir(parents=True, exist_ok=True)
    elf = destination / "eboot.elf"
    elf.write_bytes(image)
    record = {"game_folder": str(game), "game": profile.key, "hooks": str(hooks),
              "title_id": sfo.get("TITLE_ID"), "app_ver": sfo.get("APP_VER"),
              "eboot_sha256": intake.sha256(eboot), "elf": str(elf), "elf_sha256": digest,
              "method": "ps4_intake.plaintext_image (same as recomp-builder prepare-elf)"}
    (destination / "preparation.json").write_text(json.dumps(record, indent=2) + "\n")
    print(f"Prepared {eboot} -> {elf} (sha256 {digest[:16]}...)", flush=True)
    return elf, record


def prepare_other_game(folder: Path, destination: Path, hooks: Path) -> list[str]:
    """Translator arguments that copy the other game's own functions into this one (pkg/graft): its song
    display and message windows, for its songs and events. hooks is this game's hook file."""
    elf, prepared = prepare_game(folder, destination)
    this = next(p for p in game_profiles.PROFILES
                if p.executable_sha256() == json.loads(hooks.read_text())["executable_sha256"])
    if prepared["game"] == this.key:
        raise ValueError(f"{folder} is {this.name} too: --other-game takes the other game's folder")
    return ["-graft", str(game_profiles.graft(game_profiles.for_key(prepared["game"]), this)),
            "-graft-elf", str(elf), "-graft-hooks", prepared["hooks"]]


def prepare_persona4(folder: Path, destination: Path, hooks: Path) -> list[str]:
    """Translator arguments that copy Persona 4: Dancing All Night's song display and screen wipes, for its songs."""
    elf, prepared = prepare_game(folder, destination, profile=game_profiles.PERSONA4)
    this = next(p for p in game_profiles.PROFILES
                if p.executable_sha256() == json.loads(hooks.read_text())["executable_sha256"])
    profile = game_profiles.graft(game_profiles.PERSONA4, this)
    if not profile.is_file():
        raise ValueError(f"--persona4 does not support {this.name} yet")
    return ["-graft", str(profile), "-graft-elf", str(elf), "-graft-hooks", prepared["hooks"]]


def translate(output: Path, opt: str, hooks: Path, environment: dict,
              elf: Path = ELF, app_dir: Path = APP_DIR, other: list[str] | None = None) -> list[str]:
    """Tests and builds the patched translator, then generates the C sources, the runtime copy and
    build.ninja in output (no compilation). other: prepare_other_game's and prepare_persona4's results. Returns the generation command."""
    if not elf.is_file() or not app_dir.is_dir():
        raise ValueError(f"no prepared executable at {elf} or no game folder at {app_dir}: pass your "
                         "extracted game folder with --game (docs/dev/building.md)")
    shutil.copy2(ROOT / "tests/runtime/jump_bounds_test.go",
                 SOURCE / "pkg/disasm/boot_bounds_test.go")
    execute(["go", "test", "-mod=vendor", "./pkg/disasm", "-run",
             "Test(CopiedIndexBeforeGuard|ChangedSourceDoesNotBound|PartialByteCopy|CopiedTableBaseBeforeLoad)", "-count=1"],
            SOURCE, output / "go-tests.log", environment)
    execute(["go", "test", "-mod=vendor", "./pkg/graft", "-count=1"], SOURCE, output / "go-graft-tests.log", environment)
    execute(["go", "vet", "-mod=vendor", "./pkg/disasm", "./pkg/lifter", "./pkg/graft", "./pkg/cli"],
            SOURCE, output / "go-vet.log", environment)
    execute(["go", "build", "-mod=vendor", "-o", str(TRANSLATOR), "./cmd/ps4-recomp"],
            SOURCE, output / "translator-build.log", environment)
    command = [str(TRANSLATOR), "-elf", str(elf), "-out", str(output), "-app-dir", str(app_dir),
               "-compile=false", "-opt", opt, "-hooks", str(hooks.resolve()), *(other or [])]
    execute(command, SOURCE, output / "generation.log", environment)
    return command


def tune_ninja(text: str, opt: str, runtime_opt: str | None) -> str:
    """Compiler and linker settings every full build uses, on the translator's build.ninja."""
    text = text.replace("-Wno-parentheses-equality", "-Wno-parentheses-equality -fno-strict-aliasing -ffp-contract=off")
    # Keep symbols for useful LLDB backtraces; this does not change guest code.
    text = text.replace("-Wl,-x", "")
    text = text.replace("ldflags = ", "ldflags = -lc++ ", 1)
    if runtime_opt is not None:
        text = runtime_cflags(text, opt, runtime_opt)
    return text


def provenance(command: list[str], opt: str, runtime_opt: str | None, gpu_backend: str, hooks: Path) -> dict:
    return {"source_revision": "63510f6384ba362af89491900f631172483b5eea",
            "project_revision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
            "project_uncommitted_changes": bool(subprocess.check_output(
                ["git", "status", "--porcelain", "--untracked-files=no"], cwd=ROOT, text=True).strip()),
            "source_hashes": {path: hashlib.sha256((SOURCE / path).read_bytes()).hexdigest()
                              for path in PROVENANCE_PATHS},
            "generation_command": command, "optimization": opt,
            "runtime_optimization": runtime_opt or opt,
            "gpu_backend": gpu_backend,
            "translator_sha256": hashlib.sha256(TRANSLATOR.read_bytes()).hexdigest(),
            "hooks_sha256": hashlib.sha256(hooks.read_bytes()).hexdigest(),
            "runtime_policy": "unimplemented shims and unsupported graphics fail closed"}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--game", type=Path,
                        help="your extracted, decrypted game folder (eboot.bin and sce_sys/param.sfo); default: "
                             "the intake layout under local/p3d/intake-1 (tools/ps4_intake.py)")
    parser.add_argument("--other-game", type=Path,
                        help="folder of the other game: its songs and SOCIAL events then keep their own display")
    parser.add_argument("--persona4", type=Path,
                        help="extracted Persona 4: Dancing All Night folder (CUSA12112): its songs get their screen wipes")
    parser.add_argument("--opt", choices=("0", "1", "2"), default="2",
                        help="optimization of the generated game code (and of the runtime unless --runtime-opt); "
                             "default 2 (playable speed), 0 for debugging")
    parser.add_argument("--runtime-opt", choices=("0", "1", "2"),
                        help="optimization of the runtime sources (build lines under runtime/) only")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--hooks", type=Path,
                        help="executable-profile instruction hooks passed to the translator (-hooks); the "
                             "translator checks the ELF SHA-256 and every hooked instruction. Default: the "
                             "profile of the game folder's title (tools/game_profiles.py)")
    parser.add_argument("--gpu-backend", choices=("metal-compute", "shadps4"), default="shadps4",
                        help="GPU consumer: shadPS4's video core (default, decision 0004; needs "
                             "`tools/build_ps4gpu.py build` first), or the decision-0003 Metal compute path")
    args = parser.parse_args()
    try:
        output = args.output.resolve()
        if not output.is_relative_to(ROOT / "generated") or output.exists():
            raise ValueError("Choose a fresh generated/ build output")
        if args.gpu_backend == "shadps4" and not (ROOT / "build/ps4gpu/stage/ps4gpu-build.json").exists():
            raise ValueError("the shadps4 backend needs `python3 tools/build_ps4gpu.py build` first "
                             "(or pass --gpu-backend metal-compute)")
        environment = go_environment()
        output.mkdir(parents=True)
        elf, app_dir, prepared, hooks = ELF, APP_DIR, None, args.hooks or DEFAULT_HOOKS
        if args.game:
            app_dir = args.game.resolve()
            elf, prepared = prepare_game(app_dir, output / "input", args.hooks)
            hooks = Path(prepared["hooks"])
        other = prepare_other_game(args.other_game, output / "input/other", hooks) if args.other_game else None
        if args.persona4:
            other = [*(other or []), *prepare_persona4(args.persona4, output / "input/persona4", hooks)]
        command = translate(output, args.opt, hooks, environment, elf, app_dir, other)
        ninja = output / "build.ninja"
        ninja.write_text(tune_ninja(ninja.read_text(), args.opt, args.runtime_opt))
        if args.gpu_backend == "shadps4":
            execute([sys.executable, str(ROOT / "tools/build_ps4gpu.py"), "wire", str(output)],
                    ROOT, output / "gpu-backend-wire.log", environment)
        manifest = provenance(command, args.opt, args.runtime_opt, args.gpu_backend, hooks)
        manifest["app_dir"] = str(app_dir)
        if prepared:
            manifest["prepared_input"] = prepared
        (output / "build-provenance.json").write_text(json.dumps(manifest, indent=2) + "\n")
        execute(["ninja", "-C", str(output), "-j", str(args.jobs), "ps4_app"],
                ROOT, output / "native-build.log", environment)
        print(f"Full native build: {output / 'ps4_app'}")
        return 0
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print(f"Full build failed: {error}; inspect saved logs", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
