#!/usr/bin/env python3
"""Prepare a fresh checkout for building: fetch every pinned third-party source and verify the toolchain.

Nothing game-derived is fetched or created, and no tool for dumping, extracting or decrypting
game packages is fetched: you supply your own already extracted, decrypted game folder. The only
network operations are `git fetch --depth 1 <url> <commit>` (plus `git checkout --detach`) and,
with --references, `curl` of two reference documents whose SHA-256 is verified. Downloaded code is never executed, built, or patched here;
the existing build tools do that (tools/build_ps4gpu.py applies the shadPS4 patch,
tools/full_boot_build.py builds the translator). Git hooks are disabled for the fetch and no Go
toolchain is ever downloaded.

  python3 tools/bootstrap.py --check        verify only: revisions, toolchains, game inputs (exit 1 if
                                            a required item is missing). Fetches nothing.
  python3 tools/bootstrap.py --dry-run      print what a run would fetch, fetch nothing
  python3 tools/bootstrap.py                fetch the missing pinned sources, create local/ps4recomp-full
                                            (the patched translator checkout) when it is missing, then verify
  python3 tools/bootstrap.py --translator   the same; kept for older instructions
  python3 tools/bootstrap.py --ios          also check the iOS toolchain
  python3 tools/bootstrap.py --references   also handle the reference-only material
  python3 tools/bootstrap.py --sources-only fetch and verify the sources and local/ps4recomp-full only; skip
                                            the toolchain and game checks (CI jobs that run no GPU build)

Source groups (all under ignored paths, see README.md):
  build       references/<name>: needed by tools/build_ps4gpu.py and tools/full_boot_build.py, and
              references/bcdec (adapted code; its license ships in the packaged app)
  reference   references/<name>: read-only research material, not needed to build

A checkout at a different revision is reported, never moved. Pins for the GPU stack come from
tools/build_ps4gpu.py (single source of truth); the others are recorded below.
"""
import argparse
import hashlib
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_ps4gpu as gpu  # noqa: E402  (pins only; nothing runs at import)

ROOT = gpu.ROOT
REFS = ROOT / "references"
TRANSLATOR_DIR = ROOT / "local/ps4recomp-full"
OVERLAY = ROOT / "runtime/boot/p3d-boot.patch"
MIN_SDK = (26, 0)  # Metal 4 (KosmicKrisp): macOS 26 and iOS 26 SDKs
MIN_IOS_SDK = (27, 1)  # iOS builds: the same floor as ios_build.MIN_SDK
MIN_PYTHON = (3, 11)
MIN_CMAKE = (3, 24)  # runtime/gpu/CMakeLists.txt

