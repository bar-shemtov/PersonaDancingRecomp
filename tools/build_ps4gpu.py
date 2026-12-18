#!/usr/bin/env python3
"""Build libps4gpu (shadPS4 c9018ee GPU stack behind runtime/gpu/ps4gpu/ps4gpu.h) and wire it
into a generated P3D build (decision 0004).

Subcommands:
  prepare        verify/fetch pinned sources, export shadPS4 c9018ee and apply
                 runtime/gpu/shadps4/c9018ee-ps4gpu.patch into build/ps4gpu/shadps4-c9018ee
  build          prepare + CMake/Ninja build of libps4gpu (static) and the GPU tools,
                 locate or build arm64 KosmicKrisp, stage everything in build/ps4gpu/stage
  wire DIR       link a generated build directory (generated/...) against the staged
                 library: PS4_GPU_BACKEND_SHADPS4=1, link flags, bundled Vulkan loader + ICD
  refresh-patch  regenerate the tracked patch from an edited build/ps4gpu/shadps4-c9018ee
  check-patch    verify that the export equals pristine c9018ee + the tracked patch
  build-ios      iPhoneOS arm64 (decision 0005): prepare, static fmt/xxHash/Abseil for iOS from
                 pinned sources, CMake build of libps4gpu with CMAKE_SYSTEM_NAME=iOS, KosmicKrisp
                 for iphoneos (pinned Mesa + runtime/gpu/kosmickrisp/b628375-ios.patch); staged
                 in build/ps4gpu-ios/stage for tools/ios_build.py. The macOS stage is not touched.

Every pinned git source is used from references/<name> when its HEAD is the pinned commit,
otherwise fetched (depth 1, by commit) into build/ps4gpu/deps/<name>. Homebrew packages must
be at the recorded versions (--allow-brew-drift accepts others and records them).
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
GPU = ROOT / "runtime/gpu"
PATCH = GPU / "shadps4/c9018ee-ps4gpu.patch"
OUT = ROOT / "build/ps4gpu"
EXPORT = OUT / "shadps4-c9018ee"
STAGE = OUT / "stage"
BREW = Path("/opt/homebrew")

SHADPS4 = ("shadPS4", "https://github.com/shadps4-emu/shadPS4.git",
           "c9018ee9635ee631520c96188c98660c78c1ee53")
GIT_DEPS = {
    # 0.10 rejects intentionally bounded opcode name ranges in this shadPS4 revision.
    "magic_enum": ("https://github.com/Neargye/magic_enum.git", "1384769c66bd16ec9bb1353f45fe8ec8ccc12dbd"),
    "sirit": ("https://github.com/shadps4-emu/sirit.git", "fc2b42d5e57ee2f638676c0c02f7fd71934b596a"),
    "SPIRV-Headers": ("https://github.com/KhronosGroup/SPIRV-Headers",
                      "2acb319af38d43be3ea76bfabf3998e5281d8d12"),
    "Vulkan-Headers": ("https://github.com/KhronosGroup/Vulkan-Headers.git",
                       "ee3b5caaa7e372715873c7b9c390ee1c3ca5db25"),
    "VulkanMemoryAllocator": ("https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git",
                              "f378e7b3f18f6e2b06b957f6ba7b1c7207d2a536"),
    "half": ("https://github.com/ROCm/half.git", "1ddada225144cac0de8f6b5c0dd9acffd99a2e68"),
    # shadPS4 c9018ee's externals/imgui submodule (docking branch), for the settings menu.
    "imgui": ("https://github.com/shadexternals/imgui.git", "7e1b65d26d52e9dd199d889c148c72184de647b4"),
}
KOSMICKRISP = ("mesa-kosmickrisp", "https://github.com/shadexternals/mesa-kosmickrisp",
               "af7dd0a35c071cecbfff32662675641d19e8e4db")
MESA = ("https://github.com/shadexternals/mesa.git", "b628375fb1fd99476bfbaaa0532deb6fe3a6870e")
MESA_VERSION_TAG = b"git-b628375fb1"
BREW_PINS = {"boost": "1.92.0", "fmt": "12.2.1", "xxhash": "0.8.4", "abseil": "20260817.0",
             "robin-map": "1.4.1", "glslang": "16.7.0",
             "vulkan-loader": "1.4.363.0"}
MESA_BUILD_BREW = {"llvm": "23.1.2", "spirv-llvm-translator": "23.1.2", "meson": "1.12.1"}
MESA_PY = {"mako": "1.4.3", "packaging": "26.3", "PyYAML": "6.0.3"}
# Only these shadPS4 paths are exported (src plus in-tree externals and license texts).
EXPORT_PATHS = ("src", "externals/gcn", "externals/stb", "externals/renderdoc", "LICENSES")
LINK_LIBS = ("-lfmt", "-lxxhash", "-labsl_raw_hash_set", "-labsl_hash")

# iPhoneOS build (decision 0005). The libraries Homebrew provides as macOS dylibs are built as
# static iOS libraries from the sources of the same versions (tags resolved to commits).
IOS_OUT = ROOT / "build/ps4gpu-ios"
IOS_STAGE = IOS_OUT / "stage"
IOS_MIN_OS = "26.0"  # Metal 4 (KosmicKrisp)
IOS_TARGET = f"arm64-apple-ios{IOS_MIN_OS}"
IOS_GIT_DEPS = {
    "fmt": ("https://github.com/fmtlib/fmt.git", "208219daff58f2a7438f6931cc2ddc358acf33ef"),  # 12.2.1
    "xxHash": ("https://github.com/Cyan4973/xxHash.git",
               "c87183a77d67f7d37e3d2d1b7eaac5e7c695e4f0"),  # v0.8.4
    "abseil-cpp": ("https://github.com/abseil/abseil-cpp.git",
                   "2065f4ded0558c6f89fee67c8e5228feb4eb960e"),  # 20260817.0
}
IOS_HEADER_ONLY = {"boost": "boost", "robin-map": "tsl"}  # brew -> include dir
KK_IOS = ROOT / "build/ios/kosmickrisp"
KK_IOS_PATCH = GPU / "kosmickrisp/b628375-ios.patch"
KK_IOS_EXPORT = KK_IOS / f"mesa-{MESA[1][:7]}"


def remap_flags() -> list[str]:
    """-ffile-prefix-map flags that rewrite this Mac's folders in __FILE__, assert and debug paths, so
    the libraries we bundle name no user (the checkout becomes ".", the home folder "~"). The first
    matching prefix wins, so the checkout comes before the home folder."""
    return [f"-ffile-prefix-map={ROOT}=.", f"-ffile-prefix-map={Path.home()}=~"]


def cmake_remap() -> dict:
    """CMake cache entries (as -D values) that add remap_flags() to every C/C++/ObjC++ compile."""
    flags = " ".join(remap_flags())
    return {"CMAKE_C_FLAGS": flags, "CMAKE_CXX_FLAGS": flags, "CMAKE_OBJCXX_FLAGS": flags}


def with_remap(env: dict) -> dict:
    """A copy of env whose meson host flag variables also carry remap_flags() (meson reads these at
    setup time, so a build directory set up without them must be wiped; see meson_stale)."""
    out = dict(env)
    for name in ("CFLAGS", "CXXFLAGS", "OBJCFLAGS", "OBJCXXFLAGS"):
        out[name] = " ".join(part for part in [env.get(name, ""), *remap_flags()] if part)
    return out


def meson_stale(build: Path, sdk: str | None = None) -> bool:
    """True when build has no build.ninja, one set up without remap_flags(), or (with sdk) one set
    up against another SDK path, e.g. after an Xcode update (then setup --wipe): meson's own
    regeneration keeps the old cross file's sysroot and then fails to find Apple frameworks."""
    ninja = build / "build.ninja"
    if not ninja.exists():
        return True
    text = ninja.read_text(errors="ignore")
    return "-ffile-prefix-map=" not in text or (sdk is not None and sdk not in text)



