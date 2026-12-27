"""Build the full P3D translation as an iOS app (docs/decisions/0005-ios-port.md).

Stages, each a separate result (the summary names the last one reached):
  translate   the same patched translator and generated C as tools/full_boot_build.py
  deps        iOS static libraries the runtime links (libatrac9 from the translator checkout,
              FreeType from its pinned source tarball), cached under build/ios/<sdk>/.
              the default --gpu-backend shadps4 (iphoneos only) also needs `tools/build_ps4gpu.py
              build-ios`: libps4gpu and the KosmicKrisp driver staged in build/ps4gpu-ios/stage.
              --gpu-backend metal-compute (decision 0003, a slow boot diagnostic) also builds for the
              simulator
  compile     generated code and runtime for the chosen SDK
  link        ps4_app (Mach-O platform checked with vtool)
  app         <output>/<Name>.app with Info.plist; with the shadps4 backend the KosmicKrisp
              driver in <Name>.app/Frameworks (no Vulkan loader, decision 0005); the guest memory
              image guest_image.bin inside the app, as in the IPA the macOS app builds (decision 0010)
  ipa         iphoneos only: ad-hoc signatures (nested code first, the app with the entitlements
              file), a check of every Mach-O in the bundle (platform, dependencies, signature),
              Payload zip

The outputs are game-derived (the IPA contains translated game code and the guest memory image) and
stay under generated/ios/. Nothing is installed or launched.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_ps4gpu as gpu  # noqa: E402  (remap flags for the libraries this builds)
import full_boot_build as full  # noqa: E402  (shared translator and build.ninja steps)
import ps4_game_assets as game_assets  # noqa: E402  (title and icon from the game folder)

ROOT = full.ROOT
IOS = ROOT / "apps/ios"
CACHE = ROOT / "build/ios"
MIN_OS = "26.0"  # Metal 4 (KosmicKrisp) needs iOS 26; see the decision record
# Every Mach-O in the app must be linked against at least this SDK: iPhone Duo shows apps built with an older
# SDK at a compatibility size (an iPhone aspect ratio, letterboxed); the 27.1 SDK gives the whole display and
# the reserved-region API the host uses (docs/dev/ios-app-internals.md, iPhone Duo).
MIN_SDK = "27.1"
FREETYPE = ("2.14.3", "https://downloads.sourceforge.net/project/freetype/freetype2/2.14.3/freetype-2.14.3.tar.xz",
            "36bc4f1cc413335368ee656c42afca65c5a3987e8768cc28cf11ba775e785a5f")
FRAMEWORKS = ("Metal", "UIKit", "Foundation", "CoreGraphics", "ImageIO", "AVFoundation", "QuartzCore",
              "GameController", "AudioToolbox", "VideoToolbox", "CoreMedia", "CoreVideo")
GPU_STAGE = ROOT / "build/ps4gpu-ios/stage"  # tools/build_ps4gpu.py build-ios
DRIVER = "libvulkan_kosmickrisp.dylib"
PLATFORMS = {"iphoneos": ("IOS", "iPhoneOS", f"arm64-apple-ios{MIN_OS}"),
             "iphonesimulator": ("IOSSIMULATOR", "iPhoneSimulator", f"arm64-apple-ios{MIN_OS}-simulator")}


def sdk_path(sdk: str) -> str:
    return subprocess.check_output(["xcrun", "--sdk", sdk, "--show-sdk-path"], text=True).strip()


def target_flags(sdk: str) -> list[str]:
    return ["-target", PLATFORMS[sdk][2], "-isysroot", sdk_path(sdk)]


def build_libatrac9(sdk: str, jobs: int, log_dir: Path) -> Path:
    out = CACHE / sdk / "libatrac9"
    library = out / "libatrac9.a"
    if library.exists():
        return library
    sources = sorted((full.SOURCE / "3rdparty/libatrac9/C/src").glob("*.c"))
    if not sources:
        raise ValueError("libatrac9 sources are missing in the translator checkout")
    out.mkdir(parents=True, exist_ok=True)
    lines = ["rule cc", f"  command = clang {' '.join(target_flags(sdk) + gpu.remap_flags())} -O2 -std=c99 -c $in -o $out",
             ""]
    objects = []
    for source in sources:
        objects.append(f"{source.stem}.o")
        lines.append(f"build {source.stem}.o: cc {source}")
    lines += ["rule ar", "  command = libtool -static -o $out $in", f"build libatrac9.a: ar {' '.join(objects)}", ""]
    (out / "build.ninja").write_text("\n".join(lines))
    full.execute(["ninja", "-C", str(out), "-j", str(jobs)], ROOT, log_dir / "deps-libatrac9.log", None)
    return library


def build_freetype(sdk: str, jobs: int, log_dir: Path) -> Path:
    """FreeType without optional codecs (PNG, bzip2, HarfBuzz, Brotli; its own zlib). Returns the prefix."""
    prefix = CACHE / sdk / "freetype"
    if (prefix / "lib/libfreetype.a").exists():
        return prefix
    version, url, sha256 = FREETYPE
    archive = CACHE / "src" / f"freetype-{version}.tar.xz"
    archive.parent.mkdir(parents=True, exist_ok=True)
    if not archive.exists():
        full.execute(["curl", "-fL", "--retry", "2", "-o", str(archive), url], ROOT,
                     log_dir / "deps-freetype-download.log", None)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != sha256:
        raise ValueError(f"{archive} does not have the pinned SHA-256; remove it deliberately")
    source = CACHE / "src" / f"freetype-{version}"
    if not source.exists():
        full.execute(["tar", "-xf", str(archive), "-C", str(archive.parent)], ROOT,
                     log_dir / "deps-freetype-extract.log", None)
    work = CACHE / sdk / "freetype-build"
    full.execute(["cmake", "-S", str(source), "-B", str(work), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                  "-DCMAKE_SYSTEM_NAME=iOS", f"-DCMAKE_OSX_SYSROOT={sdk}", "-DCMAKE_OSX_ARCHITECTURES=arm64",
                  f"-DCMAKE_OSX_DEPLOYMENT_TARGET={MIN_OS}", "-DBUILD_SHARED_LIBS=OFF",
                  "-DFT_DISABLE_PNG=ON", "-DFT_DISABLE_BZIP2=ON", "-DFT_DISABLE_HARFBUZZ=ON",
                  "-DFT_DISABLE_BROTLI=ON", "-DFT_DISABLE_ZLIB=ON", f"-DCMAKE_INSTALL_PREFIX={prefix}",
                  *(f"-D{key}={value}" for key, value in gpu.cmake_remap().items())],
                 ROOT, log_dir / "deps-freetype-configure.log", None)
    full.execute(["cmake", "--build", str(work), "--target", "install", "-j", str(jobs)], ROOT,
                 log_dir / "deps-freetype-build.log", None)
    return prefix


def gpu_stage() -> dict:
    """The staged iPhoneOS libps4gpu build, checked against the files it describes."""
    path = GPU_STAGE / "ps4gpu-build.json"
    if not path.exists():
        raise ValueError("the shadps4 backend needs `python3 tools/build_ps4gpu.py build-ios` first")
    stage = json.loads(path.read_text())
    bundle = Path(stage["link"][0])
    if stage.get("platform") != "iphoneos" or not bundle.is_file() or \
            hashlib.sha256(bundle.read_bytes()).hexdigest() != stage["bundle_sha256"] or \
            hashlib.sha256((GPU_STAGE / DRIVER).read_bytes()).hexdigest() != stage["kosmickrisp"]["dylib_sha256"]:
        raise ValueError(f"{path} does not describe the staged iPhoneOS libraries; rerun build-ios")
    return stage


def ios_ninja(text: str, sdk: str, atrac9: Path, freetype: Path, gpu: dict | None) -> str:
    """Rewrites the translator's macOS build.ninja for an iOS SDK; `gpu` is the staged libps4gpu
    build for the shadPS4 backend."""
    flags = " ".join(target_flags(sdk))
    if "-target arm64-apple-darwin -mcpu=apple-m1" not in text or "ldflags = " not in text:
        raise ValueError("build.ninja does not look like the translator's macOS output")
    text = text.replace("-target arm64-apple-darwin -mcpu=apple-m1", flags)
    text = text.replace("-target arm64-apple-darwin", flags)
    out = []
    for line in text.splitlines():
        if line.startswith("cflags = ") or line.startswith("  cflags = "):
            # Keep the Mac checkout path out of __FILE__ and debug info; the path prefix is the repo root.
            line = re.sub(r" -I/opt/homebrew\S*", "", line) + f" -I{freetype}/include/freetype2 -ffile-prefix-map={ROOT}=."
            if gpu:
                line += f" -DPS4_GPU_BACKEND_SHADPS4=1 -I{gpu['include']}"
        elif line.startswith("ldflags = "):
            line = re.sub(r" -L/opt/homebrew\S*| -lfreetype| \S*/libatrac9\.a| -framework \S+", "", line)
            line += "".join(f" -framework {name}" for name in FRAMEWORKS)
            line += f" {atrac9} {freetype}/lib/libfreetype.a -Wl,-rpath,@executable_path/Frameworks"
            if gpu:
                line += " " + " ".join(gpu["link"])
        elif gpu and line.startswith("build ps4_app: link_bin "):
            line += f" | {gpu['link'][0]}"
        out.append(line)
    text = "\n".join(out) + "\n"
    if "/opt/homebrew" in text:
        raise ValueError("the iOS build.ninja still refers to Homebrew (macOS) files")
    return text


def version_tuple(text: str) -> tuple[int, ...]:
    return tuple(int(part) for part in text.split("."))


def build_versions(build: str) -> tuple[str, str]:
    """minos and sdk of the one LC_BUILD_VERSION in `vtool -show-build` output."""
    minos, sdks = re.findall(r"^\s*minos (\S+)$", build, flags=re.M), re.findall(r"^\s*sdk (\S+)$", build, flags=re.M)
    if len(minos) != 1 or len(sdks) != 1:
        raise ValueError(f"expected one LC_BUILD_VERSION with minos and sdk:\n{build}")
    return minos[0], sdks[0]


def check_platform(binary: Path, sdk: str) -> str:
    """The Mach-O must be arm64 for the chosen platform, not merely arm64, with the deployment target
    MIN_OS and an SDK of at least MIN_SDK."""
    build = subprocess.check_output(["xcrun", "vtool", "-show-build", str(binary)], text=True)
    archs = subprocess.check_output(["lipo", "-archs", str(binary)], text=True).split()
    if archs != ["arm64"] or f"platform {PLATFORMS[sdk][0]}" not in build:
        raise ValueError(f"{binary} is not an arm64 {PLATFORMS[sdk][0]} Mach-O:\n{build}")
    minos, linked = build_versions(build)
    if minos != MIN_OS:
        raise ValueError(f"{binary} has the deployment target {minos}, not {MIN_OS}")
    if version_tuple(linked) < version_tuple(MIN_SDK):
        raise ValueError(f"{binary} was linked against the iOS {linked} SDK; iPhone Duo needs {MIN_SDK} or newer "
                         f"(rebuild it with Xcode {MIN_SDK} or newer)")
    return build


def mach_o_files(app: Path) -> list[Path]:
    """Every Mach-O in the bundle, found by magic number, not by name."""
    magics = {b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"}
    found = []
    for path in sorted(app.rglob("*")):
        if path.is_file() and not path.is_symlink():
            with path.open("rb") as stream:
                if stream.read(4) in magics:
                    found.append(path)
    return found


def check_bundle(app: Path, sdk: str, signed: bool) -> list[dict]:
    """Every Mach-O in the app must be arm64 for the platform and depend only on system libraries
    or on code inside the bundle; with `signed`, each must carry a valid signature."""
    files = mach_o_files(app)
    inside = {f"@rpath/{path.name}" for path in files} | {f"@executable_path/Frameworks/{path.name}" for path in files}
    report = []
    for path in files:
        minos, linked = build_versions(check_platform(path, sdk))
        lines = subprocess.check_output(["otool", "-L", str(path)], text=True).splitlines()[1:]
        libraries = [line.split(" (compatibility")[0].strip() for line in lines]
        foreign = [name for name in libraries
                   if not name.startswith(("/usr/lib/", "/System/Library/")) and name not in inside]
        if foreign:
            raise ValueError(f"{path} depends on libraries outside the system and the bundle: {foreign}")
        entry = {"file": str(path.relative_to(app)), "platform": PLATFORMS[sdk][0], "minos": minos, "sdk": linked,
                 "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
                 "bundled_dependencies": [name for name in libraries if name in inside
                                          and name != f"@rpath/{path.name}"]}
        if signed:
            subprocess.run(["codesign", "--verify", "--strict", str(path)], check=True, capture_output=True)
            details = subprocess.run(["codesign", "-dv", str(path)], check=True, capture_output=True, text=True).stderr
            if "Signature=adhoc" not in details:
                raise ValueError(f"{path} is not ad-hoc signed:\n{details}")
            entry["signature"] = "ad-hoc"
        report.append(entry)
    if signed:
        subprocess.run(["codesign", "--verify", "--deep", "--strict", str(app)], check=True, capture_output=True)
    return report


def game_identity(app_dir: Path) -> dict:
    """Title and icon from the game folder; hashes only are recorded, never the game files."""
    sfo, icon = game_assets.param_sfo(app_dir), game_assets.icon_file(app_dir)
    game = {"title": game_assets.game_title(app_dir), "title_id": game_assets.psf_string(sfo, "TITLE_ID"),
            "title_sha256": None, "icon": None, "icon_sha256": None,
            "icon_files": []}
    if sfo.is_file():
        game["title_sha256"] = hashlib.sha256(sfo.read_bytes()).hexdigest()
    if icon.is_file():
        game["icon"] = icon
        game["icon_sha256"] = hashlib.sha256(icon.read_bytes()).hexdigest()
    return game


# Loose PNGs in the bundle, declared by base name in CFBundleIcons (no asset catalog).
ICON_FILES = (("AppIcon60x60@2x.png", 120), ("AppIcon60x60@3x.png", 180),
              ("AppIcon76x76@2x~ipad.png", 152), ("AppIcon83.5x83.5@2x~ipad.png", 167))


def write_app_icons(app: Path, icon: Path, game: dict) -> dict:
    """Scale the game's icon0.png into the bundle; returns the CFBundleIcons value."""
    for file_name, pixels in ICON_FILES:
        subprocess.run(["sips", "-s", "format", "png", "-z", str(pixels), str(pixels), str(icon),
                        "--out", str(app / file_name)], check=True, capture_output=True)
    game["icon_files"] = [file_name for file_name, _ in ICON_FILES]
    iphone = {"CFBundlePrimaryIcon": {"CFBundleIconFiles": ["AppIcon60x60"]}}
    ipad = {"CFBundlePrimaryIcon": {"CFBundleIconFiles": ["AppIcon60x60", "AppIcon76x76", "AppIcon83.5x83.5"]}}
    return {"CFBundleIcons": iphone, "CFBundleIcons~ipad": ipad}


