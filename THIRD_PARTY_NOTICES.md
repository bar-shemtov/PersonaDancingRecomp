# Third-party notices and credits

This project builds on a lot of other people's work. This file lists every third-party
project whose code or data is built into the game binaries, patched by this repository,
used to build it, or consulted as a reference, with its upstream, pinned revision, license,
and how it is used. Licenses were read from the pinned checkouts (paths in the last column
of the license-file table); nothing here is legal advice.

**This repository contains no game data.** The Persona 3 Dancing in Moonlight executable,
assets and DLC are supplied by the user from their own decrypted dump and stay in ignored
paths (see `README.md`). Nothing game-derived is part of any shared
build, except nine black and white portraits of Persona 3 characters (`p3d_portrait_data.c`), drawn from pictures of
the game's 3D models. The characters belong to ATLUS.

How third-party code reaches you:

- **Not vendored.** Third-party sources are fetched by `python3 tools/bootstrap.py` into the
  ignored `references/` folder at the pinned revisions below. The repository itself tracks
  only (a) project-owned code, (b) patches against pinned third-party trees, and (c) a few
  files adapted from third-party code, each marked in its header.
- **Patches** (`runtime/boot/p3d-boot.patch`, `runtime/gpu/shadps4/c9018ee-ps4gpu.patch`,
  `runtime/gpu/kosmickrisp/b628375-ios.patch`) are derivative works of the tree they patch and carry that
  tree's license.

## 1. Built into the game binaries (macOS and iOS)

