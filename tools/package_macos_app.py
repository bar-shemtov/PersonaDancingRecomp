#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Package the shared macOS launcher app without game content (docs/decisions/0010).

Builds into build/macos-app/:
  Persona Dancing Recomp.app   the launcher, recomp-builder, the PS4Recomp translator (with the
                               runtime/boot/p3d-boot.patch overlay), the runtime sources, prebuilt
                               game-independent static libraries for macOS 26.0 (and iPhoneOS 26.0
                               when staged), the profile and the license texts
  PersonaDancingRecomp-<version>-macos-arm64.dmg   the app for sharing (tools/macos_dmg.py)
  bundle-scan.json             the no-game-content check (tools/recomp_builder/cmd/bundle-scan)
  package.json                 provenance: revisions, pins, hashes, sizes

Inputs: local/ps4recomp-full (must reproduce the tracked overlay), build/ps4gpu/stage
(`tools/build_ps4gpu.py build`), optionally build/ps4gpu-ios/stage (`build_ps4gpu.py build-ios`); with
the iOS stage present, the iPhoneOS libatrac9/FreeType are built (or reused) in the cache
`tools/ios_build.py` uses, build/ios/iphoneos (game-independent). Static fmt, xxHash and Abseil for
macOS are built from the iOS pins; FreeType from the iOS tarball pin.
The scan uses the local game folder and newest guest_image.bin when they exist; without them only
the name, symbol and string checks run (the report says so).
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_ps4gpu as gpu  # noqa: E402  (pins and git helpers)
import full_boot_build as full  # noqa: E402
import game_profiles  # noqa: E402
import ios_build  # noqa: E402  (FreeType pin)
import macos_dmg  # noqa: E402

ROOT = full.ROOT
OUT = ROOT / "build/macos-app"
DEPS = OUT / "deps"
APP_NAME = "Persona Dancing Recomp"
EXECUTABLE = "PersonaDancingRecomp"
MACOS_MIN = "26.0"  # Metal 4 (KosmicKrisp); the staged libps4gpu and KosmicKrisp are built for it
MACOS_TARGET = f"arm64-apple-macos{MACOS_MIN}"
LAUNCHER = ROOT / "apps/macos-launcher"
BUILDER = ROOT / "tools/recomp_builder"
IOS_GPU_STAGE = ROOT / "build/ps4gpu-ios/stage"
IOS_CACHE = ROOT / "build/ios/iphoneos"
# Fields of each bundled profile beside the ones tools/game_profiles.py knows; other_game is the game
# whose songs the launcher offers to add.
PROFILES = {
    "p3d": {"name": "P3D", "other_game": "Persona 5 Dancing",
            "ios_app_name": "P3DRecomp", "ios_bundle_id": "com.personadancing.recomp.p3d"},
    "p5d": {"name": "P5D", "other_game": "Persona 3 Dancing",
            "ios_app_name": "P5DRecomp", "ios_bundle_id": "com.personadancing.recomp.p5d"},
}