def make_app(output: Path, binary: Path, name: str, bundle_id: str, sdk: str, gpu: dict | None,
             game: dict, pipelines: Path | None = None) -> Path:
    app = output / f"{name}.app"
    app.mkdir()
    shutil.copy2(binary, app / "ps4_app")
    if gpu:
        # The Vulkan driver, loaded by path through vk_icdGetInstanceProcAddr (no loader, no ICD file).
        frameworks = app / "Frameworks"
        frameworks.mkdir()
        shutil.copy2(GPU_STAGE / DRIVER, frameworks / DRIVER)
        if gpu["kosmickrisp"]["bundle_path"] != f"Frameworks/{DRIVER}":
            raise ValueError("the staged libps4gpu expects the driver at another bundle path")
    info = plistlib.loads((IOS / "Info.plist").read_bytes())
    info["CFBundleIdentifier"] = bundle_id
    info["CFBundleName"] = game["title"]
    info["CFBundleDisplayName"] = game["title"]
    # The setup screen checks chosen game folders against it (ps4_ios_setup.m).
    info["PS4RecompTitleID"] = game["title_id"]
    if game["icon"]:
        info.update(write_app_icons(app, game["icon"], game))
    else:
        print("warning: no sce_sys/icon0.png in the game folder; the app is built without an icon",
              file=sys.stderr)
    info["CFBundleSupportedPlatforms"] = [PLATFORMS[sdk][1]]
    info["DTPlatformName"] = sdk
    # The SDK the app is built with, as Xcode records it (the system itself reads the Mach-O's LC_BUILD_VERSION).
    version = subprocess.check_output(["xcrun", "--sdk", sdk, "--show-sdk-version"], text=True).strip()
    build = subprocess.check_output(["xcrun", "--sdk", sdk, "--show-sdk-build-version"], text=True).strip()
    info.update({"DTSDKName": f"{sdk}{version}", "DTSDKBuild": build, "DTPlatformVersion": version,
                 "DTPlatformBuild": build})
    (app / "Info.plist").write_bytes(plistlib.dumps(info, fmt=plistlib.FMT_BINARY))
    (app / "PkgInfo").write_text("APPL????")
    # The settings menu's Licenses and credits page (ps4_ios_settings.m) shows these.
    for notice in ("LICENSE", "THIRD_PARTY_NOTICES.md"):
        shutil.copy2(ROOT / notice, app / notice)
    # The guest memory image must match the translated code exactly, so it travels inside the app, as in
    # the personal IPA the macOS app builds (decision 0010 section 6; recomp-builder build-ios). The iOS host
    # finds it in the bundle's resource path; a copy in the app's Documents folder takes precedence
    # (tools/ios_device_run.py --guest-image, for development).
    shutil.copy2(output / "src/guest_image.bin", app / "guest_image.bin")
    if pipelines:  # shaders and pipelines met on another device (docs/dev/pipeline-cache.md)
        shutil.copy2(pipelines, app / "pipelines.bin")
    return app


