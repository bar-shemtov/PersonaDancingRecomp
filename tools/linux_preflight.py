#!/usr/bin/env python3
"""Report Linux developer prerequisites by stage. Changes nothing and downloads nothing.

Every stage is reported. Exit status covers the host and the selected stage with its prerequisites
(0 ready, 1 something is missing, 2 usage error).

  python3 tools/linux_preflight.py                     standalone guest memory and fiber fixtures
  python3 tools/linux_preflight.py --stage aot         synthetic translation with Go and the fixture compiler
  python3 tools/linux_preflight.py --stage translator  Linux CPU executable with Ninja and OpenSSL
  python3 tools/linux_preflight.py --stage graphics    Vulkan, SDL3, glslang
  python3 tools/linux_preflight.py --stage audio       SDL3, PipeWire

Compiler probes link to /dev/null and nothing they build is run; the compiler removes its own
temporary files. "ready" means the listed prerequisites were found. It does not show that a
fixture passes, that a GPU or audio device works, or that the game builds or runs on Linux.
"""
import argparse
import ctypes.util
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess

STAGES = ("fixtures", "aot", "translator", "graphics", "audio")
GUEST_PAGE_SIZE = 16384  # runtime/linux/guest_memory.h
MIN_GO = (1, 27, 1)  # go.mod of the pinned PS4Recomp

TARGET_GUARD = """#if !defined(__linux__) || !defined(__x86_64__) || !defined(__LP64__)
#error the compiler does not target x86-64 Linux
#endif
"""
# The libc and kernel interfaces used by runtime/linux/guest_memory.c and the ucontext fiber path.
FIXTURE_PROBE = """#define _GNU_SOURCE
""" + TARGET_GUARD + """#include <pthread.h>
#include <setjmp.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
static ucontext_t a, b;
static void entry(void) {}
static void *run(void *p) { return p; }
int main(void) {
    pthread_t t;
    int fd = memfd_create("probe", MFD_CLOEXEC);
    getcontext(&a);
    makecontext(&a, entry, 0);
    swapcontext(&b, &a);
    pthread_create(&t, 0, run, 0);
    return madvise(0, (size_t)sysconf(_SC_PAGESIZE), MADV_REMOVE) + fd;
}
"""
CRYPTO_PROBE = TARGET_GUARD + """#include <openssl/evp.h>
#include <openssl/sha.h>
#include <execinfo.h>
int main(void) {
    unsigned char hash[SHA256_DIGEST_LENGTH];
    EVP_MD_CTX *md = EVP_MD_CTX_new();
    void *frames[4];
    return !EVP_DigestInit_ex(md, EVP_sha1(), 0) || !SHA256(hash, 0, hash) || !backtrace(frames, 4);
}
"""
VULKAN_PROBE = TARGET_GUARD + """#include <vulkan/vulkan.h>
int main(void) { uint32_t v; return vkEnumerateInstanceVersion(&v) != VK_SUCCESS; }
"""
SDL3_PROBE = TARGET_GUARD + """#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
int main(void) { return SDL_GetVersion() == 0; }
"""


def host_facts():
    """(system, machine, page size, /proc/cpuinfo)."""
    try:
        cpuinfo = Path("/proc/cpuinfo").read_text(errors="replace")
    except OSError:
        cpuinfo = ""
    return platform.system(), platform.machine(), os.sysconf("SC_PAGE_SIZE"), cpuinfo


def run(command, source=None, env=None):
    """(success, output) of a command; a command that cannot run or hangs is a failure."""
    try:
        done = subprocess.run(command, input=source, env=env, capture_output=True, text=True,
                              errors="replace", timeout=60)
    except (OSError, subprocess.TimeoutExpired) as error:
        return False, str(error)
    return done.returncode == 0, (done.stdout if done.returncode == 0 else done.stderr or done.stdout).strip()


def first_error(output):
    lines = [line for line in output.splitlines() if line.strip()]
    return next((line for line in lines if "error" in line.lower() or "cannot find" in line),
                lines[0] if lines else "failed without output")


def compile_probe(compiler, language, standard, source, libraries=()):
    """(ok, detail): compile and link source with compiler (an argument list)."""
    # "-x none" ends the source language, so archives among the libraries are linked, not compiled.
    ok, output = run([*compiler, standard, "-pthread", "-x", language, "-", "-x", "none", "-o", os.devnull, *libraries],
                     source)
    return ok, "compiles and links" if ok else first_error(output)


