# Persona Dancing Recomp

A native port of **Persona 3: Dancing in Moonlight** (PS4) to Mac, iPhone and iPad.

The game's PS4 code is translated ahead of time into C and compiled with Apple's toolchain.
There is no emulator and no JIT. A host runtime replaces the PS4 system libraries, and
shadPS4's video core draws the game on Metal through the KosmicKrisp Vulkan driver.

You need your own copy of the game. This repository contains no game code or assets.

## Status

| Platform | State |
| --- | --- |
| macOS, Apple silicon | Playable: story, songs, DLC, saves, controllers, up to 4K and 240 Hz |
| iPhone and iPad | Playable from a personal sideloaded build, with touch controls |
| iPhone Duo | Playable open and closed, with a two-screen portrait layout and an editable pad |
| Linux x86-64 | Experimental: reaches the story with scripted input; songs untested |
| Persona 5: Dancing in Starlight | Early: boots on Linux to the tutorial; no song completed |

Only the US release of P3D (CUSA12636, version 01.00) is supported. Code the port does
not handle stops the game with an error instead of being skipped. Correctness is checked
by playing and by targeted tests, not proven for every code path.

## Play it

**macOS** (Apple silicon, macOS 26 or later)

1. Download the macOS zip from the [nightly release](https://github.com/bar-shemtov/PersonaDancingRecomp/releases/tag/nightly).
2. Move `Persona Dancing Recomp.app` to Applications. Right-click it and choose **Open**.
3. Choose your decrypted game folder. The app builds the game in about a minute, then starts it.

**iPhone and iPad:** the Mac app builds a personal package for your device. See the
[iOS guide](docs/user/ios-app.md).

**Linux:** download the AppImage from the same release. See the [Linux guide](docs/user/linux-app.md).

More help: [your game files](docs/user/game-files.md),
[settings and controls](docs/user/settings-and-controls.md),
[troubleshooting](docs/user/troubleshooting.md).

## Your game files

You must own the game and dump and decrypt it yourself. This project does not provide
dumping or decryption tools, keys, game files or DLC, and it rejects encrypted input.
Everything built from your files stays in ignored folders on your machine. Don't share it.

This is an independent preservation project, not affiliated with or endorsed by Sony
Interactive Entertainment, ATLUS or SEGA.

## Build from source

You need an Apple silicon Mac with Xcode, Homebrew, Go and Python.
[Building](docs/dev/building.md) has the details. In short:

```sh
python3 tools/bootstrap.py --check
python3 tools/bootstrap.py
python3 tools/build_ps4gpu.py build
python3 tools/full_boot_build.py --game <your game folder> --output generated/p3d/my-build
python3 tools/run_p3d.py
```

Contributors should read [CONTRIBUTING.md](CONTRIBUTING.md) and the
[development starting point](docs/dev/agent-handoff.md).

## Repository layout

| Path | Contents |
| --- | --- |
| `tools/` | Intake, build, packaging and run tools |
| `runtime/` | Host runtime, the translator patch and P3D profile, the GPU library |
| `apps/` | The Mac launcher and iOS app files |
| `tests/` | Game-free fixtures and tool tests |
| `docs/` | [User guides](docs/user/), [developer docs](docs/dev/), [decisions](docs/decisions/), [past reviews](docs/reviews/README.md) |

These folders are ignored and must never be committed or shared:

| Path | Contents |
| --- | --- |
| `local/` | Your extracted game, prepared executable, test saves and fixtures |
| `generated/` | Translated game source and built games and packages |
| `game-files/` | Optional place for your PS4 packages |
| `references/` | Pinned third-party sources fetched by `tools/bootstrap.py` |
| `build/`, `build-*/`, `artifacts/` | Build trees and staged libraries |
| `ps4gpu-user/` | GPU cache written when running from the source tree |

## Credits and license

This project builds on:

- **PS4Recomp** (wie-project): the AMD64-to-C translator and runtime this port extends.
- **shadPS4**: the PS4 GPU stack, shader recompiler and FSR 1 pass.
- **Mesa and KosmicKrisp**: Vulkan on Metal.
- **LibAtrac9**, **minimp3**, **FreeType**, **bcdec**, **Dear ImGui** and others.

[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) lists every component with its version
and license. The project's own code is GPL-2.0-only ([LICENSE](LICENSE)). Builds combine
GPL code, so source must accompany any distribution.
