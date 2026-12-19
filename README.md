# Persona Dancing Recomp

A static recompilation of the PS4 version of **Persona 3: Dancing in Moonlight** (P3D) to
native Apple ARM64. The game's AMD64 code is translated ahead of time to C and compiled with
Apple's toolchain; there is no emulator, no JIT and no runtime code generation. The PS4 system
libraries are replaced by a host runtime, and the GPU work is executed by shadPS4's video core
on Metal through the KosmicKrisp Vulkan driver.

P3D is the target. Persona 5: Dancing in Starlight (P5D) is planned on the same architecture
with its own, independently verified profile; today only its package metadata is inventoried.

## Quick start (macOS, Apple silicon)

1. Download the `PersonaDancingRecomp-<version>-nightly-<date>-<commit>.zip` asset of the [nightly release](https://github.com/bar-shemtov/PersonaDancingRecomp/releases/tag/nightly) (or `PersonaDancingRecomp-<version>.zip` of a [versioned release](https://github.com/bar-shemtov/PersonaDancingRecomp/releases), once there is one) and unzip it.
2. Move `Persona Dancing Recomp.app` to Applications, right-click it and choose Open (if macOS still refuses: System Settings > Privacy & Security > Open Anyway).
3. Choose the folder of your own decrypted game ([what you need](docs/user/game-files.md)); the app builds the game in about a minute and starts it.

Release status: GitHub Actions rebuilds the game-free app from every change to `main` and publishes it as the
`nightly` prerelease, replacing the previous one; no versioned release yet. If the nightly link shows nothing,
it has not been built yet: build the app yourself ([packaging](docs/dev/building.md#package-the-macos-app)).
Details: [macOS app](docs/user/macos-app.md), [release process](docs/dev/release-process.md).

## Quick start (Linux x86-64, experimental)

1. Install a C compiler once (`sudo apt install build-essential`, `sudo dnf install gcc glibc-devel` or `sudo pacman -S --needed base-devel`).
2. Download the `…-x86_64.AppImage` asset of the [nightly release](https://github.com/bar-shemtov/PersonaDancingRecomp/releases/tag/nightly), `chmod +x` it and run it.
3. Choose the folder of your own decrypted game; the launcher builds the game and starts it. Details: [Linux AppImage](docs/user/linux-app.md).

## Legal note: you need your own copy of the game

**This repository contains no game code, assets, keys or DLC, and a shared build never will.**
To build the game you must own Persona 3: Dancing in Moonlight for PS4 and supply your own
decrypted dump: the extracted game folder, and optionally the extracted DLC folders. You dump
and decrypt it yourself. This project neither provides nor fetches dumping, extraction or
decryption tools, and does not distribute game files or keys. The tools reject encrypted input
instead of guessing. Everything derived from your files (extracted
data, translated source, guest memory images, built games, saves) stays in ignored folders on
your machine. Do not share those outputs.

This is an independent research and preservation project. It is not affiliated with or
endorsed by Sony Interactive Entertainment, ATLUS or SEGA. Game and platform names belong to
their owners.

## Status

Results are tracked separately (compiles, links, runs, boots, plays, matches the original):

| Target | State |
| --- | --- |
| P3D on macOS (Apple Silicon) | **Playable**: boots to the title, menus, story events, songs, results, DLC costumes and songs, saves. Mouse in menus, keyboard and controllers, in-game settings menu, frame caps up to 240 Hz, render resolution up to 4K, FSR 1 upscaling, FXAA, anisotropic filtering. See [local PRs 0010 to 0018](docs/reviews/README.md) and [settings and controls](docs/user/settings-and-controls.md). |
| P3D on iPad (Pro 11-inch M5) and iPhone (Air) | **Playable** from a locally built, sideloaded app, with and without the Increased Memory Limit entitlement; touch for the game's menus and for songs. Checked by the user on the devices: 60 fps over a 20 minute iPad session, saves, DLC, sharp native resolution. Some touch features are only verified with scripted input; see the [device checklist](docs/dev/ios-device-checklist.md) and [decisions 0005, 0008, 0009](docs/decisions/). |
| P5D | Builds and boots on Linux without hooks. Scripted input reaches the tutorial stage. No song completed yet; not built for Apple platforms. [Plan](docs/dev/p5d-plan.md). |

Known limits: correctness is checked by playing and by targeted fixtures, not proven for every
code path; unsupported instructions, imports and dispatch targets stop the game with a
diagnostic instead of being skipped. Short frame-rate dips after saving and in a few
transitions are listed in [settings and controls](docs/user/settings-and-controls.md#known-limits). Hardware and software tested:
Apple Silicon Macs (M1 Pro and later), macOS 26+, iOS 26+.

## The easy way: the app

If you only want to play, use the project app rather than the developer flow. It is published on the
[GitHub Releases page](https://github.com/bar-shemtov/PersonaDancingRecomp/releases) (the [nightly](https://github.com/bar-shemtov/PersonaDancingRecomp/releases/tag/nightly) build; see the
release status above):

- [macOS app](docs/user/macos-app.md): a game-free app that builds the game on first launch from
  your own files and can build your personal iOS package.
- [iOS app](docs/user/ios-app.md): installing the personal IPA on your iPad or iPhone.
- [Linux AppImage](docs/user/linux-app.md): the same launcher for Linux x86-64 (experimental).

Problems with the app or the game files: [troubleshooting](docs/user/troubleshooting.md). What the
app needs from your copy of the game: [your game files](docs/user/game-files.md).

## Repository layout

```
README.md, THIRD_PARTY_NOTICES.md   this file; credits and licenses of everything we use
AGENTS.md / CLAUDE.md               project work instructions (rules for contributors and agents)
docs/                               tracked: decisions/ (numbered ADRs), reviews/ (historical local PR records),
                                    dev/ (strategy, git workflow, checklists), user/ (app guides, settings)
tools/                              tracked: bootstrap, intake, build and run tools, oracles
runtime/                            tracked: our host runtime pieces
  boot/                               patch against PS4Recomp + the P3D executable profile (hooks)
  gpu/                                libps4gpu: our C interface, presenter, settings menu, shims,
                                      patches against shadPS4 and Mesa/KosmicKrisp
  modules/                           runtime modules we own (fibers)
apps/                               tracked: macos-launcher/ (the Mac app), ios/ (Info.plist, entitlements, settings preview)
tests/                              tracked: runtime/ (fixtures and harnesses), tools/ (unit tests)
.opencode/, .claude/                tracked: agent skills and agent definitions (no game data)

references/                         IGNORED: pinned third-party sources fetched by tools/bootstrap.py
game-files/                         IGNORED: optional place for your own PS4 packages (metadata inventory only)
local/                              IGNORED: everything extracted or derived from your game, fixtures,
                                    the patched translator checkout, test saves, agent checkpoints
generated/                          IGNORED: translated game source and the built games
                                    (generated/p3d/<name>/ps4_app, generated/ios/<name>/*.app, *.ipa)
build/, build-*/, artifacts/        IGNORED: build trees and staged libraries (build/ps4gpu/stage)
ps4gpu-user/                        IGNORED: per-user GPU cache written when running from the tree
```

**Where your game files go.** Your extracted game folder (the one with `eboot.bin` and `sce_sys`) can
stay anywhere: pass it with `full_boot_build.py --game <folder>`, which writes the prepared executable
into the build output. Without `--game` the tools use an optional default layout:

```
local/p3d/intake-1/
    extracted/CUSA12636/              your extracted game folder, copied here
    elf-v4/eboot.elf                  the prepared executable (tools/ps4_intake.py prepare)
```

`.gitignore` covers `game-files/`, `references/`, `local/`, `generated/`, `build/`, `build-*/` and
`artifacts/`. Nothing under those folders may ever be committed or shared.

## Building from source

Requirements (Apple Silicon, macOS 26+, Xcode, Homebrew packages, Go, Python) and the build
steps for macOS and iOS are in [docs/dev/building.md](docs/dev/building.md). In short:
`python3 tools/bootstrap.py --check`, then `bootstrap.py`, `build_ps4gpu.py build`,
`full_boot_build.py --game <your game folder> --output generated/p3d/my-build` and `run_p3d.py`.
Contributors: see [CONTRIBUTING.md](CONTRIBUTING.md). New agents can start with the
[current review, priorities and starter prompt](docs/dev/agent-handoff.md).

## Settings and controls

Open **CONFIG → PORT** for quick settings, Display, System and saves, DLC and
Custom controls. Choose **OK** to save quick settings. The other pages save
independently. Shortcuts include F1 on macOS and Linux, holding L3+R3 for one
second, and a long press on the pause button or a two-finger hold on touch devices.
See [settings and controls](docs/user/settings-and-controls.md) for bindings and file locations.

For development, the [P3D function guide](docs/dev/p3d-functions.md) traces CONFIG,
pad input and list navigation. The [hook index](docs/dev/p3d-hook-index.md) links
guest addresses to the corresponding runtime code and tests.

## Credits

Persona Dancing Recomp stands on the work of others; **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)**
has the full list with versions and licenses. In short:

- **PS4Recomp** (wie-project): the AMD64-to-C translator and runtime this project extends.
- **shadPS4** and its contributors: the PS4 GPU stack (Liverpool command processor, shader
  recompiler, Vulkan rasterizer), the FSR 1 pass, and the PS4 system behavior we read; plus the
  libraries it uses: sirit, Dear ImGui (Omar Cornut), Vulkan-Headers, SPIRV-Headers,
  VulkanMemoryAllocator (AMD), half, {fmt}, xxHash, Abseil, stb, renderdoc_app.h, Noto Sans.
- **Mesa and KosmicKrisp** (LunarG, Google, the Mesa community) and the shadPS4 team's
  `mesa-kosmickrisp` build wrapper: Vulkan on Metal.
- **AMD FidelityFX FSR 1**, **LibAtrac9** (Alex Barney), **minimp3** (lieff), **FreeType**, **bcdec**
  (iOrange).
- Reference reading: GPCS4, Kyty, fpPS4, OpenOrbis, bloodborne_pc, ZeldaWWHDRecomp,
  Mod-Compendium, AMD's ISA documentation, Apple's open-source XNU.

Licensing: the translator and GPU code are GPL, so the combined binaries are GPL works; this is
why shared builds contain no game data and why source must accompany any distribution. The project's
own code is licensed under GPL-2.0-only (`LICENSE`), matching PS4Recomp; see THIRD_PARTY_NOTICES.md
section 4.

## Documentation map

- [Contributing](CONTRIBUTING.md), [work instructions](AGENTS.md), [strategy](docs/dev/strategy.md), [Git and pull request workflow](docs/dev/git-workflow.md)
- Decisions: [0001 AOT slice](docs/decisions/0001-apple-aot-slice.md),
  [0002 macOS first](docs/decisions/0002-full-macos-before-ios.md),
  [0003 Metal compute renderer](docs/decisions/0003-gcn-compute-renderer.md),
  [0004 shadPS4 GPU](docs/decisions/0004-shadps4-gpu-spike.md),
  [0005 iOS port](docs/decisions/0005-ios-port.md),
  [0006 high frame rate](docs/decisions/0006-high-frame-rate.md),
  [0007 upscaling and graphics options](docs/decisions/0007-upscaling-and-graphics-options.md),
  [0008 iOS without the memory entitlement](docs/decisions/0008-ios-without-memory-entitlement.md),
  [0009 iPhone GPU lockup](docs/decisions/0009-iphone-gpu-lockup.md),
  [0010 distribution without game code](docs/decisions/0010-distribution-without-game-code.md),
  [0012 Linux AppImage](docs/decisions/0012-linux-appimage.md)
- Review records: [docs/reviews/](docs/reviews/README.md) (historical records 0001–0025)
- User: [macOS app](docs/user/macos-app.md), [iOS app](docs/user/ios-app.md), [Linux AppImage](docs/user/linux-app.md),
  [your game files](docs/user/game-files.md), [settings and controls](docs/user/settings-and-controls.md),
  [troubleshooting](docs/user/troubleshooting.md)
- Developer: [glossary](docs/dev/glossary.md), [building](docs/dev/building.md), [architecture](docs/dev/architecture.md),
  [translator overlay](docs/dev/translator-overlay.md), [game intake](docs/dev/game-intake.md), [testing](docs/dev/testing.md),
  [release process](docs/dev/release-process.md), [iOS app internals](docs/dev/ios-app-internals.md)
- [iOS device checklist](docs/dev/ios-device-checklist.md),
  [GPU stack](runtime/gpu/README.md), [reference assessment](docs/dev/reference-assessment.md)
- History (superseded by the above but kept as evidence): [M1 intake](archive/docs/intake-status.md),
  [M2 AOT slice](archive/docs/m2-status.md), [full macOS status](archive/docs/full-macos-status.md),
  [repository reorganization proposal](archive/docs/repo-reorganization-proposal.md)