def run(command, cwd=ROOT, env=None, log=None, capture=False):
    command = [str(part) for part in command]
    print("run:", " ".join(command), flush=True)
    if capture:
        return subprocess.run(command, cwd=cwd, env=env, check=True, capture_output=True, text=True).stdout
    if log:
        with open(log, "w") as stream:
            subprocess.run(command, cwd=cwd, env=env, check=True, stdout=stream, stderr=subprocess.STDOUT)
    else:
        subprocess.run(command, cwd=cwd, env=env, check=True)
    return ""


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def copy(source: Path, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.exists():
        destination.chmod(0o644)
    shutil.copy2(source, destination)
    destination.chmod(0o755 if os.access(source, os.X_OK) else 0o644)


def go_tools(work: Path) -> dict:
    environment = full.go_environment()
    translator = work / "ps4-recomp"
    run(["go", "build", "-mod=vendor", "-trimpath", "-o", translator, "./cmd/ps4-recomp"], cwd=full.SOURCE, env=environment,
        log=work / "translator-build.log")
    run(["go", "vet", "./..."], cwd=BUILDER, env=environment, log=work / "builder-vet.log")
    run(["go", "test", "./..."], cwd=BUILDER, env=environment, log=work / "builder-test.log")
    for name in ("recomp-builder", "bundle-scan"):
        run(["go", "build", "-trimpath", "-o", work / name, f"./cmd/{name}"], cwd=BUILDER, env=environment,
            log=work / f"{name}-build.log")
    return {"translator": translator, "builder": work / "recomp-builder", "scan": work / "bundle-scan"}


def launcher(work: Path) -> Path:
    binary = work / EXECUTABLE
    # the same remapping as gpu.remap_flags(), in swiftc's two-argument form
    remap = [part for prefix, to in ((ROOT, "."), (Path.home(), "~")) for part in ("-file-prefix-map", f"{prefix}={to}")]
    run(["xcrun", "--sdk", "macosx", "swiftc", "-parse-as-library", "-swift-version", "5", "-O", *remap,
         "-target", MACOS_TARGET, "-import-objc-header", ROOT / "runtime/gpu/ps4gpu/ui_theme.h",
         *sorted(LAUNCHER.glob("*.swift")), "-o", binary], log=work / "launcher-build.log")
    return binary


def macos_static_deps(jobs: int) -> tuple[Path, dict]:
    """fmt, xxHash and Abseil for macOS from the commits tools/build_ps4gpu.py pins for iOS (the same
    versions as the Homebrew packages libps4gpu was compiled against)."""
    prefix = DEPS / "static-prefix"
    stamp = prefix / ".deps.json"
    wanted = {"target": MACOS_TARGET, "git": {name: commit for name, (_, commit) in gpu.IOS_GIT_DEPS.items()},
              "remap": gpu.remap_flags()}
    shipped = dict(wanted, remap=["-ffile-prefix-map=<checkout>=.", "-ffile-prefix-map=<home>=~"])  # no host paths
    if stamp.exists() and json.loads(stamp.read_text()) == wanted:
        return prefix, shipped
    shutil.rmtree(prefix, ignore_errors=True)
    sources = {name: gpu.ensure_git(name, url, commit) for name, (url, commit) in gpu.IOS_GIT_DEPS.items()}
    work = DEPS / "static-build"
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    (prefix / "include").mkdir(parents=True)
    (prefix / "lib").mkdir()
    common = [f"-DCMAKE_OSX_DEPLOYMENT_TARGET={MACOS_MIN}", "-DCMAKE_OSX_ARCHITECTURES=arm64", "-DCMAKE_BUILD_TYPE=Release",
              "-DBUILD_SHARED_LIBS=OFF", f"-DCMAKE_INSTALL_PREFIX={prefix}", "-G", "Ninja",
              *(f"-D{key}={value}" for key, value in gpu.cmake_remap().items())]
    run(["cmake", "-S", sources["fmt"], "-B", work / "fmt", *common, "-DFMT_TEST=OFF", "-DFMT_DOC=OFF"],
        log=work / "fmt-configure.log")
    run(["cmake", "--build", work / "fmt", "--target", "install", "-j", jobs], log=work / "fmt-build.log")
    run(["cmake", "-S", sources["abseil-cpp"], "-B", work / "abseil", *common, "-DCMAKE_CXX_STANDARD=17",
         "-DABSL_PROPAGATE_CXX_STD=ON", "-DABSL_BUILD_TESTING=OFF", "-DABSL_ENABLE_INSTALL=ON"],
        log=work / "abseil-configure.log")
    run(["cmake", "--build", work / "abseil", "--target", "install", "-j", jobs], log=work / "abseil-build.log")
    (work / "xxhash").mkdir()
    run(["xcrun", "--sdk", "macosx", "clang", "-target", MACOS_TARGET, "-O3", *gpu.remap_flags(), "-c", sources["xxHash"] / "xxhash.c",
         "-o", work / "xxhash/xxhash.o"], log=work / "xxhash-build.log")
    run(["libtool", "-static", "-o", prefix / "lib/libxxhash.a", work / "xxhash/xxhash.o"], log=work / "xxhash-libtool.log")
    stamp.write_text(json.dumps(wanted, indent=2) + "\n")
    return prefix, shipped


def macos_freetype(jobs: int) -> Path:
    """FreeType 2.14.3 (the tools/ios_build.py pin) for macOS 26.0, without optional codecs."""
    prefix = DEPS / "freetype"
    if (prefix / "lib/libfreetype.a").exists():
        return prefix
    version, url, digest = ios_build.FREETYPE
    archive = ios_build.CACHE / "src" / f"freetype-{version}.tar.xz"
    archive.parent.mkdir(parents=True, exist_ok=True)
    if not archive.exists():
        run(["curl", "-fL", "--retry", "2", "-o", archive, url])
    if sha256(archive) != digest:
        raise SystemExit(f"{archive} does not have the pinned SHA-256")
    source = archive.parent / f"freetype-{version}"
    if not source.exists():
        run(["tar", "-xf", archive, "-C", archive.parent])
    work = DEPS / "freetype-build"
    shutil.rmtree(work, ignore_errors=True)
    run(["cmake", "-S", source, "-B", work, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_OSX_ARCHITECTURES=arm64",
         f"-DCMAKE_OSX_DEPLOYMENT_TARGET={MACOS_MIN}", "-DBUILD_SHARED_LIBS=OFF", "-DFT_DISABLE_PNG=ON",
         "-DFT_DISABLE_BZIP2=ON", "-DFT_DISABLE_HARFBUZZ=ON", "-DFT_DISABLE_BROTLI=ON", "-DFT_DISABLE_ZLIB=ON",
         f"-DCMAKE_INSTALL_PREFIX={prefix}", *(f"-D{key}={value}" for key, value in gpu.cmake_remap().items())],
        log=DEPS / "freetype-configure.log")
    run(["cmake", "--build", work, "--target", "install", "-j", jobs], log=DEPS / "freetype-build.log")
    return prefix


def macos_libatrac9() -> Path:
    library = DEPS / "libatrac9/libatrac9.a"
    if library.exists():
        return library
    sources = sorted((full.SOURCE / "3rdparty/libatrac9/C/src").glob("*.c"))
    if not sources:
        raise SystemExit("libatrac9 sources are missing in local/ps4recomp-full")
    library.parent.mkdir(parents=True, exist_ok=True)
    objects = []
    for source in sources:
        objects.append(library.parent / f"{source.stem}.o")
        run(["xcrun", "--sdk", "macosx", "clang", "-target", MACOS_TARGET, "-O2", "-std=c99", *gpu.remap_flags(), "-c", source,
             "-o", objects[-1]])
    run(["libtool", "-static", "-o", library, *objects])
    return library


def mach_o(path: Path) -> bool:
    with path.open("rb") as stream:
        return stream.read(4) in {b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe"}


# THIRD_PARTY_NOTICES.md section 5: (folder in Resources/licenses, source path).
LICENSE_FILES = [
    ("Project", ROOT / "LICENSE"), ("Project", ROOT / "THIRD_PARTY_NOTICES.md"),
    ("PS4Recomp", ROOT / "references/PS4Recomp/LICENSE"),
    ("PS4Recomp/x-arch", ROOT / "references/PS4Recomp/vendor/golang.org/x/arch/LICENSE"),
    ("shadPS4", ROOT / "references/shadPS4/LICENSE"), ("shadPS4", ROOT / "references/shadPS4/LICENSES"),
    ("shadPS4", ROOT / "references/shadPS4/REUSE.toml"),
    ("Mesa-KosmicKrisp", ROOT / "references/mesa-kosmickrisp/externals/mesa/docs/license.rst"),
    ("Mesa-KosmicKrisp", ROOT / "references/mesa-kosmickrisp/externals/mesa/licenses"),
    ("Mesa-KosmicKrisp", ROOT / "references/mesa-kosmickrisp/LICENSE.txt"),
    ("Dear-ImGui", ROOT / "references/imgui/LICENSE.txt"), ("sirit", ROOT / "references/sirit/LICENSE.txt"),
    ("Barlow", ROOT / "runtime/gpu/ps4gpu/fonts/OFL.txt"),
    ("SPIRV-Headers", ROOT / "references/SPIRV-Headers/LICENSE"),
    ("Vulkan-Headers", ROOT / "references/Vulkan-Headers/LICENSE.md"),
    ("Vulkan-Headers", ROOT / "references/Vulkan-Headers/LICENSES"),
    ("VulkanMemoryAllocator", ROOT / "references/VulkanMemoryAllocator/LICENSE.txt"),
    ("half", ROOT / "references/half/LICENSE.txt"), ("bcdec", ROOT / "references/bcdec/LICENSE"),
    ("LibAtrac9", full.SOURCE / "3rdparty/libatrac9/LICENSE"), ("minimp3", full.SOURCE / "3rdparty/minimp3/LICENSE"),
    ("SPIRV-Cross", full.SOURCE / "3rdparty/spirv-cross/LICENSE"),
    ("fmt", ROOT / "build/ps4gpu/deps/fmt/LICENSE"), ("xxHash", ROOT / "build/ps4gpu/deps/xxHash/LICENSE"),
    ("Abseil", ROOT / "build/ps4gpu/deps/abseil-cpp/LICENSE"),
    ("FreeType", ios_build.CACHE / "src/freetype-2.14.3/LICENSE.TXT"),
    ("FreeType", ios_build.CACHE / "src/freetype-2.14.3/docs/FTL.TXT"),
    ("Vulkan-loader", gpu.BREW / "opt/vulkan-loader/LICENSE.txt"),
    ("robin-map", gpu.BREW / "opt/robin-map/LICENSE"), ("magic_enum", ROOT / "references/magic_enum/LICENSE"),
    ("Boost", ROOT / "references/shadPS4/LICENSES/BSL-1.0.txt"),
]
FREETYPE_CREDIT = ("Portions of this software are copyright (c) 2026 The FreeType Project (www.freetype.org). "
                   "All rights reserved.")


def licenses(destination: Path, revision: str) -> list[str]:
    """License texts of the bundled components (THIRD_PARTY_NOTICES.md section 5), the FreeType credit
    and the source offer; returns the paths not found."""
    missing = []
    for folder, path in LICENSE_FILES:
        if not path.exists():
            missing.append(str(path.relative_to(ROOT)) if path.is_relative_to(ROOT) else str(path))
        elif path.is_dir():
            shutil.copytree(path, destination / folder / path.name, dirs_exist_ok=True)
        else:
            copy(path, destination / folder / path.name)
    (destination / "README.txt").write_text(
        "Persona Dancing Recomp: licenses of the bundled components\n\n"
        "The project code and the bundled PS4Recomp translator and runtime are licensed under GPL-2.0-only\n"
        "(Project/LICENSE). The other components keep their own licenses (the folders here, listed in\n"
        "Project/THIRD_PARTY_NOTICES.md).\n\n"
        f"FreeType credit: {FREETYPE_CREDIT}\n\n"
        "Corresponding source: https://github.com/bar-shemtov/PersonaDancingRecomp at commit\n"
        f"{revision}, with the third-party sources at the revisions pinned in THIRD_PARTY_NOTICES.md\n"
        "(python3 tools/bootstrap.py fetches them). The runtime sources the app compiles are also inside the\n"
        "app under Contents/Resources/toolchain/pkg/runtime.\n\n"
        "This app contains no code, data, title or artwork of any game.\n")
    return missing


def tree_id(paths: list[Path], base: Path) -> str:
    digest = hashlib.sha256()
    for root in paths:
        files = [root] if root.is_file() else sorted(p for p in root.rglob("*") if p.is_file())
        for path in files:
            digest.update(str(path.relative_to(base)).encode() + b"\0" + sha256(path).encode() + b"\n")
    return digest.hexdigest()


def newest_guest_image() -> Path | None:
    images = sorted(ROOT.glob("generated/p3d/*/guest_image.bin"), key=lambda p: p.stat().st_mtime)
    return images[-1] if images else None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--version", default="0.1.0", help="CFBundleShortVersionString")
    parser.add_argument("--build-number", default="1", help="CFBundleVersion")
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--no-ios", action="store_true", help="leave out the iPhoneOS libraries")
    parser.add_argument("--release", action="store_true",
                        help="release build (CI): fail instead of warning when the iPhoneOS libraries or a license "
                             "text are missing")
    parser.add_argument("--label", help="label in the file name, PersonaDancingRecomp-<version>-<label>-macos-arm64.dmg "
                                        "(for example nightly-20261024-1530-abc1234)")
    parser.add_argument("--allow-overlay-drift", action="store_true",
                        help="DEVELOPMENT ONLY: package even when local/ps4recomp-full differs from the tracked overlay")
    parser.add_argument("--game", type=Path, default=full.APP_DIR, help="local game folder for the content scan")
    args = parser.parse_args()
    if args.label is not None and not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", args.label):
        parser.error("--label may contain letters, digits, '.', '_' and '-' only")
    if args.release and args.allow_overlay_drift:
        parser.error("--release cannot be combined with --allow-overlay-drift")
    if args.release and args.no_ios:
        parser.error("--release includes the iPhoneOS libraries; it cannot be combined with --no-ios")

    overlay = subprocess.run([sys.executable, str(ROOT / "tools/refresh_boot_overlay.py"), "--check"], cwd=ROOT,
                             capture_output=True, text=True)
    if overlay.returncode != 0 and not args.allow_overlay_drift:
        print(overlay.stdout + overlay.stderr, file=sys.stderr)
        raise SystemExit("local/ps4recomp-full does not match runtime/boot/p3d-boot.patch; commit the overlay first")
    stage_manifest = json.loads((gpu.STAGE / "ps4gpu-build.json").read_text())
    if sha256(gpu.STAGE / "libps4gpu_bundle.a") != stage_manifest["bundle_sha256"]:
        raise SystemExit("build/ps4gpu/stage does not match its manifest; rerun tools/build_ps4gpu.py build")

    work = OUT / "work"
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    tools = go_tools(work)
    launcher_binary = launcher(work)
    static_prefix, static_pins = macos_static_deps(args.jobs)
    freetype = macos_freetype(args.jobs)
    atrac9 = macos_libatrac9()

    app = OUT / f"{APP_NAME}.app"
    shutil.rmtree(app, ignore_errors=True)
    contents = app / "Contents"
    resources = contents / "Resources"
    toolchain = resources / "toolchain"
    copy(launcher_binary, contents / "MacOS" / EXECUTABLE)
    run(["plutil", "-convert", "xml1", "-o", contents / "Info.plist", LAUNCHER / "Info.plist"])
    pictures = work / "pictures"
    pictures.mkdir()
    macos_dmg.draw(pictures)
    copy(pictures / "AppIcon.icns", resources / "AppIcon.icns")
    for key, value in (("CFBundleShortVersionString", args.version), ("CFBundleVersion", args.build_number)):
        run(["plutil", "-replace", key, "-string", value, contents / "Info.plist"])
    (contents / "PkgInfo").write_text("APPL????")
    copy(tools["builder"], resources / "builder/recomp-builder")
    copy(tools["translator"], toolchain / "bin/ps4-recomp")
    shutil.copytree(full.SOURCE / "pkg/runtime", toolchain / "pkg/runtime",
                    ignore=shutil.ignore_patterns("*.o", "*.d", ".DS_Store", "*_test.go"))
    for header in sorted((full.SOURCE / "3rdparty/libatrac9/C/src").glob("*.h")):
        copy(header, toolchain / "3rdparty/libatrac9/C/src" / header.name)
    copy(atrac9, toolchain / "3rdparty/libatrac9/libatrac9.a")
    for header in sorted((full.SOURCE / "3rdparty/minimp3").glob("*.h")):
        copy(header, toolchain / "3rdparty/minimp3" / header.name)
    for header in sorted((ROOT / "runtime/gpu/ps4gpu").glob("*.h")):
        copy(header, toolchain / "macos/include/ps4gpu" / header.name)
    shutil.copytree(freetype / "include", toolchain / "macos/freetype/include")
    copy(freetype / "lib/libfreetype.a", toolchain / "macos/freetype/lib/libfreetype.a")
    merged = toolchain / "macos/lib/libps4gpu_app.a"
    merged.parent.mkdir(parents=True, exist_ok=True)
    run(["libtool", "-static", "-D", "-no_warning_for_no_symbols", "-o", merged, gpu.STAGE / "libps4gpu_bundle.a",
         *sorted((static_prefix / "lib").glob("*.a"))], log=work / "libtool.log")
    run(["strip", "-S", merged])  # debug info only (it names the build machine's folders); symbols stay
    for name in ("libvulkan.1.dylib", "libvulkan_kosmickrisp.dylib", "kosmickrisp_mesa_icd.json"):
        copy(gpu.STAGE / name, toolchain / "macos/gpu" / name)
    run(["install_name_tool", "-id", "@rpath/libvulkan.1.dylib", toolchain / "macos/gpu/libvulkan.1.dylib"])

    ios = None
    if not args.no_ios and (IOS_GPU_STAGE / "ps4gpu-build.json").exists():
        # Game-independent iPhoneOS libraries, cached where tools/ios_build.py builds them (reused when present).
        ios_build.build_libatrac9("iphoneos", args.jobs, work)
        ios_build.build_freetype("iphoneos", args.jobs, work)
    ios_inputs = [IOS_GPU_STAGE / "ps4gpu-build.json", IOS_CACHE / "libatrac9/libatrac9.a", IOS_CACHE / "freetype/lib/libfreetype.a"]
    if not args.no_ios and all(path.exists() for path in ios_inputs):
        ios = json.loads(ios_inputs[0].read_text())
        if sha256(IOS_GPU_STAGE / "libps4gpu_bundle.a") != ios["bundle_sha256"]:
            raise SystemExit("build/ps4gpu-ios/stage does not match its manifest; rerun build_ps4gpu.py build-ios")
        copy(IOS_GPU_STAGE / "libps4gpu_bundle.a", toolchain / "ios/lib/libps4gpu_bundle.a")
        run(["strip", "-S", toolchain / "ios/lib/libps4gpu_bundle.a"])
        copy(IOS_CACHE / "libatrac9/libatrac9.a", toolchain / "ios/lib/libatrac9.a")
        shutil.copytree(IOS_CACHE / "freetype/include", toolchain / "ios/freetype/include")
        copy(IOS_CACHE / "freetype/lib/libfreetype.a", toolchain / "ios/freetype/lib/libfreetype.a")
        copy(IOS_GPU_STAGE / "libvulkan_kosmickrisp.dylib", toolchain / "ios/Frameworks/libvulkan_kosmickrisp.dylib")
        copy(ios_build.IOS / "Info.plist", toolchain / "ios/Info.plist")
        copy(ios_build.IOS / "ps4recomp.entitlements", toolchain / "ios/ps4recomp.entitlements")
    elif args.release:
        raise SystemExit("--release: the iPhoneOS libraries are not staged (run tools/build_ps4gpu.py build-ios)")
    elif not args.no_ios:
        print("warning: iPhoneOS libraries are not staged; the app is packaged without iOS support "
              "(tools/build_ps4gpu.py build-ios stages them)", file=sys.stderr)

    for game_profile in game_profiles.PROFILES:
        hooks = json.loads(game_profile.hooks.read_text())
        profile_dir = resources / "profiles" / game_profile.key  # no title id in file names
        copy(game_profile.hooks, profile_dir / "hooks.json")
        grafts = {}
        for other in game_profiles.PROFILES:
            if other is not game_profile:
                grafts[other.title_id] = f"graft-{other.key}.json"
                copy(game_profiles.graft(other, game_profile), profile_dir / grafts[other.title_id])
        four, persona4 = game_profiles.PERSONA4, ""
        if game_profiles.graft(four, game_profile).is_file():  # its songs, so far in P3D only
            grafts[four.title_id] = f"graft-{four.key}.json"
            copy(game_profiles.graft(four, game_profile), profile_dir / grafts[four.title_id])
            copy(four.hooks, profile_dir / "persona4-hooks.json")
            persona4 = four.title_id
        profile = dict(PROFILES[game_profile.key], grafts=grafts, persona4_title_id=persona4, persona4_hooks="persona4-hooks.json" if persona4 else "",
                       title_id=game_profile.title_id, hooks="hooks.json", optimization="2",
                       prepared_elf_sha256=hooks["executable_sha256"],
                       supported_note=f"This app supports {game_profile.title_id} version 01.00 (prepared executable "
                                      f"SHA-256 {hooks['executable_sha256'][:16]}...).")
        (profile_dir / "profile.json").write_text(json.dumps(profile, indent=2) + "\n")
    project_revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    missing_licenses = licenses(resources / "licenses", project_revision)
    if missing_licenses and args.release:
        raise SystemExit("--release: license texts not found for: " + ", ".join(missing_licenses))

    revisions = {"project": project_revision,
                 "ps4recomp": "63510f6384ba362af89491900f631172483b5eea",
                 "overlay_sha256": sha256(ROOT / "runtime/boot/p3d-boot.patch"),
                 "shadps4": gpu.SHADPS4[2], "shadps4_patch_sha256": stage_manifest["patch_sha256"],
                 "kosmickrisp": stage_manifest["kosmickrisp"]}
    manifest = {"toolchain_id": tree_id([toolchain, resources / "profiles", resources / "builder"], resources),
                "macos_target": MACOS_TARGET, "ios_target": ios_build.PLATFORMS["iphoneos"][2], "ios": ios is not None,
                "macos_gpu_link": ["@toolchain/macos/lib/libps4gpu_app.a", "-lc++"],
                "ios_gpu_link": ["@toolchain/ios/lib/libps4gpu_bundle.a", "-lc++", "-framework", "CoreFoundation"],
                "revisions": revisions, "static_deps": static_pins, "freetype": ios_build.FREETYPE[0]}
    (toolchain / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")

    nested = sorted(path for path in resources.rglob("*") if path.is_file() and mach_o(path))
    for path in nested:
        run(["codesign", "--force", "--sign", "-", "--timestamp=none", path])
    run(["codesign", "--force", "--sign", "-", "--timestamp=none", app])
    run(["codesign", "--verify", "--deep", "--strict", app])

    scan = [tools["scan"], "--bundle", app]
    game = args.game.resolve()
    if (game / "eboot.bin").exists():
        scan += ["--game", game]
    image = newest_guest_image()
    if image:
        scan += ["--reference", image]
    result = subprocess.run([str(part) for part in scan], capture_output=True, text=True)
    (OUT / "bundle-scan.json").write_text(result.stdout)
    report = json.loads(result.stdout) if result.stdout.strip() else {"ok": False, "error": result.stderr}
    if not report.get("ok"):
        print(result.stdout[-4000:], result.stderr, file=sys.stderr)
        raise SystemExit(f"bundle-scan found game-derived content; see {OUT / 'bundle-scan.json'}")

    archive = OUT / f"{EXECUTABLE}-{args.version}{'-' + args.label if args.label else ''}-macos-arm64.dmg"
    macos_dmg.make_dmg(app, archive, APP_NAME, pictures)
    size = sum(path.stat().st_size for path in app.rglob("*") if path.is_file())
    package = {"app": str(app.relative_to(ROOT)), "version": args.version, "build_number": args.build_number,
               "app_bytes": size, "dmg": str(archive.relative_to(ROOT)), "dmg_bytes": archive.stat().st_size,
               "dmg_sha256": sha256(archive), "toolchain": manifest, "ios": ios is not None,
               "missing_licenses": missing_licenses,
               "scan": {key: report[key] for key in ("files", "bytes", "reference_sources", "reference_windows",
                                                      "game_strings_checked", "warnings")}}
    (OUT / "package.json").write_text(json.dumps(package, indent=2) + "\n")
    print(f"Packaged {app} ({size / 1e6:.0f} MB; dmg {archive.stat().st_size / 1e6:.0f} MB); iOS support: "
          f"{'yes' if ios else 'no'}; scan: no game content ({len(report.get('warnings', []))} scan warnings)")
    if missing_licenses:
        print("warning: license texts not found for: " + ", ".join(missing_licenses), file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