# Symbols the game links from libps4gpu: a bundle without them was staged once from an empty
# libps4gpu.a (96 bytes, no members) left in the iOS CMake tree, and only the game link failed.
REQUIRED_SYMBOLS = ("_ps4gpu_resume", "_ps4gpu_register_buffers", "_ps4gpu_set_frame_cap")


def require_bundle_symbols(bundle):
    out = subprocess.run(["nm", "-gU", str(bundle)], capture_output=True, text=True).stdout
    missing = [name for name in REQUIRED_SYMBOLS if f" T {name}" not in out]
    if missing:
        raise SystemExit(f"{bundle} lacks {', '.join(missing)}: a component library is empty or stale "
                         f"(check libps4gpu.a in the CMake tree; delete it and rebuild)")

def run(cmd, cwd=None, log=None, env=None, capture=False):
    printable = " ".join(str(c) for c in cmd)
    print("Running:", printable, flush=True)
    if capture:
        return subprocess.run([str(c) for c in cmd], cwd=cwd, env=env, check=True,
                              capture_output=True, text=True).stdout
    if log:
        with open(log, "w") as stream:
            subprocess.run([str(c) for c in cmd], cwd=cwd, env=env, check=True, stdout=stream,
                           stderr=subprocess.STDOUT)
    else:
        subprocess.run([str(c) for c in cmd], cwd=cwd, env=env, check=True)
    return ""


def git(*args, cwd):
    return subprocess.run(["git", *args], cwd=cwd, check=True, capture_output=True, text=True).stdout


def head_is(path: Path, commit: str) -> bool:
    if not (path / ".git").exists():
        return False
    try:
        return git("rev-parse", "HEAD", cwd=path).strip() == commit
    except subprocess.CalledProcessError:
        return False


def ensure_git(name: str, url: str, commit: str, under: Path | None = None) -> Path:
    """references/<name> at the pinned commit, else a depth-1 fetch into build/ps4gpu/deps."""
    reference = (under or ROOT / "references") / name
    if head_is(reference, commit):
        return reference
    target = OUT / "deps" / name
    if head_is(target, commit):
        return target
    if target.exists():
        raise SystemExit(f"{target} exists but is not at {commit}; remove it deliberately")
    target.mkdir(parents=True)
    git("init", "-q", cwd=target)
    git("remote", "add", "origin", url, cwd=target)
    run(["git", "fetch", "--depth", "1", "origin", commit], cwd=target)
    git("checkout", "-q", "--detach", commit, cwd=target)
    if not head_is(target, commit):
        raise SystemExit(f"fetched {name} is not at {commit}")
    return target


def brew_matches(installed: str, pinned: str) -> bool:
    """A Homebrew revision (1.92.0_1) rebuilds the pinned upstream source: same headers and ABI."""
    return installed == pinned or (installed.startswith(pinned + "_") and installed[len(pinned) + 1:].isdigit())