| Component | Upstream | Pinned revision | License | Use | Our files that derive from it |
| --- | --- | --- | --- | --- | --- |
| **PS4Recomp** (translator, runtime base) | https://github.com/wie-project/PS4Recomp | `63510f6384ba362af89491900f631172483b5eea` | GPL-2.0 (`LICENSE`; 17 source files carry `GPL-2.0-or-later` SPDX headers) | The AMD64-to-C translator (Go) and the C/Objective-C runtime that the generated game code links against. Built and linked. Its README credits OpenOrbis, shadPS4 and ps4libdoc. | `runtime/boot/p3d-boot.patch` (every change to `pkg/` that makes the full game boot); `runtime/boot/p3d-cusa12636-hooks.json` and `tools/full_boot_build.py` drive it |
| **shadPS4** (video core, shader recompiler, Vulkan rasterizer, FSR 1 pass, ImGui Vulkan renderer) | https://github.com/shadps4-emu/shadPS4 | `c9018ee9635ee631520c96188c98660c78c1ee53` | GPL-2.0 text (`LICENSE`), files carry `GPL-2.0-or-later` (`REUSE.toml`) | `src/` plus `externals/{gcn,stb,renderdoc}` are exported with `git archive`, patched, and compiled into `libps4gpu`. Built and linked. | `runtime/gpu/shadps4/c9018ee-ps4gpu.patch`; `runtime/gpu/shim/**` (stand-ins for shadPS4 headers, same interfaces); `runtime/gpu/ps4gpu/**` (presenter adapted from shadPS4's, `display_passes.cpp` uses its `FsrPass` unchanged); `tools/dev/gcn_disasm.py` (opcode tables adapted from `src/shader_recompiler/frontend`); `libSceFiber` ABI definitions (`runtime/modules/libSceFiber/` and the overlay) |
| **FSR 1** (AMD FidelityFX Super Resolution 1) shaders `ffx_a.h`, `ffx_fsr1.h` | via shadPS4 `src/video_core/host_shaders/fsr/` | as shadPS4 | MIT, Copyright (c) 2021 Advanced Micro Devices, Inc. (`REUSE.toml`, file headers) | Spatial upscaling option (decision 0007) | none (used unchanged through shadPS4) |
| **KosmicKrisp** (Vulkan-on-Metal driver in Mesa) | https://github.com/shadexternals/mesa (Mesa fork pinned by shadPS4) | `b628375fb1fd99476bfbaaa0532deb6fe3a6870e` ("Mesa 26.3.0-devel") | MIT for the KosmicKrisp sources (SPDX in `src/kosmickrisp`, Copyright LunarG, Inc. and Google LLC); other Mesa components under their own licenses (`docs/license.rst`) | Built with meson as `libvulkan_kosmickrisp.dylib` and shipped inside the macOS build directory / iOS app `Frameworks/`. | `runtime/gpu/kosmickrisp/b628375-ios.patch` (two files, MIT) |
| **mesa-kosmickrisp** (build wrapper) | https://github.com/shadexternals/mesa-kosmickrisp | `af7dd0a35c071cecbfff32662675641d19e8e4db` | MIT, Copyright (c) 2026 shadPS4 Emulator Project (`LICENSE.txt`) | Meson options and the aarch64 cross file, read and replicated by `tools/build_ps4gpu.py` | `tools/build_ps4gpu.py` |
| **Vulkan loader** (`libvulkan.1.dylib`, Homebrew `vulkan-loader` 1.4.363.0) | https://github.com/KhronosGroup/Vulkan-Loader | Homebrew bottle | Apache-2.0 | Copied unchanged next to the macOS binary (iOS loads the ICD directly). | none |
| **Dear ImGui** (shadPS4 docking fork) | https://github.com/shadexternals/imgui | `7e1b65d26d52e9dd199d889c148c72184de647b4` ("1.93.0 WIP") | MIT, Copyright (c) 2014-2026 Omar Cornut (`LICENSE.txt`) | In-game settings menu; core + shadPS4's `imgui_impl_vulkan.cpp`. Built and linked. | `runtime/gpu/ps4gpu/menu.cpp`, `menu.h`, `menu_font.cpp`, `menu_gesture.h` use its API |
| **Noto Sans Regular** font | shadPS4 `src/imgui/renderer/fonts/NotoSans-Regular.ttf` | as shadPS4 | SIL OFL 1.1, Copyright 2022 The Noto Project Authors | Embedded in the menu at build time | none |
| **Barlow** fonts (Condensed Black, Semi Condensed SemiBold) | https://github.com/google/fonts (`ofl/barlowcondensed`, `ofl/barlowsemicondensed`) | `d50d12f162efc7bde4ce60f64b03949c56c9f317` | SIL OFL 1.1, Copyright 2017 The Barlow Project Authors (`runtime/gpu/ps4gpu/fonts/OFL.txt`) | Embedded in the menu at build time | none |
| **sirit** (SPIR-V emitter) | https://github.com/shadps4-emu/sirit | `fc2b42d5e57ee2f638676c0c02f7fd71934b596a` | BSD-3-Clause style, Copyright (c) 2019 sirit (`LICENSE.txt`) | Built and linked (`libsirit.a`) | none |
| **SPIRV-Headers** | https://github.com/KhronosGroup/SPIRV-Headers | `2acb319af38d43be3ea76bfabf3998e5281d8d12` | MIT-style Khronos license, Copyright (c) 2015-2024 The Khronos Group Inc. (`LICENSE`) | Headers for sirit | none |
| **Vulkan-Headers** | https://github.com/KhronosGroup/Vulkan-Headers | `ee3b5caaa7e372715873c7b9c390ee1c3ca5db25` | Apache-2.0 OR MIT, Copyright 2015-2023 The Khronos Group Inc. (`LICENSE.md`) | Headers | none |
| **VulkanMemoryAllocator** | https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator | `f378e7b3f18f6e2b06b957f6ba7b1c7207d2a536` | MIT, Copyright (c) 2017-2025 Advanced Micro Devices, Inc. (`LICENSE.txt`) | Header-only, used by video_core | none |
| **half** (IEEE half-precision) | https://github.com/ROCm/half | `1ddada225144cac0de8f6b5c0dd9acffd99a2e68` | MIT, Copyright (c) 2012-2017 Christian Rau (`LICENSE.txt`) | Header-only, used by video_core | none |
| **stb_image / stb_image_write** | shadPS4 `externals/stb` | as shadPS4 | MIT or public domain, Sean Barrett | Header-only | none |
| **renderdoc_app.h** | shadPS4 `externals/renderdoc` | as shadPS4 | MIT, Copyright (c) 2019-2024 Baldur Karlsson | Header-only | none |
| **{fmt}** | https://github.com/fmtlib/fmt | macOS: Homebrew `fmt` 12.2.1; iOS: tag 12.2.1, commit `208219daff58f2a7438f6931cc2ddc358acf33ef` | MIT with the binary-embedding exception (`LICENSE`) | Linked (dylib on macOS, static on iOS) | none |
| **xxHash** | https://github.com/Cyan4973/xxHash | macOS: Homebrew `xxhash` 0.8.4; iOS: v0.8.4, commit `c87183a77d67f7d37e3d2d1b7eaac5e7c695e4f0` | BSD-2-Clause for the library (`LICENSE`) | Linked | none |
| **Abseil** | https://github.com/abseil/abseil-cpp | macOS: Homebrew `abseil` 20260817.0; iOS: commit `2065f4ded0558c6f89fee67c8e5228feb4eb960e` | Apache-2.0 (`LICENSE`) | Linked (hash tables) | none |
| **Boost**, **robin-map** | Homebrew `boost` 1.92.0, `robin-map` 1.4.1 | as listed | BSL-1.0, MIT | Header-only | none |
| **magic_enum** | https://github.com/Neargye/magic_enum | v0.9.8, `1384769c66bd16ec9bb1353f45fe8ec8ccc12dbd` | MIT | Header-only | none |
| **FreeType** | macOS: Homebrew `freetype` 2.14.3; iOS: https://downloads.sourceforge.net/project/freetype/freetype2/2.14.3/freetype-2.14.3.tar.xz | SHA-256 `36bc4f1cc413335368ee656c42afca65c5a3987e8768cc28cf11ba775e785a5f` | FreeType License (FTL) or GPL-2.0 | Linked for the runtime's `libSceFreeType` emulation. FTL requires the credit line below in the documentation of a binary distribution. | none |
| **LibAtrac9** (shadps4-emu fork) | https://github.com/shadps4-emu/ext-LibAtrac9 | `946e05a9212976626a9f5e52f29c0a7202871f29` (PS4Recomp submodule) | MIT, Copyright (c) 2018 Alex Barney | ATRAC9 audio decoder, compiled to `libatrac9.a` | `libSceAjm` in the overlay uses it |
| **minimp3** | https://github.com/lieff/minimp3 | `ea99364f61c14656440e8d77e9c233ccf3124633` (PS4Recomp submodule) | CC0-1.0 | Header-only MP3 decoder in the runtime include path | none |
| **bcdec** | https://github.com/iOrange/bcdec | `80859ed3b7afb1c527a2a99d70c61457bea72d0c` | MIT or Unlicense, Copyright (c) 2022 Sergii Kudlai | BC1-BC7 partition tables and mode layouts were adapted into the Metal-compute renderer (`ps4_gcn_msl.mm`, comments mark the functions). That renderer is a selectable diagnostic, not the default. | `ps4_gcn_msl.mm` (in the overlay) |
| **Monocypher** | https://github.com/LoupVaillant/Monocypher | 4.0.3, commit `ab2b16dd619ad5f6979a4fbe69cfa324a6fcc35f` | BSD-2-Clause OR CC0-1.0, Copyright (c) 2017-2020 Loup Vaillant (in the files) | Encrypts the saves of CROSS-SAVE. `monocypher.c` and `monocypher.h` unchanged in the overlay (`pkg/runtime/core`), compiled in | none |
| **libcurl** (Linux) | https://curl.se | the system's | curl license (MIT style) | CROSS-SAVE opens the system's library when it is first used; not redistributed, no header used | none |
| **Apple frameworks** (Metal, Cocoa, UIKit, GameController, AudioToolbox, VideoToolbox, ...) | Apple | system | Apple SDK license | Linked system frameworks; not redistributed | none |