PS4RECOMP = ("PS4Recomp", "https://github.com/wie-project/PS4Recomp", "63510f6384ba362af89491900f631172483b5eea")
# PS4Recomp's own submodules (its .gitmodules at the pin). ffmpeg-core is not used by the P3D build.
PS4RECOMP_3RDPARTY = (
    ("libatrac9", "https://github.com/shadps4-emu/ext-LibAtrac9", "946e05a9212976626a9f5e52f29c0a7202871f29"),
    ("minimp3", "https://github.com/lieff/minimp3", "ea99364f61c14656440e8d77e9c233ccf3124633"),
    ("spirv-cross", "https://github.com/khronosgroup/spirv-cross", "aa217aeb6c9f0ace7a0ab233b28807edf45eb165"),
)
# Sources whose code is adapted into the runtime: their license text ships in the packaged app
# (tools/package_macos_app.py LICENSE_FILES), so they are fetched with the build sources.
ADAPTED_SOURCES = (
    ("bcdec", "https://github.com/iOrange/bcdec.git", "80859ed3b7afb1c527a2a99d70c61457bea72d0c"),
)
# Reference-only checkouts (docs/dev/reference-assessment.md, THIRD_PARTY_NOTICES.md sections 3 and 6).
REFERENCE_ONLY = (
    ("GPCS4", "https://github.com/Inori/GPCS4", "88480de36f983c66f7dd2c5951fead1a740d47a5"),
    ("Kyty", "https://github.com/InoriRus/Kyty", "4733b7e1c91b10554a52007903d74dc76c39a230"),
    ("fpPS4", "https://github.com/red-prig/fpPS4", "04cefd43e6fddd1ab033e7980cd356d14c964905"),
    ("OpenOrbis-PS4-Toolchain", "https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain",
     "0a1aaf9dd4a92695538bdeb09fb056d06dd11725"),
    ("ZeldaWWHDRecomp", "https://github.com/ZeldaWWHDRecomp/ZeldaWWHDRecomp.git",
     "5bd090b223ea105e575dea5639c629f1998f04f2"),
    ("bloodborne_pc", "https://github.com/Supermedo/bloodborne_pc", "e0761196535bac06e5d5beb1c43da5124a06dd4c"),
    ("Mod-Compendium", "https://github.com/tge-was-taken/Mod-Compendium.git",
     "6b0dc2e04c187b3537bf7db9962d5d6f9f1dd584"),
    ("mesa-amd", "https://gitlab.freedesktop.org/mesa/mesa.git", "5c80eda3f1c0ac7cb80b0597473ae83da4b97c08"),
)
REFERENCE_FILES = (
    ("references/amd-isa-docs/southern-islands-isa.pdf",
     "https://www.x.org/docs/AMD/old/AMD_Southern_Islands_Instruction_Set_Architecture.pdf",
     "781e4e971104e50d1eb0a4bd8f375c3184a075953524ecb92147fbf8455265d8"),
) + tuple(
    (f"references/xnu-12377.121.6-excerpts/{path}",
     f"https://raw.githubusercontent.com/apple-oss-distributions/xnu/xnu-12377.121.6/{path}", digest)
    for path, digest in (
        ("bsd/kern/kern_exec.c", "ecec070f1cb5139f3681d7a95167a4bfe8f034f6fd1cc58bda5d9b447d85e045"),
        ("bsd/kern/kern_memorystatus.c", "1ff7c0bece16f400e65da81aa84e39d731fc1b6b663f39f7569513beec7a25f0"),
        ("bsd/kern/mach_loader.c", "234fe095dd92cbea6135d56781619b44ccf17fe6ffd95c9c8fa06f7bb1fd4e30"),
        ("osfmk/arm/pmap/pmap.c", "90312d444fae75ef692106aa0ce755bfcf046395fe39d0c8bda72077d2adb9f0"),
        ("osfmk/arm64/sptm/pmap/pmap.c", "6b84a52d8a387f51f9cb8db1952fc10ef89c93bb2a7daa919bf38c7d6315b8fe"),
        ("osfmk/mach/arm/vm_param.h", "26187787a868e33b75c2a5e5e289166ccf442589eac163f7d3e18954bfcf5d36"),
        ("osfmk/vm/vm_map.c", "10bcbdaec50dbedc6b8f6d8348c640d773cd506609998825202dfe7f823fa784"),
    ))

OK, WARN, MISSING, INFO = "ok", "WARN", "MISSING", "info"
results = []  # (status, group, label, detail, fix)


def note(status, group, label, detail="", fix=""):
    results.append((status, group, label, detail, fix))


def run(cmd, **kw):
    return subprocess.run([str(c) for c in cmd], capture_output=True, text=True, **kw)


def version_tuple(text):
    match = re.search(r"(\d+)\.(\d+)(?:\.(\d+))?", text or "")
    return tuple(int(part or 0) for part in match.groups()) if match else None


# ---------------------------------------------------------------------------------------------
# Git sources


def git_head(path: Path):
    """HEAD commit of a repository that lives exactly at path (not an enclosing one), else None."""
    if not (path / ".git").exists():
        return None
    out = run(["git", "-C", path, "rev-parse", "HEAD"])
    return out.stdout.strip() if out.returncode == 0 else None


def git_dirty(path: Path):
    out = run(["git", "-C", path, "status", "--porcelain", "--untracked-files=no"])
    return bool(out.stdout.strip()) if out.returncode == 0 else False


def shown(path: Path) -> str:
    return str(path.relative_to(ROOT)) if path.is_relative_to(ROOT) else str(path)


