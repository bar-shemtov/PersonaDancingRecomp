#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Package the game-free Linux launcher as an AppImage (docs/decisions/0012-linux-appimage.md).

  python3 tools/package_linux_app.py kit [--jobs N]
  python3 tools/package_linux_app.py appimage --version X.Y.Z [--label L] [--jobs N]

`kit` builds, from pinned sources, everything the player's PC needs to build the game except a C
compiler, into build/linux-app/root (a checkout-shaped tree: tools/, runtime/, kit/):

  kit/bin/ninja                    Ninja
  kit/translator/                  ps4-recomp (pinned PS4Recomp + runtime/boot/p3d-boot.patch) and pkg/runtime
  kit/lib/libps4gpu.so             the GPU library with fmt, xxHash, Abseil and libstdc++ linked in; C API only
  kit/lib/libSDL3.so.0             SDL3 (X11, Wayland, PulseAudio (also PipeWire's), ALSA loaded at run time)
  kit/static/*.a, kit/include/     FFmpeg (H.264 decoder only), OpenSSL libcrypto, FreeType: static, PIC
  kit/codecs/                      libatrac9 and minimp3 sources (PS4Recomp's pins)
  kit/python/                      python-build-standalone CPython for the tools
  kit/kit.json                     versions, pins, hashes
  bin/persona-dancing-launcher     the launcher (apps/linux-launcher)

`deps` installs the build image's development packages (DNF_PACKAGES); `check APPIMAGE` unpacks and checks a
result (no game-like names, glibc <= 2.28, exports, the launcher's screens drawn offscreen). `appimage` runs `kit` and packs build/linux-app/root into
build/linux-app/PersonaDancingRecomp-<version>[-<label>]-linux-x86_64.AppImage with appimagetool and the type2
runtime (both pinned). The release build runs in the pinned manylinux_2_28 image (glibc 2.28,
GCC 14) so the result runs on older distributions; elsewhere it works but needs that glibc or newer.
Downloads are cached in build/linux-app/downloads and checked against the SHA-256 below. Every step's
output is kept until its inputs change (a stamp per step), so a second run only redoes what changed.
"""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bootstrap  # noqa: E402  (pins only)
import build_ps4gpu as gpu  # noqa: E402  (pins and the shadPS4 export)
import ios_build  # noqa: E402  (FreeType pin)
import linux_build  # noqa: E402  (the translator build)

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/linux-app"
DOWNLOADS = OUT / "downloads"
WORK = OUT / "work"
PREFIX = OUT / "prefix"      # dependencies, as installed (static libraries, headers, host tools)
APP = OUT / "root"           # the AppImage's usr/share/persona-dancing-recomp
KIT = APP / "kit"
IMAGE = "quay.io/pypa/manylinux_2_28_x86_64@sha256:70ef1f19865cfe172f19bc340a8937d119f29a00822803ae3f1880a6e5ae4de7"
APP_ID = "io.github.personadancingrecomp.Launcher"

# name: (version, url, sha256). SDL, OpenSSL, python-build-standalone and Boost checked against the
# digests their projects publish (2026-12-19); FFmpeg and NASM publish signatures only (pinned from the
# official HTTPS downloads).
TARBALLS = {
    "SDL3": ("3.4.20", "https://github.com/libsdl-org/SDL/releases/download/release-3.4.20/SDL3-3.4.20.tar.gz",
             "f3bb06f55bed9557227a700af2ea62e49497ebdf58037732a731a5fb3ef8581f"),
    "ffmpeg": ("8.1.4", "https://ffmpeg.org/releases/ffmpeg-8.1.4.tar.xz",
               "8155bdaf6640bfcec206d543a152832d1737a225eb64edf7d9e4f912f0f04bac"),
    "openssl": ("3.5.10", "https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz",
                "809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03"),
    "nasm": ("2.16.03", "https://www.nasm.us/pub/nasm/releasebuilds/2.16.03/nasm-2.16.03.tar.xz",
             "1412a1c760bbd05db026b6c0d1657affd6631cd0a63cddb6f73cc6d4aa616148"),
    "boost": ("1.92.0", "https://archives.boost.io/release/1.92.0/source/boost_1_92_0.tar.bz2",
              "5c1d40cb8e19adbf740a4ec2da35b3e58f3f5804b1dce44deb53df72193cbc6c"),
    "freetype": ios_build.FREETYPE,
    "python": ("3.13.18+20261215",
               "https://github.com/astral-sh/python-build-standalone/releases/download/20261215/"
               "cpython-3.13.18%2B20261215-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz",
               "ff74eb4cbfedf13968cb04545b4626bbcd1c05bf976f7dbaa625cb5143ef44b7"),
    "go": ("1.27.2", "https://go.dev/dl/go1.27.2.linux-amd64.tar.gz",
           "ecbadb99091a3f46e31f5f934b068b1864eafa7995211b39eaddf76996045fe5"),
    "appimagetool": ("1.9.1", "https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage",
                     "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0"),
    "type2-runtime": ("20251108", "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64",
                      "2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d"),
}
# Build image packages (dnf, AlmaLinux 8): headers SDL3 loads at run time, and tools for OpenSSL and the GPU
# library's preparation.
DNF_PACKAGES = (
    "libX11-devel", "libXext-devel", "libXcursor-devel", "libXi-devel", "libXrandr-devel", "libXfixes-devel",
    "libXScrnSaver-devel", "libXtst-devel", "libxkbcommon-devel", "wayland-devel", "wayland-protocols-devel",
    "mesa-libEGL-devel", "pulseaudio-libs-devel", "alsa-lib-devel", "dbus-devel",
    "perl-IPC-Cmd", "perl-Time-Piece", "patch", "file", "xz", "bzip2")
# name: (url, commit). fmt, xxHash and Abseil are the macOS/iOS pins (build_ps4gpu.IOS_GIT_DEPS).
GIT = {
    **gpu.IOS_GIT_DEPS,
    "ninja": ("https://github.com/ninja-build/ninja.git", "3441b633c2fe2c494e958780ba0f4227b1327634"),  # v1.13.2
    "robin-map": ("https://github.com/Tessil/robin-map.git", "bd14e6830a1474fed9d2d03f5c3b0683d818d540"),  # v1.4.1
    "glslang": ("https://github.com/KhronosGroup/glslang.git", "d1af4663be4afac702c852479b233a93272165b9"),  # 16.7.0
}


def run(command, cwd=None, env=None, log=None):
    command = [str(part) for part in command]
    print("run:", shlex.join(command), flush=True)
    if log:
        with open(log, "w") as stream:
            result = subprocess.run(command, cwd=cwd, env=env, stdout=stream, stderr=subprocess.STDOUT)
        if result.returncode:
            tail = Path(log).read_text(errors="replace").splitlines()[-40:]
            print("\n".join(tail), file=sys.stderr)
            raise subprocess.CalledProcessError(result.returncode, command)
    else:
        subprocess.run(command, cwd=cwd, env=env, check=True)


def sha256(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def download(name: str) -> Path:
    version, url, digest = TARBALLS[name]
    target = DOWNLOADS / url.rsplit("/", 1)[1].replace("%2B", "+")
    if not target.exists() or sha256(target) != digest:
        DOWNLOADS.mkdir(parents=True, exist_ok=True)
        print(f"download: {name} {version}", flush=True)
        with tempfile.NamedTemporaryFile(dir=DOWNLOADS, delete=False) as temp:
            with urllib.request.urlopen(url, timeout=120) as response:
                shutil.copyfileobj(response, temp)
        actual = sha256(Path(temp.name))
        if actual != digest:
            Path(temp.name).unlink()
            raise ValueError(f"{name}: sha256 {actual} != pinned {digest}")
        os.replace(temp.name, target)
    return target


def extract(name: str) -> Path:
    """The source tree of a pinned tarball under work/src (extracted once)."""
    archive = download(name)
    folder = WORK / "src" / name
    stamp = folder / ".pinned"
    if not (stamp.exists() and stamp.read_text() == TARBALLS[name][2]):
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True)
        with tarfile.open(archive) as source:
            source.extractall(folder, filter="data")
        stamp.write_text(TARBALLS[name][2])
    entries = [p for p in folder.iterdir() if p.name != ".pinned"]
    return entries[0] if len(entries) == 1 and entries[0].is_dir() else folder


def checkout(name: str) -> Path:
    url, commit = GIT[name]
    return gpu.ensure_git(name, url, commit, WORK / "git")


class Step:
    """Skips a step whose recorded inputs are unchanged (work/stamps/<name>.json)."""

    def __init__(self, name: str, **inputs):
        self.name, self.inputs = name, json.dumps(inputs, sort_keys=True, default=str)
        self.stamp = WORK / "stamps" / f"{name}.json"

    def done(self) -> bool:
        if self.stamp.exists() and self.stamp.read_text() == self.inputs:
            print(f"step {self.name}: up to date", flush=True)
            return True
        print(f"step {self.name}", flush=True)
        return False

    def finish(self):
        self.stamp.parent.mkdir(parents=True, exist_ok=True)
        self.stamp.write_text(self.inputs)


def flags():
    """Compiler environment: position-independent code; C++ runtime linked into each product."""
    env = dict(os.environ)
    env["CFLAGS"] = "-O2 -fPIC"
    env["CXXFLAGS"] = "-O2 -fPIC"
    env["LDFLAGS"] = "-static-libstdc++ -static-libgcc"
    env["PATH"] = f"{PREFIX / 'bin'}:{env['PATH']}"
    env["PKG_CONFIG_PATH"] = str(PREFIX / "lib/pkgconfig")
    return env


def cmake(source: Path, name: str, defines: dict, jobs: int, target="install"):
    build = WORK / "build" / name
    shutil.rmtree(build, ignore_errors=True)
    args = ["cmake", "-S", source, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
            f"-DCMAKE_INSTALL_PREFIX={PREFIX}", "-DCMAKE_INSTALL_LIBDIR=lib",
            "-DCMAKE_POSITION_INDEPENDENT_CODE=ON", f"-DCMAKE_PREFIX_PATH={PREFIX}"]
    args += [f"-D{key}={value}" for key, value in defines.items()]
    run(args, env=flags(), log=WORK / f"{name}-configure.log")
    run(["cmake", "--build", build, "--target", target, "-j", jobs], env=flags(), log=WORK / f"{name}-build.log")
    return build


def autotools(source: Path, name: str, configure: list, jobs: int, install=("install",)):
    run(configure, cwd=source, env=flags(), log=WORK / f"{name}-configure.log")
    run(["make", f"-j{jobs}"], cwd=source, env=flags(), log=WORK / f"{name}-build.log")
    run(["make", *install], cwd=source, env=flags(), log=WORK / f"{name}-install.log")


def build_tools(jobs):
    step = Step("ninja", pin=GIT["ninja"])
    if not step.done():
        source = checkout("ninja")
        run([sys.executable, "configure.py", "--bootstrap"], cwd=source, env=flags(), log=WORK / "ninja-build.log")
        (PREFIX / "bin").mkdir(parents=True, exist_ok=True)
        shutil.copy2(source / "ninja", PREFIX / "bin/ninja")
        step.finish()
    step = Step("nasm", pin=TARBALLS["nasm"])
    if not step.done():
        source = extract("nasm")
        autotools(source, "nasm", ["./configure", f"--prefix={PREFIX}"], jobs)
        step.finish()
    step = Step("glslang", pin=GIT["glslang"])
    if not step.done():
        cmake(checkout("glslang"), "glslang", {"ENABLE_OPT": "OFF", "GLSLANG_TESTS": "OFF",
                                               "BUILD_EXTERNAL": "OFF", "BUILD_SHARED_LIBS": "OFF"}, jobs)
        step.finish()


def build_libraries(jobs):
    step = Step("openssl", pin=TARBALLS["openssl"])
    if not step.done():
        source = extract("openssl")
        autotools(source, "openssl", ["./Configure", "linux-x86_64", "no-shared", "no-tests", "no-docs", "no-apps",
                                      "no-module", f"--prefix={PREFIX}", "--libdir=lib"], jobs, ("install_sw",))
        step.finish()
    step = Step("freetype", pin=TARBALLS["freetype"])
    if not step.done():
        cmake(extract("freetype"), "freetype", {
            "BUILD_SHARED_LIBS": "OFF", "FT_DISABLE_ZLIB": "ON", "FT_DISABLE_BZIP2": "ON", "FT_DISABLE_PNG": "ON",
            "FT_DISABLE_HARFBUZZ": "ON", "FT_DISABLE_BROTLI": "ON"}, jobs)
        step.finish()
    step = Step("ffmpeg", pin=TARBALLS["ffmpeg"])
    if not step.done():
        source = extract("ffmpeg")
        autotools(source, "ffmpeg", [
            "./configure", f"--prefix={PREFIX}", "--libdir=" + str(PREFIX / "lib"), "--enable-static",
            "--disable-shared", "--enable-pic", "--disable-autodetect", "--disable-programs", "--disable-doc",
            "--disable-network", "--disable-everything", "--disable-avformat", "--disable-avdevice",
            "--disable-avfilter", "--disable-swscale", "--disable-swresample", "--enable-decoder=h264",
            "--enable-parser=h264", f"--x86asmexe={PREFIX / 'bin/nasm'}"], jobs)
        step.finish()
    step = Step("sdl3", pin=TARBALLS["SDL3"])
    if not step.done():
        build = cmake(extract("SDL3"), "sdl3", {
            "SDL_SHARED": "ON", "SDL_STATIC": "OFF", "SDL_TEST_LIBRARY": "OFF", "SDL_TESTS": "OFF",
            "SDL_X11": "ON", "SDL_WAYLAND": "ON", "SDL_PIPEWIRE": "OFF", "SDL_PULSEAUDIO": "ON", "SDL_ALSA": "ON",
            "SDL_WAYLAND_LIBDECOR": "OFF", "SDL_DEPS_SHARED": "ON"}, jobs)
        config = (build / "include-config-release/build_config/SDL_build_config.h")
        text = config.read_text() if config.exists() else ""
        # No native PipeWire backend: the image's PipeWire 0.3.6 is older than SDL needs (0.3.44); PipeWire
        # desktops run its PulseAudio server, which SDL's PulseAudio backend uses (ALSA as the last resort).
        for feature in ("SDL_VIDEO_DRIVER_X11", "SDL_VIDEO_DRIVER_WAYLAND", "SDL_AUDIO_DRIVER_PULSEAUDIO",
                        "SDL_AUDIO_DRIVER_ALSA", "SDL_VIDEO_VULKAN"):
            if f"#define {feature} 1" not in text:
                raise ValueError(f"SDL3 was configured without {feature} (missing development headers?)")
        step.finish()
    step = Step("cxx-deps", git={k: GIT[k] for k in ("fmt", "xxHash", "abseil-cpp", "robin-map")},
                boost=TARBALLS["boost"])
    if not step.done():
        cmake(checkout("fmt"), "fmt", {"FMT_TEST": "OFF", "FMT_DOC": "OFF", "CMAKE_CXX_STANDARD": "23"}, jobs)
        cmake(checkout("abseil-cpp"), "abseil", {"ABSL_PROPAGATE_CXX_STD": "ON", "ABSL_BUILD_TESTING": "OFF",
                                                 "ABSL_ENABLE_INSTALL": "ON", "CMAKE_CXX_STANDARD": "23"}, jobs)
        cmake(checkout("robin-map"), "robin-map", {}, jobs)
        xxhash = checkout("xxHash")
        objects = WORK / "build/xxhash"
        objects.mkdir(parents=True, exist_ok=True)
        run(["cc", "-O2", "-fPIC", "-c", xxhash / "xxhash.c", "-o", objects / "xxhash.o"])
        run(["ar", "rcs", PREFIX / "lib/libxxhash.a", objects / "xxhash.o"])
        for header in ("xxhash.h", "xxh3.h"):
            shutil.copy2(xxhash / header, PREFIX / "include" / header)
        boost = extract("boost")
        shutil.rmtree(PREFIX / "include/boost", ignore_errors=True)
        shutil.copytree(boost / "boost", PREFIX / "include/boost", symlinks=True)
        step.finish()


def build_gpu(jobs):
    step = Step("ps4gpu", shadps4=gpu.SHADPS4, deps=gpu.GIT_DEPS, patch=gpu.sha256(gpu.PATCH),
                sources=tree_digest(ROOT / "runtime/gpu"))
    if step.done():
        return
    gpu.prepare(argparse.Namespace(fresh=False))

    def dep(name):
        return gpu.ensure_git(name, *gpu.GIT_DEPS[name])
    cmake(ROOT / "runtime/gpu", "ps4gpu", {
        "PS4GPU_SHARED": "ON", "CMAKE_CXX_FLAGS_RELEASE": "-O1 -DNDEBUG",
        "CMAKE_CXX_FLAGS": f"-O2 -fPIC -include {ROOT / 'runtime/gpu/shim/glibc228_compat.h'}",
        "PS4GPU_SHADPS4_DIR": gpu.EXPORT, "PS4GPU_SIRIT_DIR": dep("sirit"),
        "PS4GPU_SPIRV_HEADERS_DIR": dep("SPIRV-Headers"), "PS4GPU_VULKAN_HEADERS_DIR": dep("Vulkan-Headers"),
        "PS4GPU_VMA_DIR": dep("VulkanMemoryAllocator"), "PS4GPU_HALF_DIR": dep("half"),
        "PS4GPU_MAGIC_ENUM_DIR": dep("magic_enum"), "PS4GPU_IMGUI_DIR": dep("imgui"),
        "PS4GPU_DEPS_PREFIX": PREFIX, "CMAKE_FIND_LIBRARY_SUFFIXES": ".a;.so"}, jobs, target="ps4gpu_shared")
    step.finish()


def tree_digest(folder: Path) -> str:
    digest = hashlib.sha256()
    for path in sorted(p for p in folder.rglob("*") if p.is_file()):
        digest.update(str(path.relative_to(folder)).encode() + b"\0" + path.read_bytes())
    return digest.hexdigest()


def build_translator():
    go = extract("go")
    step = Step("translator", go=TARBALLS["go"], pin=bootstrap.PS4RECOMP, overlay=sha256(bootstrap.OVERLAY))
    if step.done():
        return json.loads((WORK / "translator.json").read_text())
    work = WORK / "translator"
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    os.environ["PATH"] = f"{go / 'bin'}:{os.environ['PATH']}"
    os.environ.setdefault("GOCACHE", str(WORK / "go-cache"))
    record = linux_build.build_translator(work)
    (WORK / "translator.json").write_text(json.dumps(record, indent=2))
    step.finish()
    return record


def build_launcher(jobs):
    step = Step("launcher", sources=tree_digest(ROOT / "apps/linux-launcher"),
                patch=sha256(bootstrap.OVERLAY), sdl=TARBALLS["SDL3"], imgui=gpu.GIT_DEPS["imgui"])
    if step.done():
        return
    build = WORK / "build/launcher"
    shutil.rmtree(build, ignore_errors=True)
    env = flags()
    env["LDFLAGS"] += f" -L{PREFIX / 'lib'}"
    run(["cmake", "-S", ROOT / "apps/linux-launcher", "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
         "-DBUILD_TESTING=OFF", "-DCMAKE_BUILD_RPATH=$ORIGIN/../kit/lib",
         f"-DIMGUI_DIR={gpu.ensure_git('imgui', *gpu.GIT_DEPS['imgui'])}",
         f"-DSDL3_INCLUDE_DIR={PREFIX / 'include'}"], env=env, log=WORK / "launcher-configure.log")
    run(["cmake", "--build", build, "-j", jobs], env=env, log=WORK / "launcher-build.log")
    step.finish()


def git_archive(name: str, url: str, commit: str, paths: list, destination: Path):
    repo = gpu.ensure_git(name, url, commit, WORK / "git")
    data = subprocess.check_output(["git", "-C", repo, "archive", commit, *paths])
    destination.mkdir(parents=True, exist_ok=True)
    with tarfile.open(fileobj=__import__("io").BytesIO(data)) as archive:
        archive.extractall(destination, filter="data")
    return repo


def copy_tree(source: Path, destination: Path, pattern="*"):
    for path in source.rglob(pattern):
        if path.is_file() and "__pycache__" not in path.parts:
            target = destination / path.relative_to(source)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, target)


LICENSES = {  # name: (source tree function, license files)
    "SDL3": (lambda: extract("SDL3"), ["LICENSE.txt"]),
    "FFmpeg": (lambda: extract("ffmpeg"), ["COPYING.LGPLv2.1", "LICENSE.md"]),
    "OpenSSL": (lambda: extract("openssl"), ["LICENSE.txt"]),
    "FreeType": (lambda: extract("freetype"), ["LICENSE.TXT", "docs/FTL.TXT"]),
    "Boost": (lambda: extract("boost"), ["LICENSE_1_0.txt"]),
    "Python": (lambda: extract("python"), ["lib/python3.13/LICENSE.txt"]),
    "fmt": (lambda: checkout("fmt"), ["LICENSE"]),
    "xxHash": (lambda: checkout("xxHash"), ["LICENSE"]),
    "Abseil": (lambda: checkout("abseil-cpp"), ["LICENSE"]),
    "robin-map": (lambda: checkout("robin-map"), ["LICENSE"]),
    "Ninja": (lambda: checkout("ninja"), ["COPYING"]),
}


def assemble(translator_record: dict) -> dict:
    """The checkout-shaped tree the AppImage carries (APP)."""
    shutil.rmtree(APP, ignore_errors=True)
    for name in sorted((ROOT / "tools").glob("*.py")):
        copy = APP / "tools" / name.name
        copy.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(name, copy)
    copy_tree(ROOT / "runtime/linux", APP / "runtime/linux")
    (APP / "runtime/boot").mkdir(parents=True, exist_ok=True)
    for path in (*sorted((ROOT / "runtime/boot").glob("*.json")), ROOT / "runtime/boot/p3d-boot.patch"):
        shutil.copy2(path, APP / "runtime/boot" / path.name)
    copy_tree(ROOT / "runtime/gpu/ps4gpu", APP / "runtime/gpu/ps4gpu", "*.h")
    for name in ("LICENSE", "THIRD_PARTY_NOTICES.md"):
        shutil.copy2(ROOT / name, APP / name)
    # kit
    (KIT / "bin").mkdir(parents=True)
    shutil.copy2(PREFIX / "bin/ninja", KIT / "bin/ninja")
    translator = WORK / "translator"
    (KIT / "translator").mkdir()
    shutil.copy2(translator / "ps4-recomp", KIT / "translator/ps4-recomp")
    shutil.copytree(translator / "pkg/runtime", KIT / "translator/pkg/runtime")
    (KIT / "lib").mkdir()
    shutil.copy2(WORK / "build/ps4gpu/libps4gpu.so", KIT / "lib/libps4gpu.so")
    shutil.copy2(PREFIX / "lib/libSDL3.so.0", KIT / "lib/libSDL3.so.0", follow_symlinks=True)
    (KIT / "static").mkdir()
    for lib in ("libavcodec.a", "libavutil.a", "libcrypto.a", "libfreetype.a"):
        shutil.copy2(PREFIX / "lib" / lib, KIT / "static" / lib)
    for folder in ("SDL3", "libavcodec", "libavutil", "openssl", "freetype2"):
        shutil.copytree(PREFIX / "include" / folder, KIT / "include" / folder)
    for name, url, commit in bootstrap.PS4RECOMP_3RDPARTY[:2]:
        git_archive(name, url, commit, ["C/src"] if name == "libatrac9" else ["minimp3.h"], KIT / "codecs" / name)
    shutil.copytree(extract("python"), KIT / "python", symlinks=True, ignore=shutil.ignore_patterns(".pinned"))
    licenses = KIT / "licenses"
    for name, (tree, files) in LICENSES.items():
        for file in files:
            source = tree() / file
            if source.exists():
                (licenses / name).mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, licenses / name / Path(file).name)
    shutil.copytree(gpu.EXPORT / "LICENSES", licenses / "shadPS4")
    (licenses / "Barlow").mkdir()
    shutil.copy2(ROOT / "runtime/gpu/ps4gpu/fonts/OFL.txt", licenses / "Barlow/OFL.txt")
    (APP / "bin").mkdir()
    shutil.copy2(WORK / "build/launcher/persona-dancing-launcher", APP / "bin/persona-dancing-launcher")
    revision = subprocess.run(["git", "describe", "--always", "--dirty", "--abbrev=12"], cwd=ROOT,
                              capture_output=True, text=True).stdout.strip()
    record = {"source": revision, "translator": translator_record,
              "tarballs": {k: {"version": v[0], "sha256": v[2]} for k, v in TARBALLS.items()},
              "git": {k: v[1] for k, v in GIT.items()}, "shadps4": gpu.SHADPS4[2],
              "files": {str(p.relative_to(KIT)): sha256(p) for p in sorted(KIT.rglob("*"))
                        if p.is_file() and not p.is_symlink() and "python" not in p.relative_to(KIT).parts[:1]}}
    (KIT / "kit.json").write_text(json.dumps(record, indent=2) + "\n")
    check_exports()
    return record


def check_exports(header=ROOT / "runtime/gpu/ps4gpu/ps4gpu.h"):
    """libps4gpu.so must export exactly the C API of ps4gpu.h and need no libstdc++ from the system."""
    needed = subprocess.check_output(["readelf", "-d", KIT / "lib/libps4gpu.so"], text=True)
    if "libstdc++" in needed or "libgcc_s" in needed:
        raise ValueError("libps4gpu.so needs the system C++ runtime:\n" + needed)
    symbols = subprocess.check_output(["nm", "-D", "--defined-only", KIT / "lib/libps4gpu.so"], text=True)
    exported = {line.split()[-1] for line in symbols.splitlines() if line.split()}
    other = sorted(name for name in exported if not name.startswith("ps4gpu_"))
    if other:
        raise ValueError(f"libps4gpu.so exports more than ps4gpu_*: {other[:10]}")
    # The header as a Linux C build sees it (Apple-only declarations drop out).
    text = subprocess.check_output(["cc", "-E", "-P", "-x", "c", header], text=True)
    declared = set(re.findall(r"\b(ps4gpu_[A-Za-z0-9_]+)\s*\(", text))
    missing = sorted(declared - exported)
    if not declared or missing:
        raise ValueError(f"libps4gpu.so lacks functions declared in {header.name}: {missing[:10]}")
    return len(declared)


def kit(args):
    for folder in (WORK, PREFIX):
        folder.mkdir(parents=True, exist_ok=True)
    build_tools(args.jobs)
    build_libraries(args.jobs)
    build_gpu(args.jobs)
    record = build_translator()
    build_launcher(args.jobs)
    result = assemble(record)
    print(f"kit: {KIT} ({result['source']})")
    return 0


def appimage(args):
    kit(args)
    name = f"PersonaDancingRecomp-{args.version}{'-' + args.label if args.label else ''}-linux-x86_64.AppImage"
    appdir = OUT / "AppDir"
    shutil.rmtree(appdir, ignore_errors=True)
    share = appdir / "usr/share/persona-dancing-recomp"
    shutil.copytree(APP, share, symlinks=True)
    (appdir / "AppRun").write_text('#!/bin/sh\nhere="$(dirname "$(readlink -f "$0")")"\n'
                                   'exec "$here/usr/share/persona-dancing-recomp/bin/persona-dancing-launcher" "$@"\n')
    (appdir / "AppRun").chmod(0o755)
    desktop = (ROOT / "apps/linux-launcher/persona-dancing-recomp.desktop.in").read_text()
    desktop = "\n".join(line for line in desktop.splitlines()
                        if not line.startswith(("#", "Exec=", "TryExec=", "Path=", "Icon=")))
    desktop += "\nExec=persona-dancing-launcher\nIcon=persona-dancing-recomp\n"
    (appdir / f"{APP_ID}.desktop").write_text(desktop)
    write_icon(appdir / "persona-dancing-recomp.png")
    (appdir / ".DirIcon").symlink_to("persona-dancing-recomp.png")
    tool = download("appimagetool")
    tool.chmod(0o755)
    runtime = download("type2-runtime")
    output = OUT / name
    env = dict(os.environ, ARCH="x86_64", APPIMAGE_EXTRACT_AND_RUN="1", VERSION=args.version)
    run([tool, "--no-appstream", "--runtime-file", runtime, appdir, output], env=env, log=WORK / "appimagetool.log")
    record = json.loads((KIT / "kit.json").read_text())
    record.update(appimage=name, appimage_sha256=sha256(output), size=output.stat().st_size,
                  image=IMAGE, version=args.version, label=args.label)
    (OUT / "package.json").write_text(json.dumps({k: v for k, v in record.items() if k != "files"}, indent=2) + "\n")
    print(f"AppImage: {output}")
    return 0


def write_icon(path: Path, size=256):
    """The launcher's icon, drawn here (no game artwork): the menu's sky-blue disc with its dotted cyan ring
    on night blue, and a white play triangle."""
    import math
    import struct
    import zlib

    def rgb(value):
        return bytes(((value >> 16) & 255, (value >> 8) & 255, value & 255, 255))

    night, panel, cyan, white = rgb(0x0B0C7C), rgb(0x0879D0), rgb(0x35D4F5), rgb(0xFFFFFF)
    rows = []
    centre = (size - 1) / 2
    for y in range(size):
        row = bytearray(b"\0")
        for x in range(size):
            dx, dy = (x - centre) / (size / 2), (y - centre) / (size / 2)
            r = (dx * dx + dy * dy) ** 0.5
            dot = 0.84 < r < 0.94 and int((math.atan2(dy, dx) + math.pi) / (2 * math.pi) * 36) % 2 == 0
            play = -0.22 < dx < 0.38 and abs(dy) < (0.38 - dx) * 0.62
            row += white if play else panel if r < 0.76 else cyan if dot else night
        rows.append(bytes(row))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b""))


GAME_LIKE = ("eboot.", ".sfo", ".prx", ".sprx", ".pkg", ".ipa", ".at9", "guest_image.bin")
MAX_GLIBC = (2, 28)


def check(args):
    """Unpack an AppImage and check it: the kit record, no game-like file names, no binary needing a glibc
    newer than 2.28, libps4gpu.so's exports, and the launcher drawing its screens offscreen."""
    image = args.appimage.resolve()
    with tempfile.TemporaryDirectory() as temporary:
        run([image, "--appimage-extract"], cwd=temporary, env=dict(os.environ, APPIMAGE_EXTRACT_AND_RUN="1"),
            log=Path(temporary) / "extract.log")
        root = Path(temporary) / "squashfs-root"
        share = root / "usr/share/persona-dancing-recomp"
        json.loads((share / "kit/kit.json").read_text())
        names = [p for p in root.rglob("*") if any(mark in p.name.lower() for mark in GAME_LIKE)
                 or p.name.startswith("code_") and p.suffix == ".c"]
        if names:
            raise ValueError(f"game-like file names in the AppImage: {names[:5]}")
        newest = (0, 0)
        for path in root.rglob("*"):
            if path.is_file() and not path.is_symlink() and path.read_bytes()[:4] == b"\x7fELF":
                out = subprocess.run(["objdump", "-T", path], capture_output=True, text=True).stdout
                for version in set(re.findall(r"GLIBC_(\d+)\.(\d+)", out)):
                    version = tuple(map(int, version))
                    if version > MAX_GLIBC:
                        raise ValueError(f"{path.relative_to(root)} needs GLIBC_{version[0]}.{version[1]}")
                    newest = max(newest, version)
        global KIT
        KIT, saved = share / "kit", KIT
        try:
            functions = check_exports(share / "runtime/gpu/ps4gpu/ps4gpu.h")
        finally:
            KIT = saved
        shots = Path(temporary) / "preview"
        run([share / "bin/persona-dancing-launcher", "--preview", shots],
            env=dict(os.environ, SDL_VIDEODRIVER="offscreen", SDL_RENDER_DRIVER="software"),
            log=Path(temporary) / "preview.log")
        pngs = sorted(shots.glob("*.png"))
        if not pngs:
            raise ValueError("the launcher preview wrote no screens")
        size = image.stat().st_size
    print(f"check ok: {image.name}, {size / 1e6:.1f} MB, newest glibc symbol {newest[0]}.{newest[1]}, "
          f"{functions} GPU functions exported, {len(pngs)} launcher screens drawn")
    return 0


def deps(_args):
    """Install DNF_PACKAGES in the build image (root in the container only)."""
    if os.geteuid() != 0 or not Path("/etc/almalinux-release").exists():
        raise SystemExit("deps runs as root in the manylinux_2_28 build image only")
    run(["dnf", "install", "-y", "--setopt=install_weak_deps=False", *DNF_PACKAGES])
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("deps")
    sub.add_parser("check").add_argument("appimage", type=Path)
    for name in ("kit", "appimage"):
        p = sub.add_parser(name)
        p.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
        if name == "appimage":
            p.add_argument("--version", required=True)
            p.add_argument("--label", default="")
    args = parser.parse_args()
    if sys.platform != "linux" or os.uname().machine != "x86_64":
        parser.error("requires Linux x86-64")
    return {"deps": deps, "kit": kit, "appimage": appimage, "check": check}[args.command](args)


if __name__ == "__main__":
    raise SystemExit(main())