FreeType credit (FTL, section 3 of the license): *Portions of this software are copyright
(c) 2026 The FreeType Project (www.freetype.org). All rights reserved.*

## 2. Used to build (not part of the game binaries)

| Tool | Upstream / source | Pin | License | Used for |
| --- | --- | --- | --- | --- |
| Go (`x/arch` vendored in PS4Recomp) | https://go.dev, `golang.org/x/arch` v0.31.0 | `references/PS4Recomp/vendor` | BSD-3-Clause, Copyright 2015 The Go Authors | x86 decoder inside the translator |
| SPIRV-Cross | https://github.com/khronosgroup/spirv-cross | `aa217aeb6c9f0ace7a0ab233b28807edf45eb165` (PS4Recomp submodule) | Apache-2.0 (CC0/other texts in `LICENSES/`) | Referenced by the translator for the Metal-compute path; not linked in the default shadPS4 build |
| glslang (Homebrew 16.7.0; shadPS4 pins `ba16404`) | https://github.com/KhronosGroup/glslang | Homebrew | BSD-3-Clause and others (Homebrew lists GPL-3.0-or-later components in the package, none of it linked) | `glslangValidator` compiles host shaders to SPIR-V |
| LLVM 23.1.2, SPIRV-LLVM-Translator 23.1.2, Meson 1.12.1, CMake, Ninja, Python build modules mako 1.4.3 / packaging 26.3 / PyYAML 6.0.3 | Homebrew / PyPI | pinned in `tools/build_ps4gpu.py` | Apache-2.0 with LLVM exception; Apache-2.0; MIT; BSD/Apache | Building Mesa's code generators and KosmicKrisp |
| wshobson/agents `binary-analysis-patterns` skill | https://github.com/wshobson/agents | `46891e7e60da0e52baf1050b7b6391b64e84c6d9` | MIT (`.opencode/skills/binary-analysis-patterns/LICENSE`) | Agent guidance text only, imported verbatim |