def fetch(path: Path, url: str, commit: str, dry_run: bool) -> None:
    """Depth-1 fetch of one commit into path: git init, git fetch, git checkout. No hooks, no scripts."""
    print(f"  fetch {url} @ {commit[:12]} -> {shown(path)}", flush=True)
    if dry_run:
        return
    env = dict(os.environ, GIT_TERMINAL_PROMPT="0")
    safe = ["git", "-c", "core.hooksPath=/dev/null", "-c", "core.fsmonitor=false", "-C", str(path)]
    path.mkdir(parents=True, exist_ok=True)
    if not (path / ".git").exists():
        subprocess.run(["git", "init", "-q", str(path)], check=True, env=env)
        subprocess.run([*safe, "remote", "add", "origin", url], check=True, env=env)
    subprocess.run([*safe, "fetch", "--depth", "1", "--no-recurse-submodules", "origin", commit],
                   check=True, env=env)
    subprocess.run([*safe, "checkout", "-q", "--detach", commit], check=True, env=env)
    if git_head(path) != commit:
        raise SystemExit(f"{path} is not at {commit} after the fetch")


def source(group, path: Path, url: str, commit: str, args, sparse_note=""):
    """Verify (and, unless --check, fetch) one pinned checkout; record the outcome."""
    label = shown(path)
    head = git_head(path)
    if head is None and path.exists() and any(path.iterdir()):
        note(MISSING, group, label, "exists but is not a Git checkout of its own",
             f"move it aside and rerun, or fetch {commit[:12]} from {url} yourself")
        return
    if head is None:
        if args.check:
            note(MISSING, group, label, f"not fetched (pin {commit[:12]})", "run: python3 tools/bootstrap.py")
            return
        fetch(path, url, commit, args.dry_run)
        head = commit if args.dry_run else git_head(path)
        if args.dry_run:
            note(INFO, group, label, f"would fetch {commit[:12]}")
            return
    if head == commit:
        detail = f"{commit[:12]}{sparse_note}"
        if git_dirty(path):
            note(WARN, group, label, detail + ", working tree modified", "reference checkouts must stay pristine")
        else:
            note(OK, group, label, detail)
    else:
        note(WARN, group, label, f"at {head[:12]}, pinned {commit[:12]}",
             "the build tools fetch the pin into build/ps4gpu/deps instead; leave this checkout or "
             "move it aside deliberately")


def reference_file(path_text, url, digest, args):
    path = ROOT / path_text
    label = path_text
    if path.is_file():
        actual = hashlib.sha256(path.read_bytes()).hexdigest()
        note(OK if actual == digest else WARN, "reference", label,
             "sha256 ok" if actual == digest else f"sha256 {actual[:12]} != pinned {digest[:12]}", "")
        return
    if args.check:
        note(INFO, "reference", label, "not downloaded (reference only)",
             "python3 tools/bootstrap.py --references")
        return
    print(f"  download {url} -> {label}", flush=True)
    if args.dry_run:
        note(INFO, "reference", label, "would download")
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_suffix(path.suffix + ".part")
    subprocess.run(["curl", "-fL", "--retry", "2", "-o", str(temp), url], check=True)
    if hashlib.sha256(temp.read_bytes()).hexdigest() != digest:
        temp.unlink()
        raise SystemExit(f"{url} does not have the pinned SHA-256; nothing was kept")
    temp.rename(path)
    note(OK, "reference", label, "downloaded, sha256 ok")


# ---------------------------------------------------------------------------------------------
# Translator checkout (local/ps4recomp-full)


def translator_go_directive(root: Path):
    try:
        match = re.search(r"^go\s+(\S+)", (root / "go.mod").read_text(), re.M)
        return match.group(1) if match else None
    except OSError:
        return None


