#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Print the GitHub Actions cache keys of the release and CI workflows (.github/workflows), as
name=value lines for $GITHUB_OUTPUT. Each key is a SHA-256 over everything that decides the cached
content, so a cache entry is only ever reused for identical inputs (no partial-key fallback):

  sources      the pinned Git sources (tools/bootstrap.py, tools/build_ps4gpu.py) and the FreeType
               tarball pin (tools/ios_build.py): references/, build/ps4gpu/deps, the tarball
  kosmickrisp  the KosmicKrisp drivers for macOS and iPhoneOS: Mesa and wrapper pins, meson options,
               the iOS patch, the source of the functions that build them, the Xcode build, the
               Homebrew versions of the Mesa build tools and the Python version
  brew         the Homebrew package names and pins (only a download cache; bottles are verified by brew)

Nothing is fetched or built; the tool reads pins, hashes files and asks xcodebuild and brew for versions.
"""
import hashlib
import inspect
import json
from pathlib import Path
import platform
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bootstrap  # noqa: E402  (pins only; nothing runs at import)
import build_ps4gpu as gpu  # noqa: E402
import ios_build  # noqa: E402


def digest(value) -> str:
    return hashlib.sha256(json.dumps(value, sort_keys=True, default=str).encode()).hexdigest()[:32]


def output(command: list[str]) -> str:
    result = subprocess.run(command, capture_output=True, text=True)
    return result.stdout.strip() if result.returncode == 0 else f"unavailable: {' '.join(command)}"


def main() -> int:
    sources = {
        "ps4recomp": bootstrap.PS4RECOMP, "ps4recomp_3rdparty": bootstrap.PS4RECOMP_3RDPARTY,
        "adapted": bootstrap.ADAPTED_SOURCES, "shadps4": gpu.SHADPS4, "git_deps": gpu.GIT_DEPS,
        "kosmickrisp": gpu.KOSMICKRISP, "mesa": gpu.MESA, "ios_git_deps": gpu.IOS_GIT_DEPS,
        "freetype": ios_build.FREETYPE,
    }
    mesa_tools = sorted(gpu.MESA_BUILD_BREW)
    kosmickrisp = {
        "kosmickrisp": gpu.KOSMICKRISP, "mesa": gpu.MESA, "mesa_tag": gpu.MESA_VERSION_TAG.decode(),
        "meson": gpu.MESA_COMMON, "tools": gpu.MESA_TOOLS, "mesa_py": gpu.MESA_PY, "brew_pins": gpu.MESA_BUILD_BREW,
        "ios_target": gpu.IOS_TARGET, "ios_patch": gpu.sha256(gpu.KK_IOS_PATCH),
        "code": [inspect.getsource(function) for function in (
            gpu.build_kosmickrisp, gpu.build_kosmickrisp_ios, gpu.mesa_host_tools, gpu.mesa_ios_export,
            gpu.mesa_python, gpu.remap_flags, gpu.with_remap)],
        "checkout": str(gpu.ROOT), "machine": platform.machine(),
        "xcode": output(["xcodebuild", "-version"]),
        "brew": output(["brew", "list", "--versions", *mesa_tools]),
        "python": sys.version.split()[0],
    }
    brew = {"pins": {**gpu.BREW_PINS, **gpu.MESA_BUILD_BREW}, "extra": ["freetype"]}
    print(f"sources={digest(sources)}")
    print(f"kosmickrisp={digest(kosmickrisp)}")
    print(f"brew={digest(brew)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