## 3. Reference only (read, never built, never copied into shipped code)

| Project | Upstream | Pin | License | What it was used for |
| --- | --- | --- | --- | --- |
| shadPS4 history | https://github.com/shadps4-emu/shadPS4 | `references/shadPS4-upstream` at `e0a466753a1aacbc8db8253be685bf7ab4d9daae` | GPL-2.0-or-later | Checking newer commits for KosmicKrisp fixes (blobless, history only) |
| GPCS4 | https://github.com/Inori/GPCS4 | `88480de36f983c66f7dd2c5951fead1a740d47a5` | GPL-3.0 | Hardware register values and tiling math read as cross-check **facts**; no GPCS4 code is in this repository (see section 4) |
| Kyty | https://github.com/InoriRus/Kyty | `4733b7e1c91b10554a52007903d74dc76c39a230` | MIT | PS4 emulator design reading |
| fpPS4 | https://github.com/red-prig/fpPS4 | `04cefd43e6fddd1ab033e7980cd356d14c964905` | LGPL-2.1 | PS4 emulator design reading |
| OpenOrbis PS4 Toolchain | https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain | `0a1aaf9dd4a92695538bdeb09fb056d06dd11725` | GPL-3.0 | Headers and documentation of the PS4 ABI (read only; nothing built) |
| bloodborne_pc | https://github.com/Supermedo/bloodborne_pc | `e0761196535bac06e5d5beb1c43da5124a06dd4c` | GPL-2.0 (GPL-2.0-or-later declarations) | Model for putting shadPS4's GPU stack behind shims in a recompiled PS4 game (decision 0004), launcher and menu ideas |
| ZeldaWWHDRecomp | https://github.com/ZeldaWWHDRecomp/ZeldaWWHDRecomp | `5bd090b223ea105e575dea5639c629f1998f04f2` | MPL-2.0 | Apple AOT host patterns, input-map-as-data design |
| Mod-Compendium | https://github.com/tge-was-taken/Mod-Compendium | `6b0dc2e04c187b3537bf7db9962d5d6f9f1dd584` | GPL-2.0 | Persona game-data formats (future reference) |
| Mesa AMD registers (sparse) | https://gitlab.freedesktop.org/mesa/mesa | `5c80eda3f1c0ac7cb80b0597473ae83da4b97c08` | MIT for the files used | GFX7 register definitions (`gfx7.json`, `sid.h`) as facts for the Metal-compute renderer |
| AMD Southern Islands ISA manual | https://www.x.org/docs/AMD/old/AMD_Southern_Islands_Instruction_Set_Architecture.pdf | SHA-256 `781e4e97...5d8` | published by AMD for public use, no license file | GCN instruction semantics |
| XNU excerpts (7 files) | https://github.com/apple-oss-distributions/xnu tag `xnu-12377.121.6` | SHA-256 list in section 6 | Apple Public Source License 2.0 | iOS address-space and memory-limit policy (decisions 0005, 0008); nothing copied |
| ps4libdoc, PS4 community research | https://github.com/idc/ps4libdoc | (PS4Recomp's NID data) | see upstream | Credited by PS4Recomp; no direct use here |
| Web notes on the PS Vita Persona Dancing touch controls; Apple iPhone Duo pages | listed in section 6 | n/a | n/a | Touch-control and iPhone Duo layout design, read only |