def check_translator(args):
    target = args.translator_dir
    label = str(target.relative_to(ROOT)) if target.is_relative_to(ROOT) else str(target)
    if not (target / ".git").exists():
        note(MISSING, "translator", label, "the patched PS4Recomp checkout is not created",
             "python3 tools/bootstrap.py (creates it: PS4Recomp pin + runtime/boot/p3d-boot.patch)")
        return
    head = git_head(target)
    if head != PS4RECOMP[2]:
        note(WARN, "translator", label, f"at {str(head)[:12]}, pinned {PS4RECOMP[2][:12]}")
    verify = run([sys.executable, ROOT / "tools/refresh_boot_overlay.py", "--check"])
    if target != TRANSLATOR_DIR:
        note(INFO, "translator", label, "custom location: overlay check skipped (the tool reads local/ps4recomp-full)")
    elif verify.returncode == 0:
        note(OK, "translator", label, f"{PS4RECOMP[2][:12]} + runtime/boot/p3d-boot.patch reproduces pkg/")
    else:
        note(WARN, "translator", label, "pkg/ differs from pinned PS4Recomp + the tracked overlay",
             (verify.stderr or verify.stdout).strip().splitlines()[-1] if (verify.stderr or verify.stdout) else "")
    for name, _, commit in PS4RECOMP_3RDPARTY:
        directory = target / "3rdparty" / name
        if (directory / ".git").exists():
            have = git_head(directory)
            note(OK if have == commit else WARN, "translator", f"3rdparty/{name}",
                 commit[:12] if have == commit else f"at {str(have)[:12]}, pinned {commit[:12]}")
        elif directory.is_dir() and any(directory.iterdir()):
            note(INFO, "translator", f"3rdparty/{name}", "present, revision not verifiable (no .git)")
        else:
            note(MISSING, "translator", f"3rdparty/{name}", "empty",
                 "move local/ps4recomp-full aside and run python3 tools/bootstrap.py")
    needed = translator_go_directive(target)
    if needed:
        note(INFO, "translator", "go.mod directive", f"go {needed} (pinned PS4Recomp requires {pinned_go_directive()})")


def pinned_go_directive():
    out = run(["git", "-C", REFS / "PS4Recomp", "show", f"{PS4RECOMP[2]}:go.mod"])
    match = re.search(r"^go\s+(\S+)", out.stdout, re.M)
    return match.group(1) if match else None


def create_translator(args):
    """Creates the patched translator checkout when it is missing; never replaces an existing one."""
    target = args.translator_dir
    if (target / ".git").exists():
        print(f"{target} exists; not touched (--check verifies it)")
        return
    if target.exists() and any(target.iterdir()):
        raise SystemExit(f"{target} exists and is not a PS4Recomp checkout; move it aside first")
    reference = REFS / "PS4Recomp"
    if git_head(reference) != PS4RECOMP[2]:
        raise SystemExit("references/PS4Recomp must be at the pinned revision first")
    print(f"Creating {target} from references/PS4Recomp @ {PS4RECOMP[2][:12]} + {OVERLAY.relative_to(ROOT)}")
    if args.dry_run:
        for name, url, commit in PS4RECOMP_3RDPARTY:
            fetch(target / "3rdparty" / name, url, commit, True)
        return
    env = dict(os.environ, GIT_TERMINAL_PROMPT="0")
    safe = ["git", "-c", "core.hooksPath=/dev/null", "-c", "core.fsmonitor=false", "-C", str(target)]
    target.mkdir(parents=True)
    subprocess.run(["git", "init", "-q", str(target)], check=True, env=env)
    subprocess.run([*safe, "remote", "add", "origin", PS4RECOMP[1]], check=True, env=env)
    # The commit comes from the local reference checkout: no network.
    subprocess.run([*safe, "fetch", "--no-recurse-submodules", str(reference), PS4RECOMP[2]], check=True, env=env)
    subprocess.run([*safe, "checkout", "-q", "--detach", PS4RECOMP[2]], check=True, env=env)
    for name, url, commit in PS4RECOMP_3RDPARTY:
        directory = target / "3rdparty" / name
        if directory.exists() and not any(directory.iterdir()):
            directory.rmdir()
        fetch(directory, url, commit, False)
    subprocess.run(["patch", "-p1", "--forward", "-s", "-i", str(OVERLAY)], cwd=target, check=True)
    if args.lower_go_directive:
        text = (target / "go.mod").read_text()
        (target / "go.mod").write_text(re.sub(r"^go\s+\S+", f"go {args.lower_go_directive}", text, count=1, flags=re.M))
        print(f"go.mod directive lowered to {args.lower_go_directive} on your request "
              "(the overlay tool excludes go.mod; this stays a local, untracked change)")
    print("Translator checkout created. Verify: python3 tools/bootstrap.py --check")


# ---------------------------------------------------------------------------------------------
# Toolchain


def tool(group, name, fix, required=True, version_args=("--version",), minimum=None, via_xcrun=False):
    path = shutil.which(name)
    if via_xcrun and not path:
        out = run(["xcrun", "--find", name])
        path = out.stdout.strip() if out.returncode == 0 else None
    if not path:
        note(MISSING if required else WARN, group, name, "not found", fix)
        return None
    text = ""
    if version_args is not None:
        out = run([path, *version_args])
        text = (out.stdout or out.stderr).strip().splitlines()[0] if (out.stdout or out.stderr).strip() else ""
    if minimum and (version_tuple(text) is None or version_tuple(text) < minimum):
        note(MISSING, group, name, f"{text or 'unknown version'}; needs >= {'.'.join(map(str, minimum))}", fix)
        return path
    note(OK, group, name, text or path)
    return path