def make_ipa(output: Path, app: Path, log_dir: Path) -> Path:
    """Ad-hoc ("unsigned") IPA: a re-signer such as SideStore replaces the signature and keeps the
    entitlements the account allows."""
    for index, nested in enumerate(path for path in mach_o_files(app) if path != app / "ps4_app"):
        full.execute(["codesign", "--force", "--sign", "-", "--timestamp=none", str(nested)], ROOT,
                     log_dir / f"codesign-nested-{index}.log", None)
    full.execute(["codesign", "--force", "--sign", "-", "--entitlements", str(IOS / "ps4recomp.entitlements"),
                  "--timestamp=none", str(app)], ROOT, log_dir / "codesign.log", None)
    ipa = output / f"{app.stem}.ipa"
    with zipfile.ZipFile(ipa, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(app.rglob("*")):
            if path.is_file():
                archive.write(path, Path("Payload") / path.relative_to(output))
    return ipa


def neutral_app_root(main_c: Path, host_app_dir: Path) -> None:
    """The translator embeds the host game folder as the VFS hint in main.c. An iOS binary must not
    carry it: the device or simulator host supplies PS4_APP_DIR at run time, so the hint becomes the
    NULL form the emitter already writes for an empty app dir. The translator still read the real
    folder for companion modules and assets; only the emitted literal changes."""
    text = main_c.read_text()
    literal = re.compile(r'ps4_vfs_init\("[^"\n]*"\);')
    if len(literal.findall(text)) != 1:
        raise ValueError(f"expected one ps4_vfs_init(\"...\") in {main_c}")
    text = literal.sub("ps4_vfs_init(NULL);", text)
    if str(host_app_dir) in text:
        raise ValueError(f"host app dir still embedded in {main_c}")
    main_c.write_text(text)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, required=True, help="fresh directory under generated/ios/")
    parser.add_argument("--sdk", choices=tuple(PLATFORMS), default="iphoneos")
    parser.add_argument("--opt", choices=("0", "1", "2"), default="2")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--hooks", type=Path, help="default: the profile of the game folder's title")
    parser.add_argument("--gpu-backend", choices=("metal-compute", "shadps4"), default="shadps4",
                        help="shadps4 (default: decision 0004 on KosmicKrisp, the playable build; iphoneos only, "
                             "after `tools/build_ps4gpu.py build-ios`) or metal-compute (decision 0003, slow: "
                             "a boot diagnostic, also for the simulator)")
    parser.add_argument("--name", default="P3DRecomp", help="app bundle name")
    parser.add_argument("--bundle-id", default="com.personadancing.recomp.p3d")
    parser.add_argument("--game", type=Path,
                        help="your extracted, decrypted game folder (eboot.bin and sce_sys/param.sfo), as for "
                             "full_boot_build.py --game; default: the intake layout under local/p3d/intake-1")
    parser.add_argument("--other-game", type=Path, help="folder of the other game, as for full_boot_build.py")
    parser.add_argument("--persona4", type=Path, help="folder of Persona 4: Dancing All Night, as for full_boot_build.py")
    parser.add_argument("--pipelines", type=Path, metavar="FILE",
                        help="pipelines.bin of the same game from this Mac (docs/dev/pipeline-cache.md): the "
                             "iPhone then builds its shaders while the game starts, from the first song on")
    parser.add_argument("--app-dir", type=Path,
                        help="extracted game folder for the title and icon (default: --game, $PS4_APP_DIR or the "
                             "CUSA12636 folder used by full_boot_build)")
    args = parser.parse_args()
    stage = "start"
    try:
        output = args.output.resolve()
        if not output.is_relative_to(ROOT / "generated/ios") or output.exists():
            raise ValueError("Choose a fresh generated/ios/ build output")
        if args.pipelines and not args.pipelines.is_file():
            raise ValueError(f"{args.pipelines} is not a file")
        gpu = None
        if args.gpu_backend == "shadps4":
            if args.sdk != "iphoneos":
                raise ValueError("the shadps4 backend needs Metal 4 (KosmicKrisp), which the iOS "
                                 "simulator SDK does not have; use --sdk iphoneos, or --gpu-backend "
                                 "metal-compute for a simulator build")
            gpu = gpu_stage()
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", args.name) or not re.fullmatch(r"[A-Za-z0-9.-]+", args.bundle_id):
            raise ValueError("bad --name or --bundle-id")
        environment = full.go_environment()
        source = output / "src"
        source.mkdir(parents=True)
        elf, game_dir, prepared, hooks = full.ELF, full.APP_DIR, None, args.hooks or full.DEFAULT_HOOKS
        if args.game:
            game_dir = args.game.resolve()
            elf, prepared = full.prepare_game(game_dir, output / "input", args.hooks)
            hooks = Path(prepared["hooks"])
        other = full.prepare_other_game(args.other_game, output / "input/other", hooks) if args.other_game else None
        if args.persona4:
            other = [*(other or []), *full.prepare_persona4(args.persona4, output / "input/persona4", hooks)]
        command = full.translate(source, args.opt, hooks, environment, elf, game_dir, other)
        neutral_app_root(source / "main.c", game_dir)
        stage = "translate"
        atrac9 = build_libatrac9(args.sdk, args.jobs, output)
        freetype = build_freetype(args.sdk, args.jobs, output)
        stage = "deps"
        ninja = source / "build.ninja"
        text = ios_ninja(full.tune_ninja(ninja.read_text(), args.opt, None), args.sdk, atrac9, freetype, gpu)
        if not gpu:  # the app's screens use ui_theme.h with either backend; libps4gpu's include brings it
            text = re.sub(r"(?m)^(\s*cflags = .*)$", lambda m: f"{m[1]} -I{ROOT}/runtime/gpu/ps4gpu", text)
        ninja.write_text(text)
        manifest = full.provenance(command, args.opt, None, args.gpu_backend, hooks)
        manifest.update({"sdk": args.sdk, "sdk_version": subprocess.check_output(
                             ["xcrun", "--sdk", args.sdk, "--show-sdk-version"], text=True).strip(),
                         "target": PLATFORMS[args.sdk][2], "bundle_id": args.bundle_id,
                         "freetype": {"version": FREETYPE[0], "sha256": FREETYPE[2]}})
        if prepared:
            manifest["prepared_input"] = prepared
        if gpu:
            manifest["ps4gpu_build"] = gpu
        objects = re.findall(r"^build (\S+\.o):", ninja.read_text(), flags=re.M)
        full.execute(["ninja", "-C", str(source), "-j", str(args.jobs), "-k", "0", *objects],
                     ROOT, output / "compile.log", environment)
        stage = "compile"
        full.execute(["ninja", "-C", str(source), "ps4_app"], ROOT, output / "link.log", environment)
        manifest["mach_o_build"] = check_platform(source / "ps4_app", args.sdk)
        manifest["ps4_app_sha256"] = hashlib.sha256((source / "ps4_app").read_bytes()).hexdigest()
        stage = "link"
        app_dir = (args.app_dir or args.game or Path(os.environ.get("PS4_APP_DIR") or full.APP_DIR)).resolve()
        game = game_identity(app_dir)
        app = make_app(output, source / "ps4_app", args.name, args.bundle_id, args.sdk, gpu, game, args.pipelines)
        manifest["game_assets"] = {key: value for key, value in game.items() if key != "icon"}
        manifest["bundle_mach_o"] = check_bundle(app, args.sdk, signed=False)
        stage = "app"
        if args.sdk == "iphoneos":
            ipa = make_ipa(output, app, output)
            manifest["bundle_mach_o"] = check_bundle(app, args.sdk, signed=True)
            manifest["ipa"] = {"file": ipa.name, "bytes": ipa.stat().st_size,
                               "sha256": hashlib.sha256(ipa.read_bytes()).hexdigest(), "signature": "ad-hoc"}
            stage = "ipa"
        manifest["stage_reached"] = stage
        (output / "build-provenance.json").write_text(json.dumps(manifest, indent=2) + "\n")
        print(f"iOS build ({args.sdk}, {args.gpu_backend}) reached stage '{stage}': {output}")
        return 0
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print(f"iOS build failed after stage '{stage}': {error}; inspect the logs in the output", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