def check_brew(pins: dict, allow_drift: bool) -> dict:
    found = {}
    for name, version in pins.items():
        out = subprocess.run(["brew", "list", "--versions", name], capture_output=True, text=True)
        versions = out.stdout.split()[1:] if out.returncode == 0 else []
        if not versions:
            raise SystemExit(f"Homebrew package {name} is not installed (pinned {version})")
        found[name] = versions[-1]
        if not any(brew_matches(v, version) for v in versions):
            message = f"Homebrew {name} is {versions}, pinned {version}"
            if not allow_drift:
                raise SystemExit(message + " (use --allow-brew-drift to accept and record it)")
            print("WARNING:", message, file=sys.stderr)
    return found


def install(source: Path, dest: Path) -> None:
    """Copy a file, replacing a read-only previous copy (Homebrew dylibs are mode 0444)."""
    if dest.is_dir():
        dest = dest / source.name
    dest.unlink(missing_ok=True)
    shutil.copy2(source, dest)


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def pristine_export(shadps4: Path, dest: Path) -> None:
    archive = subprocess.run(["git", "-C", str(shadps4), "archive", SHADPS4[2], *EXPORT_PATHS],
                             capture_output=True, check=True).stdout
    dest.mkdir(parents=True)
    subprocess.run(["tar", "-x", "-C", str(dest)], input=archive, check=True)


def prepare(args) -> dict:
    shadps4 = ensure_git(*SHADPS4)
    deps = {name: ensure_git(name, url, commit) for name, (url, commit) in GIT_DEPS.items()}
    stamp = EXPORT / ".ps4gpu-stamp.json"
    patch_hash = sha256(PATCH)
    if EXPORT.exists():
        recorded = json.loads(stamp.read_text()) if stamp.exists() else {}
        if recorded.get("patch_sha256") != patch_hash:
            if not args.fresh:
                raise SystemExit(f"{EXPORT} was prepared from a different patch; rerun with --fresh "
                                 "(discards edits there) or run refresh-patch first")
            shutil.rmtree(EXPORT)
        elif args.fresh:
            shutil.rmtree(EXPORT)
    if not EXPORT.exists():
        pristine_export(shadps4, EXPORT)
        run(["patch", "-p1", "-s", "--forward", "-i", PATCH], cwd=EXPORT)
        stamp.write_text(json.dumps({"shadps4": SHADPS4[2], "patch_sha256": patch_hash}, indent=2) + "\n")
    return {"shadps4": shadps4, **deps}


def patch_diff(shadps4: Path) -> str:
    """Unified git diff of the export against pristine c9018ee (src only), a/ b/ prefixes."""
    with tempfile.TemporaryDirectory() as temp:
        tree = Path(temp) / "tree"
        pristine_export(shadps4, tree)
        git("init", "-q", cwd=tree)
        git("add", "-A", cwd=tree)
        # maintenance.auto=false: no detached maintenance writing into .git while the temp tree is removed.
        git("-c", "user.name=ps4gpu", "-c", "user.email=ps4gpu@localhost", "-c", "maintenance.auto=false",
            "-c", "gc.auto=0", "commit", "-q", "-m",
            "c9018ee", cwd=tree)
        shutil.rmtree(tree / "src")
        shutil.copytree(EXPORT / "src", tree / "src")
        git("add", "-A", cwd=tree)
        return git("diff", "--cached", "HEAD", "--", "src", cwd=tree)


PATCH_HEADER = (
    "ps4gpu edits to shadPS4 c9018ee9635ee631520c96188c98660c78c1ee53 (src/ only)\n"
    "License: GPL-2.0-or-later (shadPS4 Emulator Project; edits marked 'ps4gpu:')\n"
    "Apply: patch -p1 in a `git archive c9018ee src` export (tools/build_ps4gpu.py prepare)\n\n")


def refresh_patch(args) -> int:
    shadps4 = ensure_git(*SHADPS4)
    PATCH.write_text(PATCH_HEADER + patch_diff(shadps4))
    stamp = EXPORT / ".ps4gpu-stamp.json"
    stamp.write_text(json.dumps({"shadps4": SHADPS4[2], "patch_sha256": sha256(PATCH)}, indent=2) + "\n")
    print(f"Wrote {PATCH.relative_to(ROOT)}")
    return check_patch(args)


def check_patch(args) -> int:
    shadps4 = ensure_git(*SHADPS4)
    with tempfile.TemporaryDirectory() as temp:
        tree = Path(temp) / "x"
        pristine_export(shadps4, tree)
        run(["patch", "-p1", "-s", "--forward", "-i", PATCH], cwd=tree)
        result = subprocess.run(["diff", "-rq", str(tree / "src"), str(EXPORT / "src")],
                                capture_output=True, text=True)
    if result.stdout.strip():
        print("Export differs from pristine + patch:\n" + result.stdout, file=sys.stderr)
        return 1
    print("Export equals shadPS4 c9018ee + tracked patch")
    return 0


def mesa_python() -> Path:
    venv = OUT / "pyenv"
    python = venv / "bin/python"
    if not python.exists():
        run([sys.executable, "-m", "venv", venv])
        run([python, "-m", "pip", "install", "--disable-pip-version-check",
             *[f"{name}=={version}" for name, version in MESA_PY.items()]])
    return python


