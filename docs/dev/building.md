# Building from source

Developer flow for macOS and iOS. The experimental Linux build is described in the [Linux port](linux-port.md). If you only want to play, use the
[macOS app](../user/macos-app.md) instead. Commands run from the repository root and every
tool prints `--help`. Test commands are in [testing](testing.md); how the translator overlay is
applied is in [translator overlay](translator-overlay.md); terms are in the [glossary](glossary.md).

## Requirements

- An Apple Silicon Mac running macOS 26 or newer. Metal 4 (needed by KosmicKrisp) sets the floor.
- Xcode 26 or newer with the macOS SDK; the iOS 27.1+ SDK for iOS builds (tested with Xcode 27.1 and 27.2).
  Run `sudo xcodebuild -license accept` once.
- [Homebrew](https://brew.sh) in `/opt/homebrew` with: `cmake ninja meson llvm
  spirv-llvm-translator glslang vulkan-loader boost fmt xxhash abseil robin-map
  freetype`. The GPU build checks the exact recorded versions (`tools/build_ps4gpu.py`
  `BREW_PINS`; a Homebrew revision such as `1.92.0_1` matches pin `1.92.0`);
  `--allow-brew-drift` accepts others and records them.
- Go 1.27.1 or newer (the pinned PS4Recomp `go.mod` requires `go 1.27.1`; `brew install go`), used with
  `GOTOOLCHAIN=local`.
  The build tools never download a toolchain.
- Python 3.11 or newer and Git. Disk: about 5 GB for the pinned sources (Mesa is the largest) and
  build trees, plus room for your game dump and its extraction.
- For iOS: an iPad or iPhone on iOS 26+, a way to sign and install (SideStore, AltStore, or a
  paid or free developer account with `xcrun devicectl`).

Run `python3 tools/bootstrap.py --check` to check the local toolchain. For iOS, add
`--ios`, which requires the iOS 27.1 SDK or newer, the same floor as both IPA
builders, even when targeting iOS 26. The macOS SDK floor stays 26.0 (Metal 4).
Device signing and gameplay are separate checks.


## Build from source (macOS)

Commands run from the repository root. Each tool prints `--help`.

You need your own decrypted, extracted game folder: the folder with `eboot.bin` and
`sce_sys/param.sfo` (CUSA12636, version 01.00; see [your game files](../user/game-files.md)). It can
stay wherever it is; the tools only read it.

```sh
# 1. Fetch the pinned third-party sources and verify the toolchain (nothing is built or run).
python3 tools/bootstrap.py --check      # what is missing?
python3 tools/bootstrap.py              # fetch what is missing, create local/ps4recomp-full
                                        # (PS4Recomp + our boot patch), verify; ends with the next step

# 2. GPU stack: shadPS4 video core + KosmicKrisp, patched and built (builds Mesa: 2-10 minutes).
python3 tools/build_ps4gpu.py build

# 3. Prepare the executable from your game folder, translate the game and build the native app.
python3 tools/full_boot_build.py --game /path/to/CUSA12636 --output generated/p3d/my-build

# 4. Play (the game folder is taken from the build).
python3 tools/run_p3d.py
```

`full_boot_build.py --game` checks the folder (title id, decrypted `eboot.bin`, the executable
version the hooks file is pinned to) and writes the prepared executable to
`generated/p3d/my-build/input/eboot.elf` with `preparation.json`, using the same SELF-to-ELF
reconstruction as `tools/ps4_intake.py prepare` and the app's `recomp-builder prepare-elf`. On the
test Mac the build (translate, compile, link) took about 80 seconds.

`run_p3d.py --list` shows the builds, `--dry-run` shows what would run, `--build DIR` picks one,
`--app-dir DIR` overrides the game folder. Quit with Cmd-Q or Esc and confirm. Lower the optimization
for debugging with `full_boot_build.py --opt 0`. `python3 tools/refresh_boot_overlay.py --check` and
`python3 tools/build_ps4gpu.py check-patch` verify that the tracked patches still reproduce the
working trees.

`--other-game /path/to/CUSA12380` (or P3D's folder in a P5D build) gives the other game's songs and SOCIAL
events [their own display](combined-games.md#the-display-of-each-song-and-event). It copies code, so adding the
game later needs a new build. `ios_build.py` and `linux_build.py` have the same option.
`--persona4 /path/to/CUSA12112` adds [Persona 4's songs](persona4.md) to a P3D build in the same way.

DLC: put each extracted add-on folder into the DLC folder (`[dlc] folder` in `config.toml`, default
`addcont` next to it; see [settings and controls](../user/settings-and-controls.md)).

### Alternative: the default intake layout

Without `--game`, the tools use `local/p3d/intake-1/extracted/CUSA12636` (the game folder) and
`local/p3d/intake-1/elf-v4/eboot.elf` (the prepared executable). To use that layout, copy your
already extracted, decrypted game folder there and prepare it once; the project provides no tool
for extracting or decrypting packages. Details are in [game intake](game-intake.md). Encrypted
input is rejected.

```sh
python3 tools/ps4_intake.py prepare --extracted local/p3d/intake-1/extracted/CUSA12636 \
    --elf-dir local/p3d/intake-1/elf-v4 --manifest local/p3d/intake-1/preparation-v4.json
python3 tools/full_boot_build.py --output generated/p3d/my-build
```

## Build from source (iOS)

```sh
python3 tools/build_ps4gpu.py build-ios     # libps4gpu + KosmicKrisp for iphoneos (about 2 minutes)
python3 tools/ios_build.py --game /path/to/CUSA12636 --output generated/ios/my-build   # translate, compile, link, app, IPA
```

The default GPU backend is `shadps4` (shadPS4's video core on KosmicKrisp, the playable build).
`--gpu-backend metal-compute` selects the superseded decision-0003 renderer, a slow boot diagnostic
that also builds for the simulator (`--sdk iphonesimulator`); it is far too slow to play. On the test Mac the
IPA build took about 50 seconds.

The result is `generated/ios/my-build/P3DRecomp.app` and an ad-hoc signed `P3DRecomp.ipa`. Like the
personal IPA that the macOS app builds ([decision 0010](../decisions/0010-distribution-without-game-code.md),
section 6), the app contains the guest memory image `guest_image.bin` next to `ps4_app`: the image must
match the translated code exactly, so it travels with it. The IPA therefore contains your translated
game and data derived from it; keep it to yourself. The iOS host prefers a `guest_image.bin` in the
app's Documents folder (copied there by `tools/ios_device_run.py --guest-image`, for development);
delete that copy when you install a new build without passing `--guest-image` again.

Signing and installing: sign the IPA with your own account through SideStore or AltStore, or sign
and install with `python3 tools/ios_device_run.py --app generated/ios/my-build/P3DRecomp.app --name run-1`
(identity, provisioning profile and device come from the command line or the ignored
`local/ios-signing/device.json`). The app asks for the Increased Memory Limit and Extended Virtual
Addressing entitlements (`apps/ios/ps4recomp.entitlements`). Without the first, the app
falls back to a compact memory layout (decision 0008). Do not publish an IPA: see
[THIRD_PARTY_NOTICES.md](../../THIRD_PARTY_NOTICES.md). The friendly path is the [iOS app](../user/ios-app.md).

## Package the macOS app

```sh
python3 tools/build_ps4gpu.py build          # macOS libps4gpu + KosmicKrisp (once)
python3 tools/build_ps4gpu.py build-ios      # optional: iPhoneOS libraries for the iPhone/iPad action
python3 tools/package_macos_app.py --version 0.1.0   # --release: fail if the iOS libraries or a license are missing
```

The packager needs `local/ps4recomp-full` to match `runtime/boot/p3d-boot.patch`. It builds the
translator, `recomp-builder` and the launcher, static fmt/xxHash/Abseil/FreeType/libatrac9 for macOS 26.0
from pinned sources (and, with the iPhoneOS stage present, libatrac9/FreeType for iPhoneOS in the cache
`tools/ios_build.py` uses; no game is needed), assembles `build/macos-app/Persona Dancing Recomp.app`, signs it ad hoc, scans it with
`bundle-scan` for game-derived content (file names, translated-code symbols, title ids and the game's
title, game paths, and 64-byte windows of the local game executable, modules, `sce_sys` files and
`guest_image.bin`) and zips it. `build/macos-app/bundle-scan.json` and `package.json` record the result.
`python3 tests/runtime/recomp_builder_test.py` checks the Go build driver against the Python build
steps.

The release steps (checks, scan review, records) are in [release process](release-process.md).