## 4. Licensing consequences for distribution

1. **The combined binary is a GPL work.** shadPS4 (GPL-2.0-or-later) and PS4Recomp (GPL-2.0)
   source is compiled into every game binary. The binary may be conveyed only under the GPL
   (GPL-2.0 is the common denominator: PS4Recomp's `LICENSE` is GPL-2.0 and most of its files
   carry no "or later" grant), with the **complete corresponding source** offered to every
   recipient: this repository, the three patches, and the pinned third-party revisions listed in
   this file. The translated game code (`generated/`) is game-derived and cannot be conveyed at
   all. That is why the shared app is game-free and each user builds the game locally.
2. **Do not copy code from GPL-3.0-only references** (GPCS4, OpenOrbis) into the shipped tree:
   GPL-3.0-only is not compatible with GPL-2.0. Facts (register values, constants, ABI numbers)
   cross-checked against several sources are fine; transliteration is not. The tiling test
   reference `tests/runtime/tiling_reference.c` is written from shadPS4 sources only
   (GPL-2.0-or-later; provenance in its header) and is never linked into a shipped target.
3. **LGPL-2.1 (fpPS4), MPL-2.0 (ZeldaWWHDRecomp)** are reference only here; copying their code
   would bring their file-level obligations.
4. **Permissive components** (MIT, BSD, Apache-2.0, BSL-1.0, CC0, OFL, FTL, zlib) need their
   copyright and license texts to accompany binary distributions. A shared app must ship the files
   listed in section 5 (for example in `Contents/Resources/licenses/`). FTL additionally needs the
   credit line above. Apache-2.0 components (Abseil, Vulkan loader, Vulkan-Headers option) require
   the license text and any NOTICE files.
5. **Mesa** is a collection of components under different licenses; check `docs/license.rst` and
   per-file SPDX tags of the pinned Mesa before shipping `libvulkan_kosmickrisp.dylib`, since it
   statically links more of Mesa than the KosmicKrisp directory (NIR, util, vulkan runtime).
6. **iOS**: GPL-2.0 is incompatible with the App Store's terms. This project builds a personal,
   locally signed IPA for sideloading and never distributes it; do not publish an IPA.
