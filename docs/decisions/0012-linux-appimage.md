# 0012: Linux release as an AppImage that builds the game on the player's PC

Status: proposed (2026-12-19). Design by one agent (Claude Code), not an independent review.
User decisions (2026-12-19): Linux releases are AppImages, and everything except the C compiler is
bundled.

## 1. Requirement

The release follows [0010](0010-distribution-without-game-code.md): no game code, data, title or
artwork. The AppImage contains the [Linux launcher](../dev/linux-port.md#launcher), which builds the
game on the player's PC from the player's own decrypted files. The player installs only a C compiler
(`gcc` or `cc` with the C library headers, for example `build-essential`, `base-devel` or
`gcc glibc-devel`). It should run on mainstream distributions from about 2020 on, with a Vulkan
driver.

## 2. Decision summary

| Question | Choice | Why |
| --- | --- | --- |
| Build image | `manylinux_2_28` (AlmaLinux 8, glibc 2.28), pinned by digest, with its GCC toolset 14 | An old glibc and a C++23 compiler. Everything built here runs on glibc 2.28 or newer |
| GPU library | `libps4gpu.so`: shadPS4 plus the patch, with fmt, xxHash and Abseil linked in statically, `-static-libstdc++ -static-libgcc`, exporting only `ps4gpu_*` | The generated game and runtime are C. With a C++-free link the player's `gcc` links the game; no `g++`, libstdc++ dev files or newer libstdc++ are needed |
| Other libraries | Static and position-independent, built from pinned sources: FFmpeg (only the H.264 decoder and parser), OpenSSL `libcrypto`, FreeType, plus libatrac9 and minimp3 sources. SDL3 is shared (`libSDL3.so.0`); it loads X11, Wayland, PulseAudio and ALSA at run time. PipeWire desktops are reached through PipeWire's PulseAudio server: the image's PipeWire 0.3.6 is too old for SDL's own backend | Distributions disagree on FFmpeg, OpenSSL and SDL3 versions, and their headers need dev packages |
| Translator and Ninja | Prebuilt (`ps4-recomp` from the pinned PS4Recomp plus the overlay; Ninja from a pinned tag), with the patched `pkg/runtime` sources | The same translator, overlay and hooks profile as the developer build |
| Python | Pinned `python-build-standalone` CPython in the AppImage; the launcher runs the tools with it | The tools need Python 3.11+; older distributions ship 3.8–3.10 |
| Built game | `<data>/CUSA12636/app-build/current`; the kit's shared libraries are copied to `translated/lib` and the game uses `RPATH=$ORIGIN/lib` | The game does not depend on the AppImage mount, which disappears when the launcher exits |
| Layout | The AppImage holds a checkout-shaped tree (`usr/share/persona-dancing-recomp`: `tools/`, `runtime/`, `kit/`), so the launcher and `tools/linux_build.py` work unchanged in "kit mode" | One build path for developers and players |
| CI | A `linux` job in `release.yml` on `ubuntu-latest` in the pinned container; the `publish` job attaches the AppImage next to the macOS zip | Linux runner minutes are not multiplied; same release triggers |

## 3. Open points

- Vulkan comes from the player's system (loader and Mesa or vendor driver); the AppImage does not
  bundle drivers.
- The first build compiles about 180 translation units with the player's `gcc`; time and memory
  depend on the PC.
- Wayland and X11 need checking on at least one older distribution (Ubuntu 22.04) and one current
  one before calling the AppImage supported.