def brew_versions(names):
    out = run(["brew", "list", "--versions", *names])
    found = {}
    for line in out.stdout.splitlines():
        parts = line.split()
        if parts:
            found[parts[0]] = parts[1:]
    return found


def check_sdk(sdk, floor, reason, needed):
    """One Apple SDK against its floor. A missing or old SDK that nothing asked for is information only."""
    out = run(["xcrun", "--sdk", sdk, "--show-sdk-version"])
    sdk_version = version_tuple(out.stdout)
    if out.returncode != 0 or sdk_version is None:
        note(MISSING if needed else INFO, "xcode", f"{sdk} SDK", "not available",
             "install a current Xcode (the iOS platform from Xcode > Settings > Components)")
    elif sdk_version < floor:
        note(MISSING if needed else INFO, "xcode", f"{sdk} SDK",
             f"{out.stdout.strip()}; needs >= {floor[0]}.{floor[1]} ({reason})", "update Xcode")
    else:
        note(OK, "xcode", f"{sdk} SDK", out.stdout.strip())


def check_toolchain(args):
    machine = platform.machine()
    note(OK if machine == "arm64" else MISSING, "host", "Apple Silicon (arm64)", machine,
         "the build and the recompiled game target arm64 macOS; Intel Macs are not supported")
    note(INFO, "host", "macOS", platform.mac_ver()[0])
    version = version_tuple(sys.version.split()[0])
    note(OK if version >= MIN_PYTHON else MISSING, "host", "Python 3", sys.version.split()[0],
         "brew install python (3.11 or newer)")
    # Xcode
    dev = run(["xcode-select", "-p"])
    if dev.returncode != 0 or not dev.stdout.strip():
        note(MISSING, "xcode", "Xcode / Command Line Tools", "xcode-select has no developer directory",
             "install Xcode from the App Store, then: sudo xcode-select -s /Applications/Xcode.app && "
             "sudo xcodebuild -license accept")
    else:
        build = run(["xcodebuild", "-version"])
        text = build.stdout.strip().replace("\n", ", ") if build.returncode == 0 else "Command Line Tools only"
        # Any Xcode bundle (Xcode.app, Xcode-beta.app, Xcode_27.1.app), not the Command Line Tools.
        full = dev.stdout.strip().endswith(".app/Contents/Developer")
        note(OK if full else (MISSING if args.ios else WARN), "xcode", "developer directory",
             f"{dev.stdout.strip()} ({text})",
             "full Xcode is needed for the iOS SDK, signing and the Metal toolchain; for macOS only, "
             "the Command Line Tools may be enough: xcode-select --install")
    check_sdk("macosx", MIN_SDK, "Metal 4", True)
    check_sdk("iphoneos", MIN_IOS_SDK, "iPhone Duo; tools/ios_build.py refuses an older one", args.ios)
    tool("xcode", "clang", "install Xcode or the Command Line Tools", via_xcrun=True)
    for name in ("libtool", "lipo", "otool", "nm"):
        tool("xcode", name, "install Xcode or the Command Line Tools", version_args=None, via_xcrun=True)
    tool("xcode", "llvm-objdump", "needed by tools/check_prepared_input.py (Xcode ships it)", required=False,
         version_args=None, via_xcrun=True)
    if args.ios:
        for name in ("codesign", "vtool"):
            tool("xcode", name, "full Xcode is required for iOS builds", version_args=None, via_xcrun=True)
    # Go (PS4Recomp translator). Never downloads a toolchain.
    go = shutil.which("go")
    need = pinned_go_directive()
    if not go:
        note(MISSING, "go", "go", "not found",
             "brew install go (or https://go.dev/dl/). The project builds with GOTOOLCHAIN=local; nothing "
             "downloads a toolchain for you")
    else:
        out = run([go, "version"], env=dict(os.environ, GOTOOLCHAIN="local"))
        have = version_tuple(out.stdout.replace("go version go", ""))
        want = version_tuple(need or "")
        if out.returncode != 0:
            note(MISSING, "go", "go", (out.stderr or out.stdout).strip(),
                 "GOTOOLCHAIN=local go version failed; install a Go that satisfies go.mod")
        elif want and have and have < want:
            local_directive = translator_go_directive(args.translator_dir)
            local_ok = local_directive and version_tuple(local_directive) <= have
            note(WARN if local_ok else MISSING, "go", "go (GOTOOLCHAIN=local)",
                 f"{out.stdout.split()[2]}; pinned PS4Recomp go.mod requires {need}"
                 + (f"; local translator go.mod is lowered to {local_directive}" if local_ok else ""),
                 "preferred: brew upgrade go (>= " + need + "). Alternative, explicit and local only: "
                 "move local/ps4recomp-full aside, then python3 tools/bootstrap.py --lower-go-directive <your Go version>")
        else:
            note(OK, "go", "go (GOTOOLCHAIN=local)", out.stdout.strip())
    # Build tools
    tool("build", "cmake", "brew install cmake", minimum=MIN_CMAKE)
    tool("build", "ninja", "brew install ninja")
    tool("build", "meson", "brew install meson (KosmicKrisp / Mesa)")
    tool("build", "patch", "ships with macOS; xcode-select --install", version_args=None)
    tool("build", "git", "xcode-select --install")
    tool("build", "curl", "ships with macOS", version_args=None)
    # Homebrew packages
    if not shutil.which("brew"):
        note(MISSING, "brew", "Homebrew", "not found", "install from https://brew.sh (the build expects /opt/homebrew)")
        return
    if not gpu.BREW.is_dir():
        note(MISSING, "brew", "/opt/homebrew", "missing", "the build tools expect Apple Silicon Homebrew in /opt/homebrew")
    pins = {**gpu.BREW_PINS, **gpu.MESA_BUILD_BREW}
    found = brew_versions([*pins, "freetype", "meson", "spirv-llvm-translator"])
    for name, pinned in sorted(pins.items()):
        have = found.get(name)
        if not have:
            note(MISSING, "brew", name, f"not installed (pinned {pinned})", f"brew install {name}")
        elif any(gpu.brew_matches(version, pinned) for version in have):
            note(OK, "brew", name, have[-1])
        else:
            note(WARN, "brew", name, f"installed {have[-1]}, pinned {pinned}",
                 "tools/build_ps4gpu.py stops on this unless --allow-brew-drift is given (the drift is recorded)")
    if "freetype" in found:
        note(OK, "brew", "freetype", f"{found['freetype'][-1]} (macOS runtime link; iOS builds it from source)")
    else:
        note(MISSING, "brew", "freetype", "not installed", "brew install freetype")
    for path, why in ((gpu.BREW / "bin/glslangValidator", "host shaders"),
                      (gpu.BREW / "opt/llvm/bin/llvm-config", "Mesa build"),
                      (gpu.BREW / "lib/libvulkan.1.dylib", "bundled Vulkan loader")):
        if not path.exists():
            note(MISSING, "brew", str(path), f"missing ({why})", "install the matching brew package above")