7. **Trademarks and game IP**: "PlayStation", "Persona" and related names belong to their owners.
   This project is not affiliated with Sony Interactive Entertainment, ATLUS or SEGA.

## 5. License files to ship with a binary distribution

Paths are inside the pinned checkouts under `references/` after `python3 tools/bootstrap.py`.
Component and revision are in the tables above.

| Component | License file(s) |
| --- | --- |
| PS4Recomp | `PS4Recomp/LICENSE`, `PS4Recomp/vendor/golang.org/x/arch/LICENSE` |
| shadPS4 | `shadPS4/LICENSE`, `shadPS4/LICENSES/` (GPL-2.0-or-later, MIT, BSD-3-Clause, BSL-1.0, CC0-1.0, OFL-1.1), `shadPS4/REUSE.toml` (copyright of FSR 1, stb, renderdoc, Noto) |
| Mesa / KosmicKrisp | `mesa-kosmickrisp/externals/mesa/docs/license.rst`, `mesa-kosmickrisp/externals/mesa/licenses/`, `mesa-kosmickrisp/LICENSE.txt` |
| Dear ImGui | `imgui/LICENSE.txt` |
| Barlow | `runtime/gpu/ps4gpu/fonts/OFL.txt` (in this repository) |
| Monocypher | the head of `pkg/runtime/core/monocypher.c` in the overlay |
| sirit | `sirit/LICENSE.txt` |
| SPIRV-Headers | `SPIRV-Headers/LICENSE` |
| Vulkan-Headers | `Vulkan-Headers/LICENSE.md`, `Vulkan-Headers/LICENSES/` |
| VulkanMemoryAllocator | `VulkanMemoryAllocator/LICENSE.txt` |
| half | `half/LICENSE.txt` |
| bcdec | `bcdec/LICENSE` |
| LibAtrac9, minimp3, SPIRV-Cross | `local/ps4recomp-full/3rdparty/{libatrac9/LICENSE, minimp3/LICENSE, spirv-cross/LICENSE}` |
| fmt, xxHash, Abseil (iOS static builds) | `build/ps4gpu/deps/{fmt/LICENSE, xxHash/LICENSE, abseil-cpp/LICENSE}` after `build_ps4gpu.py build-ios` |
| FreeType | `LICENSE.TXT`, `docs/FTL.TXT` in the FreeType 2.14.3 source tarball (`build/ios/src/`) |
| magic_enum | `magic_enum/LICENSE` |
| Vulkan loader, Boost, robin-map, fmt, xxHash, Abseil (macOS) | the Homebrew formulas' license files (`brew --prefix <formula>`) |
| Project code | `LICENSE` (GPL-2.0-only, chosen by the owner on 2026-10-16) |

## 6. Reference retrieval records

This section replaces the maintainer's local, untracked `references/SOURCES-added.md`, which
older decisions and review records cite. Revisions and licenses of the checkouts are in the
tables above; `python3 tools/bootstrap.py --references` fetches them at those pins.

- Shallow clones (`--depth 1`, no submodules) retrieved 2026-10-10: GPCS4, Kyty, fpPS4,
  OpenOrbis PS4 Toolchain (nothing built or run; headers and documentation only), bcdec (header
  read; tables adapted as noted in section 1), Mesa AMD (`--filter=blob:none --sparse`, only
  `src/amd/registers` and `src/amd/common`; MIT per the files' SPDX headers, no top-level license
  file in the sparse checkout).
- shadPS4 GPU dependencies (decision 0004, 2026-10-11): mesa-kosmickrisp, Mesa (KosmicKrisp),
  sirit, SPIRV-Headers, Vulkan-Headers, VulkanMemoryAllocator, half, at the revisions shadPS4
  `c9018ee` pins as submodules; nothing in them was modified.