def c_compiler():
    """(argument list or None, detail). An explicit CC is never replaced by another compiler."""
    requested = os.environ.get("CC", "").strip()
    if requested:
        try:
            command = shlex.split(requested)
        except ValueError as error:
            return None, f"CC={requested!r}: {error}"
        path = shutil.which(command[0])
        return ([path, *command[1:]], f"CC={requested}") if path else (None, f"CC={requested!r} not found")
    for name in ("cc", "gcc", "clang"):
        path = shutil.which(name)
        if path:
            return [path], path
    return None, "cc, gcc and clang not found"


def library_probe(compiler, source, package, fallback):
    """(ok, detail) for a development library, using pkg-config flags when it knows the package."""
    if not compiler:
        return False, "cannot check without a C compiler"
    flags = [fallback]
    pkg_config = shutil.which("pkg-config")
    if pkg_config:
        ok, output = run([pkg_config, "--cflags", "--libs", package])
        if ok:
            flags = shlex.split(output)
    return compile_probe(compiler, "c", "-std=c11", source, flags)


def check_fixtures(compiler, compiler_detail, page):
    page_ok = page > 0 and GUEST_PAGE_SIZE % page == 0
    yield page_ok, "host page size", f"{page} bytes" + ("" if page_ok else f"; must divide {GUEST_PAGE_SIZE}")
    if not compiler:
        yield False, "C toolchain", compiler_detail
        return
    ok, detail = compile_probe(compiler, "c", "-std=c11", FIXTURE_PROBE)
    yield ok, "C toolchain", f"{compiler_detail}: {detail}"


KIT = Path(__file__).resolve().parents[1] / "kit"  # the AppImage's prebuilt kit (decision 0012)


def kit_present():
    return (KIT / "kit.json").is_file()


def check_go():
    if kit_present():
        ok = os.access(KIT / "translator/ps4-recomp", os.X_OK)
        yield ok, "Translator", "prebuilt in the AppImage" if ok else f"missing {KIT / 'translator/ps4-recomp'}"
        return
    go = shutil.which("go")
    needed = ".".join(map(str, MIN_GO))
    if not go:
        yield False, "Go", f"not found; needs >= {needed}"
    else:
        ok, output = run([go, "version"], env=dict(os.environ, GOTOOLCHAIN="local"))
        match = re.search(r"\bgo(\d+)\.(\d+)(?:\.(\d+))?\S* (\S+/\S+)", output)
        if not ok or not match:
            yield False, "Go", f"GOTOOLCHAIN=local go version: {first_error(output)}"
        else:
            version = tuple(int(part or 0) for part in match.groups()[:3])
            ready = version >= MIN_GO and match.group(4) == "linux/amd64"
            yield ready, "Go", output + ("" if ready else f"; needs >= {needed} for linux/amd64")


def check_translator(compiler):
    if kit_present():
        ninja = str(KIT / "bin/ninja")
        ok, output = run([ninja, "--version"])
        yield ok, "Ninja", f"{output} (AppImage)" if ok else first_error(output)
        if compiler:
            ok, detail = compile_probe(compiler, "c", "-std=gnu11", CRYPTO_PROBE,
                                       [f"-I{KIT / 'include'}", str(KIT / "static/libcrypto.a"), "-ldl", "-pthread"])
            yield ok, "C library headers and linker", detail
        return
    ninja = shutil.which("ninja")
    if not ninja:
        yield False, "Ninja", "not found"
    else:
        ok, output = run([ninja, "--version"])
        yield ok, "Ninja", output if ok else first_error(output)
    if compiler:
        ok, detail = compile_probe(compiler, "c", "-std=gnu11", CRYPTO_PROBE, ["-lcrypto"])
        yield ok, "OpenSSL libcrypto and backtrace", detail


def check_vulkan(compiler):
    ok, detail = library_probe(compiler, VULKAN_PROBE, "vulkan", "-lvulkan")
    return ok, "Vulkan headers and loader", detail + ("; no driver or device queried" if ok else "")


def check_sdl3(compiler):
    ok, detail = library_probe(compiler, SDL3_PROBE, "sdl3", "-lSDL3")
    return ok, "SDL3 development files", detail


def check_glslang():
    path = shutil.which("glslangValidator") or shutil.which("glslang")
    if not path:
        return False, "glslang compiler", "glslangValidator and glslang not found"
    ok, output = run([path, "--version"])
    return ok, "glslang compiler", output.splitlines()[0] if ok and output else first_error(output)