def verify_kosmickrisp(directory: Path) -> dict:
    dylib = directory / "libvulkan_kosmickrisp.dylib"
    icd = directory / "kosmickrisp_mesa_icd.json"
    if not dylib.is_file() or not icd.is_file():
        raise SystemExit(f"{directory} lacks libvulkan_kosmickrisp.dylib / kosmickrisp_mesa_icd.json")
    archs = run(["lipo", "-archs", dylib], capture=True).split()
    if archs != ["arm64"]:
        raise SystemExit(f"{dylib} is {archs}, expected arm64 only")
    if MESA_VERSION_TAG not in dylib.read_bytes():
        raise SystemExit(f"{dylib} does not identify as Mesa {MESA_VERSION_TAG.decode()}")
    manifest = json.loads(icd.read_text())
    if manifest.get("ICD", {}).get("library_path") != "./libvulkan_kosmickrisp.dylib":
        raise SystemExit(f"{icd} must point at ./libvulkan_kosmickrisp.dylib")
    return {"dylib_sha256": sha256(dylib), "icd_sha256": sha256(icd), "mesa": MESA[1]}


MESA_COMMON = ["-Dplatforms=macos", "-Dvulkan-drivers=kosmickrisp", "-Dgallium-drivers=",
               "-Dopengl=false", "-Dzstd=disabled"]
MESA_TOOLS = ("src/compiler/clc/mesa_clc", "src/compiler/spirv/vtn_bindgen2", "src/kosmickrisp/clc/kk_clc")


def mesa_checkout() -> tuple[Path, Path]:
    """(mesa-kosmickrisp wrapper, Mesa git checkout at the pinned commit)."""
    wrapper = ensure_git(*KOSMICKRISP)
    mesa_dir = wrapper / "externals/mesa"
    if not head_is(mesa_dir, MESA[1]):
        mesa_dir = ensure_git("mesa", *MESA)
    return wrapper, mesa_dir


def mesa_host_tools(args, mesa_dir: Path, work: Path, env: dict) -> Path:
    """Mesa's build-machine compilers (mesa_clc, vtn_bindgen2, kk_clc), built in work/build-tools."""
    check_brew(MESA_BUILD_BREW, args.allow_brew_drift)
    tools = work / "build-tools"
    work.mkdir(parents=True, exist_ok=True)
    if not (tools / "build.ninja").exists():
        run(["meson", "setup", tools, mesa_dir, "--buildtype=release", "-Dinstall-mesa-clc=true",
             "-Dinstall-precomp-compiler=true", *MESA_COMMON], env=env, log=work / "setup-tools.log")
    run(["meson", "compile", "-j", str(args.jobs), "-C", tools, "mesa_clc", "vtn_bindgen2", "kk_clc"],
        env=env, log=work / "compile-tools.log")
    return tools


def build_kosmickrisp(args) -> Path:
    """arm64 KosmicKrisp with the mesa-kosmickrisp wrapper's meson options (spike step 1)."""
    out = OUT / "kosmickrisp"
    if (out / "libvulkan_kosmickrisp.dylib").exists():
        return out
    if args.kosmickrisp_from:
        source = args.kosmickrisp_from.resolve()
        verify_kosmickrisp(source)
        out.mkdir(parents=True, exist_ok=True)
        for name in ("libvulkan_kosmickrisp.dylib", "kosmickrisp_mesa_icd.json"):
            install(source / name, out / name)
        return out
    wrapper, mesa_dir = mesa_checkout()
    cross = wrapper / "crossfiles/mesa-aarch64.ini"
    python = mesa_python()
    work = OUT / "kosmickrisp-build"
    target = work / "build-target"
    env = dict(os.environ, LLVM_CONFIG=str(BREW / "opt/llvm/bin/llvm-config"),
               PATH=f"{python.parent}:{BREW}/bin:/usr/bin:/bin:/usr/sbin:/sbin")
    common = MESA_COMMON
    tools = mesa_host_tools(args, mesa_dir, work, env)
    env["MACOSX_DEPLOYMENT_TARGET"] = "26.0"
    env["PATH"] = (f"{tools}/src/compiler/clc:{tools}/src/compiler/spirv:{tools}/src/kosmickrisp/clc:"
                   + env["PATH"])
    target_env = with_remap(env)
    if meson_stale(target):
        run(["meson", "setup", *(["--wipe"] if (target / "build.ninja").exists() else []), target, mesa_dir,
             "--buildtype=release", f"--cross-file={cross}", "--prefer-static", "-Dmesa-clc=system",
             "-Dprecomp-compiler=system", "-Dspirv-tools=disabled", *common], env=target_env,
            log=work / "setup-target.log")
    run(["meson", "compile", "-j", str(args.jobs), "-C", target, "vulkan_kosmickrisp",
         "kosmickrisp_mesa_icd"], env=target_env, log=work / "compile-target.log")
    out.mkdir(parents=True, exist_ok=True)
    install(target / "src/kosmickrisp/vulkan/libvulkan_kosmickrisp.dylib", out)
    icd = json.loads((target / "src/kosmickrisp/vulkan/kosmickrisp_mesa_icd.aarch64.json").read_text())
    icd["ICD"]["library_path"] = "./libvulkan_kosmickrisp.dylib"
    (out / "kosmickrisp_mesa_icd.json").write_text(json.dumps(icd, indent=4) + "\n")
    return out