- shadPS4 upstream history (2026-10-12): blobless clone, history only, to look for KosmicKrisp
  fixes after `c9018ee` (none found). Dear ImGui (shadPS4 fork, 2026-10-12) for the settings menu.
- AMD Southern Islands ISA manual: fetched from the x.org mirror (the amd.com host was
  unreachable), 2,222,228 bytes, SHA-256
  `781e4e971104e50d1eb0a4bd8f375c3184a075953524ecb92147fbf8455265d8`. The Sea Islands manual
  could not be retrieved.
- FreeType 2.14.3 tarball for the iOS build: SHA-256 in section 1 (the value Homebrew's formula
  pins for the same URL; `tools/ios_build.py` refuses other content).
- XNU excerpts, tag `xnu-12377.121.6`, seven single files fetched 2026-10-13 from
  `raw.githubusercontent.com/apple-oss-distributions/xnu/xnu-12377.121.6/<path>`, read only, for
  decisions 0005 and 0008. SHA-256:

```
ecec070f1cb5139f3681d7a95167a4bfe8f034f6fd1cc58bda5d9b447d85e045  bsd/kern/kern_exec.c
1ff7c0bece16f400e65da81aa84e39d731fc1b6b663f39f7569513beec7a25f0  bsd/kern/kern_memorystatus.c
234fe095dd92cbea6135d56781619b44ccf17fe6ffd95c9c8fa06f7bb1fd4e30  bsd/kern/mach_loader.c
90312d444fae75ef692106aa0ce755bfcf046395fe39d0c8bda72077d2adb9f0  osfmk/arm/pmap/pmap.c
6b84a52d8a387f51f9cb8db1952fc10ef89c93bb2a7daa919bf38c7d6315b8fe  osfmk/arm64/sptm/pmap/pmap.c
26187787a868e33b75c2a5e5e289166ccf442589eac163f7d3e18954bfcf5d36  osfmk/mach/arm/vm_param.h
10bcbdaec50dbedc6b8f6d8348c640d773cd506609998825202dfe7f823fa784  osfmk/vm/vm_map.c
```

- Web reading, nothing downloaded or copied (secondary evidence; the executable's own behavior
  is the primary evidence):
  - PS Vita Persona Dancing touch controls (2026-10-14), for the touch design:
    https://giantbomb.com/wiki/Games/Persona_3_Dancing_in_Moonlight,
    https://gematsu.com/2015/04/persona-4-dancing-all-night-note-types-fever-system-more-detailed,
    https://www.siliconera.com/2015/07/17/persona-4-dancing-all-nights-bug-fix-and-other-adjustments-to-be-made-soon/,
    https://outcyders.net/parents-guide/persona-4-dancing-all-night.
  - iPhone Duo support (2026-10-24): https://www.apple.com/uk/iphone-duo/specs/,
    https://developer.apple.com/videos/play/tech-talks/111461/,
    https://developer.apple.com/videos/play/tech-talks/111463/,
    https://developer.apple.com/videos/play/tech-talks/111464,
    https://developer.apple.com/forums/thread/847644,
    https://technologymagazine.com/news/iphone-duo-apples-first-foldable-iphone-marketed-at-1-999;
    plus the iOS 27.1 SDK UIKit headers (`UIHinge.h`, `UIHingeInteraction.h`,
    `UIViewReservedRegion.h`, `UIViewController.h`, `UIVerticalBarEdge.h`, `UIWindowScene.h`,
    `UISheetPresentationController.h`) and the simulator's iPhone Duo device type.
- Not vendored, used only locally: Homebrew packages listed in sections 1 and 2 (plus probe-only
  spirv-tools, spirv-cross, vulkan-headers, vulkan-tools, vulkan-validationlayers, molten-vk and
  nlohmann-json), and Python modules (pillow, numpy, scipy) for analysing local captures.

Credits for the people behind these projects are in `README.md`. If you find something missing
or wrong here, please open an issue: it is a bug.