def check_pipewire():
    name = os.environ.get("PIPEWIRE_REMOTE") or "pipewire-0"
    directory = os.environ.get("PIPEWIRE_RUNTIME_DIR") or os.environ.get("XDG_RUNTIME_DIR")
    if not os.path.isabs(name) and not directory:
        return False, "PipeWire session", "XDG_RUNTIME_DIR is not set (no user session)"
    socket = Path(directory or "/") / name
    if not socket.is_socket():
        return False, "PipeWire session", f"no socket at {socket}"
    return True, "PipeWire session", f"socket at {socket}; server and audio devices not contacted"


def check_kit_graphics():
    """The AppImage carries the GPU library and SDL3; the system needs only the Vulkan loader and a driver."""
    yield True, "GPU library and SDL3", "prebuilt in the AppImage"
    found = ctypes.util.find_library("vulkan")
    yield found is not None, "Vulkan loader", (f"{found}; no driver or device queried" if found
                                               else "libvulkan.so.1 not found (install your distribution's Vulkan loader)")


def check_kit_audio():
    """The AppImage's SDL3 plays through PulseAudio (PipeWire desktops run pipewire-pulse) or ALSA."""
    directory = os.environ.get("PULSE_RUNTIME_PATH") or os.path.join(os.environ.get("XDG_RUNTIME_DIR", ""), "pulse")
    socket = Path(directory) / "native"
    if os.environ.get("XDG_RUNTIME_DIR") or os.environ.get("PULSE_RUNTIME_PATH"):
        if socket.is_socket():
            return True, "PulseAudio session", f"socket at {socket}; server and audio devices not contacted"
        return False, "PulseAudio session", f"no socket at {socket} (SDL3 falls back to ALSA)"
    return False, "PulseAudio session", "XDG_RUNTIME_DIR is not set (no user session)"


def collect():
    """[(group, ok, label, detail)]; ok is None for a check that was not run."""
    system, machine, page, cpuinfo = host_facts()
    linux = system == "Linux" and machine in ("x86_64", "AMD64")
    # An emulator that passes the host's /proc/cpuinfo through has no x86 vendor_id line.
    native = linux and re.search(r"^vendor_id\s*:", cpuinfo, re.M) is not None
    detail = f"{system} {machine}"
    if linux and not native:
        detail += "; /proc/cpuinfo does not describe an x86 CPU (emulated or unreadable)"
    results = [("host", native, "native Linux x86-64", detail)]
    if not native:
        return results + [(stage, None, "not checked", "needs a native Linux x86-64 host") for stage in STAGES]
    compiler, compiler_detail = c_compiler()
    if kit_present():
        checks = {
            "fixtures": check_fixtures(compiler, compiler_detail, page),
            "aot": check_go(),
            "translator": check_translator(compiler),
            "graphics": tuple(check_kit_graphics()),
            "audio": (check_kit_audio(),),
        }
        return results + [(stage, *entry) for stage in STAGES for entry in checks[stage]]
    sdl = check_sdl3(compiler)
    checks = {
        "fixtures": check_fixtures(compiler, compiler_detail, page),
        "aot": check_go(),
        "translator": check_translator(compiler),
        "graphics": (check_vulkan(compiler), sdl, check_glslang()),
        "audio": (sdl, check_pipewire()),
    }
    return results + [(stage, *entry) for stage in STAGES for entry in checks[stage]]


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--stage", choices=STAGES, default="fixtures",
                        help="the stage the exit status covers (default: fixtures)")
    stage = parser.parse_args(argv).stage
    results = collect()
    group = None
    for name, ok, label, detail in results:
        if name != group:
            group = name
            print(f"[{name}]" + (" (requested)" if name == stage else ""))
        status = "skip" if ok is None else "ok" if ok else "MISSING"
        print(f"  {status:<7} {label}: {detail}")
    needed = {"host", stage}
    if stage in ("aot", "translator"):
        needed.add("fixtures")
    if stage == "translator":
        needed.add("aot")
    missing = [label for name, ok, label, _ in results if name in needed and ok is False]
    print(f"\n{stage} stage: " + (f"not ready, missing: {', '.join(missing)}" if missing else "prerequisites found"))
    return 1 if missing else 0


if __name__ == "__main__":
    raise SystemExit(main())