def build(args) -> int:
    brew = check_brew(BREW_PINS, args.allow_brew_drift)
    sources = prepare(args)
    cmake_dir = OUT / "cmake"
    defines = {
        "PS4GPU_SHADPS4_DIR": EXPORT, "PS4GPU_SIRIT_DIR": sources["sirit"],
        "PS4GPU_SPIRV_HEADERS_DIR": sources["SPIRV-Headers"],
        "PS4GPU_VULKAN_HEADERS_DIR": sources["Vulkan-Headers"],
        "PS4GPU_VMA_DIR": sources["VulkanMemoryAllocator"], "PS4GPU_HALF_DIR": sources["half"],
        "PS4GPU_MAGIC_ENUM_DIR": sources["magic_enum"],
        "PS4GPU_IMGUI_DIR": sources["imgui"],
        "PS4GPU_BREW_PREFIX": BREW, "CMAKE_BUILD_TYPE": args.build_type, **cmake_remap(),
    }
    run(["cmake", "-S", GPU, "-B", cmake_dir, "-G", "Ninja",
         *[f"-D{key}={value}" for key, value in defines.items()]], log=OUT / "cmake-configure.log")
    run(["ninja", "-C", cmake_dir, "-j", str(args.jobs)], log=OUT / "cmake-build.log")
    kosmickrisp = build_kosmickrisp(args)
    icd = verify_kosmickrisp(kosmickrisp)
    STAGE.mkdir(parents=True, exist_ok=True)
    bundle = STAGE / "libps4gpu_bundle.a"
    libs = [cmake_dir / name for name in ("libps4gpu.a", "libps4gpu_imgui.a", "libps4gpu_video.a",
                                          "libps4gpu_recompiler.a", "libsirit.a")]
    run(["libtool", "-static", "-no_warning_for_no_symbols", "-o", bundle, *libs],
        log=OUT / "libtool.log")
    require_bundle_symbols(bundle)
    for name in ("libvulkan_kosmickrisp.dylib", "kosmickrisp_mesa_icd.json"):
        install(kosmickrisp / name, STAGE / name)
    loader = (BREW / "lib/libvulkan.1.dylib").resolve()
    install(loader, STAGE / "libvulkan.1.dylib")
    # The GPU tools load the same bundled loader and ICD from their own directory.
    for name in ("libvulkan_kosmickrisp.dylib", "kosmickrisp_mesa_icd.json", "libvulkan.1.dylib"):
        install(STAGE / name, cmake_dir / name)
    manifest = {
        "shadps4": SHADPS4[2], "patch_sha256": sha256(PATCH),
        "git_deps": {name: {"commit": commit, "path": str(sources[name])}
                     for name, (_, commit) in GIT_DEPS.items()},
        "brew": brew, "kosmickrisp": icd, "vulkan_loader": {"source": str(loader),
                                                             "sha256": sha256(STAGE / "libvulkan.1.dylib")},
        "bundle_sha256": sha256(bundle), "build_type": args.build_type,
        "project_revision": git("rev-parse", "HEAD", cwd=ROOT).strip(),
        "link": [str(bundle), f"-L{BREW}/lib", *LINK_LIBS, "-lc++"],
        "include": str(GPU / "ps4gpu"),
    }
    (STAGE / "ps4gpu-build.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"Staged {bundle}")
    return 0


def ios_sdk() -> str:
    return run(["xcrun", "--sdk", "iphoneos", "--show-sdk-path"], capture=True).strip()


def ios_cmake(source: Path, work: Path, defines: dict, log: Path) -> None:
    run(["cmake", "-S", source, "-B", work, "-G", "Ninja", "-DCMAKE_SYSTEM_NAME=iOS",
         "-DCMAKE_OSX_SYSROOT=iphoneos", "-DCMAKE_OSX_ARCHITECTURES=arm64",
         f"-DCMAKE_OSX_DEPLOYMENT_TARGET={IOS_MIN_OS}",
         *[f"-D{key}={value}" for key, value in defines.items()]], log=log)


def ios_platform(binary: Path) -> None:
    """An arm64 Mach-O or static library whose every LC_BUILD_VERSION is iPhoneOS (platform 2);
    anything else is an error. (vtool does not read archives, otool does.)"""
    commands = run(["otool", "-l", binary], capture=True).splitlines()
    platforms = {commands[index + 2].split()[-1] for index, line in enumerate(commands)
                 if line.strip() == "cmd LC_BUILD_VERSION"}
    if platforms != {"2"} or any("LC_VERSION_MIN_" in line for line in commands):
        raise SystemExit(f"{binary} is not built for iPhoneOS only (LC_BUILD_VERSION platforms {platforms})")
    if run(["lipo", "-archs", binary], capture=True).split() != ["arm64"]:
        raise SystemExit(f"{binary} is not arm64 only")


def build_ios_deps(args) -> tuple[Path, dict]:
    """Static fmt, xxHash and Abseil for iphoneos plus the header-only Homebrew packages, as one
    prefix (include/, lib/). Homebrew's own include directory is never on the iOS include path."""
    prefix = IOS_OUT / "deps-prefix"
    stamp = prefix / ".ps4gpu-ios-deps.json"
    wanted = {"target": IOS_TARGET, "git": {name: commit for name, (_, commit) in IOS_GIT_DEPS.items()},
              "header_only": check_brew({name: BREW_PINS[name] for name in IOS_HEADER_ONLY},
                                        args.allow_brew_drift), "remap": remap_flags()}
    if stamp.exists() and json.loads(stamp.read_text()) == wanted:
        return prefix, wanted
    if prefix.exists():
        shutil.rmtree(prefix)
    sources = {name: ensure_git(name, url, commit) for name, (url, commit) in IOS_GIT_DEPS.items()}
    work = IOS_OUT / "deps-build"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    (prefix / "include").mkdir(parents=True)
    (prefix / "lib").mkdir()
    common = {"CMAKE_BUILD_TYPE": "Release", "BUILD_SHARED_LIBS": "OFF", "CMAKE_INSTALL_PREFIX": prefix,
              **cmake_remap()}
    ios_cmake(sources["fmt"], work / "fmt", {**common, "FMT_TEST": "OFF", "FMT_DOC": "OFF"},
              work / "fmt-configure.log")
    run(["cmake", "--build", work / "fmt", "--target", "install", "-j", str(args.jobs)],
        log=work / "fmt-build.log")
    # Homebrew builds Abseil as C++17; the same standard keeps the same type aliases.
    ios_cmake(sources["abseil-cpp"], work / "abseil",
              {**common, "CMAKE_CXX_STANDARD": "17", "ABSL_PROPAGATE_CXX_STD": "ON",
               "ABSL_BUILD_TESTING": "OFF", "ABSL_ENABLE_INSTALL": "ON"}, work / "abseil-configure.log")
    run(["cmake", "--build", work / "abseil", "--target", "install", "-j", str(args.jobs)],
        log=work / "abseil-build.log")
    (work / "xxhash").mkdir()
    run(["xcrun", "clang", "-target", IOS_TARGET, "-isysroot", ios_sdk(), "-O3", *remap_flags(), "-c",
         sources["xxHash"] / "xxhash.c", "-o", work / "xxhash/xxhash.o"], log=work / "xxhash-build.log")
    run(["libtool", "-static", "-o", prefix / "lib/libxxhash.a", work / "xxhash/xxhash.o"],
        log=work / "xxhash-libtool.log")
    for header in ("xxhash.h", "xxh3.h"):
        install(sources["xxHash"] / header, prefix / "include" / header)
    for directory in IOS_HEADER_ONLY.values():
        if not (BREW / "include" / directory).is_dir():
            raise SystemExit(f"{BREW}/include/{directory} is missing")
        (prefix / "include" / directory).symlink_to((BREW / "include" / directory).resolve())
    for library in sorted((prefix / "lib").glob("*.a")):
        ios_platform(library)
    stamp.write_text(json.dumps(wanted, indent=2) + "\n")
    return prefix, wanted


def mesa_ios_export(mesa_dir: Path, fresh: bool) -> None:
    """Pinned Mesa exported to build/ios/kosmickrisp and patched; the reference checkout is not edited."""
    stamp = KK_IOS_EXPORT / ".ps4gpu-ios-stamp.json"
    wanted = {"mesa": MESA[1], "patch_sha256": sha256(KK_IOS_PATCH)}

    def export(dest: Path) -> None:
        archive = subprocess.run(["git", "-C", str(mesa_dir), "archive", MESA[1]],
                                 capture_output=True, check=True).stdout
        dest.mkdir(parents=True)
        subprocess.run(["tar", "-x", "-C", str(dest)], input=archive, check=True)
        run(["patch", "-p1", "-s", "--forward", "-i", KK_IOS_PATCH], cwd=dest)

    if KK_IOS_EXPORT.exists() and fresh:
        shutil.rmtree(KK_IOS_EXPORT)
    if KK_IOS_EXPORT.exists():
        if stamp.exists() and json.loads(stamp.read_text()) == wanted:
            return
        # An export without a matching stamp is accepted only if it equals pinned Mesa + the patch.
        with tempfile.TemporaryDirectory(dir=KK_IOS) as temp:
            export(Path(temp) / "x")
            # meson leaves subprojects/.wraplock in the source tree.
            result = subprocess.run(["diff", "-rq", "-x", stamp.name, "-x", ".wraplock", str(Path(temp) / "x"),
                                     str(KK_IOS_EXPORT)], capture_output=True, text=True)
        if result.stdout.strip():
            raise SystemExit(f"{KK_IOS_EXPORT} differs from Mesa {MESA[1][:7]} + {KK_IOS_PATCH.name}; "
                             "rerun with --fresh (discards edits there):\n" + result.stdout[:2000])
    else:
        KK_IOS.mkdir(parents=True, exist_ok=True)
        export(KK_IOS_EXPORT)
    stamp.write_text(json.dumps(wanted, indent=2) + "\n")


def build_kosmickrisp_ios(args) -> dict:
    """KosmicKrisp for iphoneos arm64: pinned Mesa + the tracked iOS patch, the macOS build's meson
    options, a generated cross file. Mesa's code generators run on the build machine; they come
    from --kosmickrisp-tools (the caller vouches that it is a build of the pinned Mesa; the tools
    carry no revision), an earlier macOS build here, or are built first. --kosmickrisp-ios-from reuses a
    driver built that way earlier (the caller vouches for its Mesa revision and patch, as for
    --kosmickrisp-tools; the iOS driver carries no Mesa git tag): only its platform and entry point are checked."""
    if args.kosmickrisp_ios_from:
        dylib = args.kosmickrisp_ios_from.resolve() / "libvulkan_kosmickrisp.dylib"
        if dylib.parent == IOS_STAGE.resolve():
            raise SystemExit("--kosmickrisp-ios-from must name a copy outside build/ps4gpu-ios/stage")
        if not dylib.is_file():
            raise SystemExit(f"{dylib} is missing")
        ios_platform(dylib)
        if " T _vk_icdGetInstanceProcAddr\n" not in run(["nm", "-gU", dylib], capture=True):
            raise SystemExit(f"{dylib} does not export vk_icdGetInstanceProcAddr")
        return {"dylib": dylib, "mesa": MESA[1], "patch_sha256": sha256(KK_IOS_PATCH),
                "host_tools": "reused driver (--kosmickrisp-ios-from)", "meson_options": MESA_COMMON}
    _, mesa_dir = mesa_checkout()
    mesa_ios_export(mesa_dir, args.fresh)
    python = mesa_python()
    env = dict(os.environ, LLVM_CONFIG=str(BREW / "opt/llvm/bin/llvm-config"),
               PATH=f"{python.parent}:{BREW}/bin:/usr/bin:/bin:/usr/sbin:/sbin")
    if args.kosmickrisp_tools:
        tools = args.kosmickrisp_tools.resolve()
    else:
        tools = mesa_host_tools(args, mesa_dir, OUT / "kosmickrisp-build", env)
    for tool in MESA_TOOLS:
        if not (tools / tool).is_file():
            raise SystemExit(f"{tools} lacks {tool}")
    flags = ["-target", IOS_TARGET, "-isysroot", ios_sdk(), *remap_flags()]
    cross = KK_IOS / "mesa-iphoneos.ini"
    cross.write_text(
        "[binaries]\nc = 'clang'\ncpp = 'clang++'\nobjc = 'clang'\nobjcpp = 'clang++'\nar = 'ar'\n"
        "strip = 'strip'\n\n[built-in options]\n"
        + "".join(f"{lang}_{kind} = {flags!r}\n" for kind in ("args", "link_args")
                  for lang in ("c", "cpp", "objc", "objcpp"))
        + "\n[host_machine]\nsystem = 'darwin'\nsubsystem = 'ios'\ncpu_family = 'aarch64'\n"
          "cpu = 'aarch64'\nendian = 'little'\n")
    target = KK_IOS / "build-iphoneos"
    env["PATH"] = ":".join(str((tools / tool).parent) for tool in MESA_TOOLS) + ":" + env["PATH"]
    if meson_stale(target, ios_sdk()):
        run(["meson", "setup", *(["--wipe"] if (target / "build.ninja").exists() else []), target, KK_IOS_EXPORT, "--buildtype=release", f"--cross-file={cross}",
             "--prefer-static", "-Dmesa-clc=system", "-Dprecomp-compiler=system",
             "-Dspirv-tools=disabled", *MESA_COMMON], env=env, log=KK_IOS / "setup-iphoneos.log")
    run(["meson", "compile", "-j", str(args.jobs), "-C", target, "vulkan_kosmickrisp"], env=env,
        log=KK_IOS / "compile-iphoneos.log")
    dylib = target / "src/kosmickrisp/vulkan/libvulkan_kosmickrisp.dylib"
    ios_platform(dylib)
    exported = run(["nm", "-gU", dylib], capture=True)
    if " T _vk_icdGetInstanceProcAddr\n" not in exported:
        raise SystemExit(f"{dylib} does not export vk_icdGetInstanceProcAddr")
    return {"dylib": dylib, "mesa": MESA[1], "patch_sha256": sha256(KK_IOS_PATCH),
            "host_tools": str(tools), "meson_options": MESA_COMMON}


def build_ios(args) -> int:
    """libps4gpu and KosmicKrisp for iphoneos arm64, staged in build/ps4gpu-ios/stage."""
    brew = check_brew({"glslang": BREW_PINS["glslang"]}, args.allow_brew_drift)
    sources = prepare(args)
    prefix, deps = build_ios_deps(args)
    brew.update(deps["header_only"])
    # imgui's font converter runs on the build machine.
    host_tools = IOS_OUT / "host-tools"
    host_tools.mkdir(parents=True, exist_ok=True)
    font_embed = host_tools / "ps4gpu_font_embed"
    run(["xcrun", "--sdk", "macosx", "clang++", "-O1", "-o", font_embed,
         sources["imgui"] / "misc/fonts/binary_to_compressed_c.cpp"], log=IOS_OUT / "font-embed.log")
    cmake_dir = IOS_OUT / "cmake"
    defines = {
        "PS4GPU_SHADPS4_DIR": EXPORT, "PS4GPU_SIRIT_DIR": sources["sirit"],
        "PS4GPU_SPIRV_HEADERS_DIR": sources["SPIRV-Headers"],
        "PS4GPU_VULKAN_HEADERS_DIR": sources["Vulkan-Headers"],
        "PS4GPU_VMA_DIR": sources["VulkanMemoryAllocator"], "PS4GPU_HALF_DIR": sources["half"],
        "PS4GPU_MAGIC_ENUM_DIR": sources["magic_enum"],
        "PS4GPU_IMGUI_DIR": sources["imgui"], "PS4GPU_BREW_PREFIX": BREW,
        "PS4GPU_DEPS_PREFIX": prefix, "PS4GPU_FONT_EMBED": font_embed,
        "CMAKE_BUILD_TYPE": args.build_type, **cmake_remap(),
    }
    ios_cmake(GPU, cmake_dir, defines, IOS_OUT / "cmake-configure.log")
    run(["ninja", "-C", cmake_dir, "-j", str(args.jobs)], log=IOS_OUT / "cmake-build.log")
    kosmickrisp = build_kosmickrisp_ios(args)
    IOS_STAGE.mkdir(parents=True, exist_ok=True)
    bundle = IOS_STAGE / "libps4gpu_bundle.a"
    libs = [cmake_dir / name for name in ("libps4gpu.a", "libps4gpu_imgui.a", "libps4gpu_video.a",
                                          "libps4gpu_recompiler.a", "libsirit.a")]
    libs += sorted((prefix / "lib").glob("*.a"))  # fmt, xxHash, Abseil: the linker takes what is used
    # -D: deterministic member headers, so an unchanged build restages to the same bundle hash.
    run(["libtool", "-static", "-D", "-no_warning_for_no_symbols", "-o", bundle, *libs],
        log=IOS_OUT / "libtool.log")
    require_bundle_symbols(bundle)
    ios_platform(bundle)
    staged_dylib = IOS_STAGE / "libvulkan_kosmickrisp.dylib"
    install(kosmickrisp["dylib"], staged_dylib)
    manifest = {
        "platform": "iphoneos", "target": IOS_TARGET,
        "shadps4": SHADPS4[2], "patch_sha256": sha256(PATCH),
        "git_deps": {name: {"commit": commit, "path": str(sources[name])}
                     for name, (_, commit) in GIT_DEPS.items()},
        "ios_static_deps": deps["git"], "brew": brew,
        "kosmickrisp": {"mesa": kosmickrisp["mesa"], "ios_patch_sha256": kosmickrisp["patch_sha256"],
                        "dylib_sha256": sha256(staged_dylib), "host_tools": kosmickrisp["host_tools"],
                        "meson_options": kosmickrisp["meson_options"], "vulkan_loader": None,
                        "entry_point": "vk_icdGetInstanceProcAddr",
                        "bundle_path": "Frameworks/libvulkan_kosmickrisp.dylib"},
        "bundle_sha256": sha256(bundle), "build_type": args.build_type,
        "project_revision": git("rev-parse", "HEAD", cwd=ROOT).strip(),
        "link": [str(bundle), "-lc++", "-framework", "CoreFoundation"],
        "include": str(GPU / "ps4gpu"),
    }
    (IOS_STAGE / "ps4gpu-build.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"Staged {bundle} and {staged_dylib}")
    return 0


def wire_ninja(text: str, manifest: dict) -> str:
    """The shadPS4 backend define, include and link inputs on a translator build.ninja. The app's
    build driver has a Go port (tools/recomp_builder, checked by tests/runtime/recomp_builder_test.py)."""
    out = []
    define = f" -DPS4_GPU_BACKEND_SHADPS4=1 -I{manifest['include']}"
    for line in text.splitlines():
        if line.startswith("cflags = ") or line.startswith("  cflags = "):
            line += define
        elif line.startswith("ldflags = "):
            line += " " + " ".join(manifest["link"])
        elif line.startswith("build ps4_app: link_bin "):
            line += f" | {manifest['link'][0]}"
        out.append(line)
    return "\n".join(out) + "\n"


def wire(args) -> int:
    """Switch a generated build directory to the shadPS4 GPU backend."""
    build_dir = args.build_dir.resolve()
    if not build_dir.is_relative_to(ROOT / "generated"):
        raise SystemExit("wire only generated/ build directories")
    manifest_path = STAGE / "ps4gpu-build.json"
    if not manifest_path.exists():
        raise SystemExit("run tools/build_ps4gpu.py build first")
    manifest = json.loads(manifest_path.read_text())
    ninja = build_dir / "build.ninja"
    text = ninja.read_text()
    if "PS4_GPU_BACKEND_SHADPS4" in text:
        raise SystemExit(f"{ninja} is already wired")
    ninja.write_text(wire_ninja(text, manifest))
    for name in ("libvulkan_kosmickrisp.dylib", "kosmickrisp_mesa_icd.json", "libvulkan.1.dylib"):
        install(STAGE / name, build_dir / name)
    (build_dir / "gpu-backend.json").write_text(json.dumps(
        {"backend": "shadps4", "ps4gpu_build": manifest}, indent=2) + "\n")
    print(f"Wired {build_dir} to the shadPS4 GPU backend")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("prepare", "build", "build-ios", "refresh-patch", "check-patch"):
        p = sub.add_parser(name)
        p.add_argument("--fresh", action="store_true", help="re-export shadPS4 (discards edits)")
        p.add_argument("--jobs", type=int, default=6)
        p.add_argument("--build-type", default="RelWithDebInfo")
        p.add_argument("--allow-brew-drift", action="store_true")
        p.add_argument("--kosmickrisp-from", type=Path,
                       help="reuse a built arm64 KosmicKrisp directory (verified) instead of building")
        p.add_argument("--kosmickrisp-tools", type=Path,
                       help="build-ios: Mesa build directory with the build-machine tools mesa_clc, "
                            "vtn_bindgen2 and kk_clc of the pinned Mesa (else they are built)")
        p.add_argument("--kosmickrisp-ios-from", type=Path,
                       help="build-ios: reuse an iPhoneOS KosmicKrisp directory built earlier from the pinned Mesa "
                            "and the tracked iOS patch (platform and entry point checked) instead of building")
    w = sub.add_parser("wire")
    w.add_argument("build_dir", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "prepare":
            prepare(args)
            return 0
        return {"build": build, "build-ios": build_ios, "refresh-patch": refresh_patch,
                "check-patch": check_patch, "wire": wire}[args.command](args)
    except (OSError, subprocess.CalledProcessError, json.JSONDecodeError) as error:
        print(f"ps4gpu build failed: {error}; inspect logs under {OUT}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
