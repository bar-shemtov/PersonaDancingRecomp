# Persona Dancing Recomp

Native ports of **Persona 3: Dancing in Moonlight** and **Persona 5: Dancing in Starlight** (PS4)
for macOS, iOS, iPadOS and Linux. With both games, each can also play the other's songs.

The games' PS4 code is translated ahead of time into C and compiled for each platform as a
native program. There is no emulator and no JIT. A host runtime replaces the PS4 system
libraries, and shadPS4's video core draws them through Vulkan: natively on Linux, and
on Metal through the KosmicKrisp driver on Apple devices.

You need your own copy of each game you want to play. This repository contains no game code or assets.

## Status

| | State |
| --- | --- |
| macOS, Apple silicon | Both games playable: songs, SOCIAL, DLC, saves and controllers, up to 4K, and 120 fps during songs |
| iPhone and iPad | P3D playable from a personal sideloaded build, with touch controls and P5D's songs. P5D as its own app is untested |
| iPhone Duo | Playable open and closed, with a two-screen portrait layout and an editable pad |
| Linux x86-64 | New: P5D played by hand; P3D has had less testing |
| Both games together | Each game can play the other's 25 songs with its dancers, outfits and DLC, if you have both; [how to add it](docs/user/settings-and-controls.md#songs-of-the-other-game) |
| Cross-save | The games' own CROSS-SAVE menu between your devices, with [a small server you host](docs/user/settings-and-controls.md#cross-save) |
| Persona 4: Dancing All Night | Optional: either game can also play its songs with their dancers, outfits and DLC; [how to add it](docs/user/settings-and-controls.md#persona-4s-songs) |

Only the US releases, version 01.00, are supported: P3D (CUSA12636) and P5D (CUSA12380), and
Persona 4: Dancing All Night (CUSA12112) for its songs. Code the port does
not handle stops the game with an error instead of being skipped. Correctness is checked
by playing and by targeted tests, not proven for every code path.

## Play it

**macOS** (Apple silicon, macOS 26 or later)

1. Open the [releases page](https://github.com/bar-shemtov/PersonaDancingRecomp/releases) and download the `…-macos-arm64.dmg` from the newest release.
2. Open it and drag the app onto Applications. Start the app once, then allow it under System Settings > Privacy & Security with **Open Anyway**.
3. Add your decrypted game folder, for one game or both, and click **Build**. It takes about a minute; then click **Play**.

**iPhone and iPad:** the Mac app builds a personal package for your device. See the
[iOS guide](docs/user/ios-app.md).

**Linux** (x86-64, glibc 2.28 or later, a Vulkan driver)

1. Install a C compiler once, for example `sudo apt install build-essential` or `sudo dnf install gcc glibc-devel`.
2. Download the `…-linux-x86_64.AppImage` from the same release, make it executable and run it.
3. Add your decrypted game folder, for one game or both, click **Build**, then **Play**.

The [Linux guide](docs/user/linux-app.md) covers other distributions and FUSE.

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

For Linux, see the [Linux port](docs/dev/linux-port.md) (`tools/linux_build.py`).

For macOS and iOS you need an Apple silicon Mac with Xcode, Homebrew, Go and Python.
[Building](docs/dev/building.md) has the details. In short:

```sh
python3 tools/bootstrap.py --check
python3 tools/bootstrap.py
python3 tools/build_ps4gpu.py build
python3 tools/full_boot_build.py --game <your game folder> --output generated/p3d/my-build
python3 tools/run_p3d.py
```

Contributors should read [CONTRIBUTING.md](CONTRIBUTING.md) and the
[development starting point](docs/dev/agent-handoff.md). See also [testing](docs/dev/testing.md#controlling-the-game),
[combining the two games](docs/dev/combined-games.md) and
[game IDs](docs/dev/game-ids.md) for songs, dancers and modifiers.

## Repository layout

| Path | Contents |
| --- | --- |
| `tools/` | Intake, build, packaging and run tools |
| `runtime/` | Host runtime, the translator patch and game profiles, the GPU library |
| `server/` | The [cross-save server](server/cross-save/README.md) |
| `apps/` | The Mac and Linux launchers and iOS app files |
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