def check_inputs():
    """The user's own game files (never fetched). Informational: the friendly app takes them elsewhere."""
    note(INFO, "game", "your extracted game folder", "not checked here (it can be anywhere)",
         "python3 tools/full_boot_build.py --game <folder> --output generated/p3d/<name> (docs/dev/building.md)")
    for label, path in (("prepared executable", "local/p3d/intake-1/elf-v4/eboot.elf"),
                        ("extracted game folder", "local/p3d/intake-1/extracted/CUSA12636")):
        present = (ROOT / path).exists()
        note(OK if present else INFO, "game", path,
             label if present else f"{label}: not present (only the default when --game is not given)",
             "" if present else "optional default layout (docs/dev/game-intake.md); --game <folder> needs none")


# ---------------------------------------------------------------------------------------------


def report():
    groups = []
    for entry in results:
        if entry[1] not in groups:
            groups.append(entry[1])
    counts = {OK: 0, WARN: 0, MISSING: 0, INFO: 0}
    for group in groups:
        print(f"\n[{group}]")
        for status, g, label, detail, fix in results:
            if g != group:
                continue
            counts[status] += 1
            print(f"  {status:<7} {label}" + (f": {detail}" if detail else ""))
            if fix and status in (MISSING, WARN):
                print(f"          -> {fix}")
    print(f"\n{counts[OK]} ok, {counts[WARN]} warning(s), {counts[MISSING]} missing, {counts[INFO]} info")
    return counts[MISSING]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="verify only; fetch nothing; exit 1 if a required item is missing")
    parser.add_argument("--dry-run", action="store_true", help="print what would be fetched; fetch nothing")
    parser.add_argument("--ios", action="store_true", help="also check the iOS toolchain")
    parser.add_argument("--references", action="store_true", help="also handle the reference-only material")
    parser.add_argument("--sources-only", action="store_true",
                        help="only the pinned sources and local/ps4recomp-full; skip the toolchain and game checks "
                             "(the exit status covers the sources only)")
    parser.add_argument("--translator", action="store_true",
                        help="create local/ps4recomp-full (pinned PS4Recomp + runtime/boot/p3d-boot.patch + its 3rdparty "
                             "pins); a plain run does this too when it is missing")
    parser.add_argument("--translator-dir", type=Path, default=TRANSLATOR_DIR, help="location of the translator checkout")
    parser.add_argument("--lower-go-directive", metavar="VERSION",
                        help="when creating local/ps4recomp-full: rewrite the go directive of the local go.mod "
                             "(explicit, local only)")
    args = parser.parse_args()
    args.translator_dir = args.translator_dir.resolve()
    if args.check and (args.translator or args.dry_run):
        parser.error("--check only verifies; it cannot be combined with --translator or --dry-run")

    # Sources
    name, url, commit = PS4RECOMP
    source("build", REFS / name, url, commit, args)
    name, url, commit = gpu.SHADPS4
    source("build", REFS / name, url, commit, args)
    for name, (url, commit) in gpu.GIT_DEPS.items():
        source("build", REFS / name, url, commit, args)
    name, url, commit = gpu.KOSMICKRISP
    wrapper = REFS / name
    source("build", wrapper, url, commit, args)
    if git_head(wrapper) == commit or args.dry_run:
        mesa_url, mesa_commit = gpu.MESA
        source("build", wrapper / "externals/mesa", mesa_url, mesa_commit, args)
    else:
        note(INFO, "build", "references/mesa-kosmickrisp/externals/mesa", "skipped: wrapper not at its pin")
    for name, url, commit in ADAPTED_SOURCES:
        source("build", REFS / name, url, commit, args)
    if args.references:
        for name, url, commit in REFERENCE_ONLY:
            sparse = " (sparse: src/amd/registers, src/amd/common)" if name == "mesa-amd" else ""
            source("reference", REFS / name, url, commit, args, sparse)
        for path, url, digest in REFERENCE_FILES:
            reference_file(path, url, digest, args)
    if not args.check and (args.translator or not (args.translator_dir / ".git").exists()):
        if git_head(REFS / "PS4Recomp") == PS4RECOMP[2] or args.dry_run:
            create_translator(args)
    check_translator(args)
    if not args.sources_only:
        check_toolchain(args)
        check_inputs()
    missing = report()
    if args.dry_run:
        print("\n(dry run: nothing was fetched or created)")
    print("\n" + next_step(args, missing))
    return 1 if missing else 0


def next_step(args, missing: int) -> str:
    """One line: what to run next."""
    fetchable = {"build", "reference", "translator"}
    missing_groups = {group for status, group, *_ in results if status == MISSING}
    if args.dry_run:
        return "Next step: python3 tools/bootstrap.py (fetches what is listed above)"
    if missing_groups - fetchable:
        return ("Next step: install what the lines marked MISSING name (-> lines above), then run "
                "python3 tools/bootstrap.py --check again")
    if missing:
        return ("Next step: python3 tools/bootstrap.py (fetches the missing sources and creates "
                "local/ps4recomp-full)")
    if args.sources_only:
        return "Sources ready; the toolchain was not checked (python3 tools/bootstrap.py --check checks it)"
    return ("Next step: python3 tools/build_ps4gpu.py build, then python3 tools/full_boot_build.py --game "
            "<your game folder> --output generated/p3d/my-build (docs/dev/building.md)")


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except subprocess.CalledProcessError as error:
        print(f"bootstrap failed: {error}", file=sys.stderr)
        raise SystemExit(2)
