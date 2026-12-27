# 0010: Distribution without game code: a launcher that builds the game on the user's Mac

Status: proposed (2026-10-16). Design and implementation by one agent on `feat/distribution`; not an
independent review. Measurements are from this Mac (section 9). User documentation: `docs/macos-app.md`,
`docs/ios-app.md`.

## 1. Requirement (user decisions)

The macOS app and the iOS IPA that are shared contain no intellectual property of the game: no translated
game code, no `guest_image.bin`, no assets, no icon or title from the game. Everything game-derived is
produced on the user's own Mac from the decrypted game files the user supplies. The game title and icon may
be shown after setup, read from the user's files at run time (as the runtime already does). The developer
flow (`tools/full_boot_build.py`, `run_p3d.py`, `boot_probe.py`, `ios_build.py`) keeps working.

## 2. Decision summary

| Question | Choice | Why |
| --- | --- | --- |
| Shape of the shared macOS app | A launcher, `Persona Dancing Recomp.app` (Swift, `platform/apple/macos-app/`), that builds a separate game executable and starts it as its own process | The runtime owns its process (fixed guest address-space reservations, its own `NSApplication`, signal handlers, `exit`). A process started fresh is exactly the process the developer flow tests. A dylib loaded into the launcher would share an AppKit process that already ran a window and an unknown address-space layout, and a later notarized launcher with the hardened runtime would refuse to load an ad-hoc local dylib (library validation); a separate process keeps both options |
| Build driver inside the app | A small Go program, `recomp-builder` (`tools/recomp_builder`), bundled as a binary | macOS has no guaranteed Python. The Command Line Tools ship Python 3.9.6, the project tools need 3.11 or newer. Go is already required to build the translator, gives one static binary, and the needed logic is small: param.sfo, SELF to ELF, the `build.ninja` edits, a parallel build executor, bundle assembly |
| Same build logic as the developer flow | The same translator binary and overlay, the same hooks profile, the same `build.ninja` from the translator; the builder applies the edits of `full_boot_build.tune_ninja`, `build_ps4gpu.wire` and `ios_build.ios_ninja` and then only swaps Homebrew paths for bundled static libraries. `tools/boot_tests/recomp_builder_test.py` checks the Go edits against the Python functions on the same input and the SELF to ELF port against `ps4_intake.plaintext_image` | One source of truth for what is compiled; the test keeps the two implementations from drifting |
| Build tool | The builder executes the translator's `build.ninja` itself (rules, variables, per-build overrides, implicit inputs; a full build each time) | Ninja is not part of macOS or the Command Line Tools; executing the file directly needs no extra third-party binary and gives exact progress counts |
| Compiler | The system `clang` from Apple's Command Line Tools (or Xcode); detected, with `xcode-select --install` offered when missing | The only compiler a user can install without an account; it ships the macOS SDK |
| Runtime | Bundled as source (`pkg/runtime` of the patched translator) and compiled on the user's Mac with the game | Measured: 79 runtime files are 20 s of 280 s compile CPU time (7 %). Shipping source keeps one build path and makes the GPL source available in the bundle |
| Third-party libraries | Prebuilt, game-independent, static where possible, built for macOS 26.0 from pinned sources: libps4gpu (shadPS4 c9018ee + patch) merged with fmt, xxHash and Abseil (the iOS pins), FreeType 2.14.3, libatrac9; KosmicKrisp and the Vulkan loader as dylibs next to the game executable | The developer flow links Homebrew dylibs that a user's Mac does not have |
| Support folder | `~/Library/Application Support/PS4Recomp/<TITLE_ID>/`, the folder the runtime already uses for `config.toml` and the default `addcont`; saves stay at the runtime default `.../PS4Recomp/saves` | Settings, saves, DLC and the in-game menu's folder settings work as today and are shared with the developer flow |
| Signing | Launcher: ad hoc, no hardened runtime, not notarized. Built game: every Mach-O ad hoc (`codesign -s -`) on the user's Mac; the game bundle as a whole is not sealed, because the Vulkan loader needs the ICD manifest (JSON) next to the executable in `Contents/MacOS`, which codesign refuses inside a sealed bundle | No Developer ID is available. A locally built file carries no quarantine attribute, so Gatekeeper does not assess it; the game is started by path, so only the Mach-O signatures matter |
| iOS | The launcher's "Build iPhone/iPad app" action makes a personal, ad-hoc signed IPA on the user's Mac (full Xcode with the iOS SDK required); `guest_image.bin` is embedded in that IPA | iOS cannot generate or load native code. The guest image must match the translated code exactly; embedding it removes a manual copy step and a mismatch risk. It is the user's own build and never leaves their hands |
| iOS first launch | A setup screen with a folder picker (`UIDocumentPickerViewController`) for the game folder, DLC folder and saves; folders are used in place through security-scoped bookmarks or copied into the app with progress | Nobody has to use the Files app by hand |

## 3. The shared macOS app bundle

```text
Persona Dancing Recomp.app/Contents/
  Info.plist                      neutral name, com.personadancing.recomp.launcher, LSMinimumSystemVersion 26.0
  MacOS/PersonaDancingRecomp      Swift launcher (setup window, build progress, run)
  Resources/
    builder/recomp-builder        Go build driver (project code)
    toolchain/
      manifest.json               toolchain id (hash of every file below), source revisions, pins
      bin/ps4-recomp              PS4Recomp 63510f6 + runtime/boot/p3d-boot.patch (GPL-2.0), -trimpath
      pkg/runtime/                the runtime sources the translator copies into each build
      3rdparty/libatrac9/C/src/   headers (+ libatrac9.a for the translator's lookup)
      3rdparty/minimp3/           header
      macos/include/              freetype2/, ps4gpu/ps4gpu.h
      macos/lib/                  libps4gpu_app.a (libps4gpu + fmt + xxHash + Abseil), libfreetype.a, libatrac9.a
      macos/gpu/                  libvulkan.1.dylib, libvulkan_kosmickrisp.dylib, kosmickrisp_mesa_icd.json
      ios/ (optional)             libps4gpu_bundle.a, libfreetype.a, libatrac9.a, freetype2 headers,
                                  Frameworks/libvulkan_kosmickrisp.dylib, Info.plist template, entitlements
    profiles/p3d/                 profile.json (title id, prepared-ELF SHA-256), hooks.json (the tracked
                                  runtime/boot/p3d-cusa12636-hooks.json); no title id in file names
    licenses/                     THIRD_PARTY_NOTICES.md section 5 files, the project LICENSE, README.txt
                                  with the FreeType credit and the corresponding-source offer
```

Nothing in it is derived from the game. The profile names the supported title id and the SHA-256 of the
supported prepared executable; the hooks file is the tracked executable profile (addresses, one expected
instruction each, reasons). Both are project-authored metadata that is already public in the repository.
Some runtime source comments name the game they were written for; they are the same text as the public
patch.

`tools/package_macos_app.py` builds and assembles the bundle and then runs `bundle-scan`
(`tools/recomp_builder/cmd/bundle-scan`), which fails the package when

- any file name is game-like (`eboot.*`, `*.sfo`, `*.prx`, `*.sprx`, `guest_image.bin`, `code_*.c`,
  `icon0.png`, `pic*.png`, `*.at9`, `*.pkg`);
- any Mach-O defines translated-code symbols (`guest_functions` names, `func_`/`recomp_fn` patterns,
  `ps4_dispatch_table`, `g_guest_image`);
- any file outside the project-source folders (`toolchain/pkg/runtime/`, `toolchain/macos/include/ps4gpu/`,
  `profiles/`, `licenses/Project/`) contains a PS4 title id (`CUSA12345` and the other PS4 prefixes) or the
  game's TITLE, CONTENT_ID or TITLE_ID string read from the local game folder at scan time;
- any file contains a game path (`local/p3d`, `intake-N`, `extracted/CUSA`, `generated/p3d|ios`, `game-files/`);
- with the local game folder available: the bundle shares a run of 4096 bytes or more, or 64 KiB in total
  in one file, with the prepared executable, the raw `eboot.bin`, the PRX modules (raw and prepared),
  `sce_sys` files or the newest `guest_image.bin`. Every 32-byte-aligned 64-byte window of those files with at
  least 20 distinct byte values is indexed and the bundle is searched at every offset with a rolling hash;
  matches are confirmed byte by byte and extended to the whole shared run, so any run of 95 bytes or more is
  found. Smaller runs are warnings, listed in `bundle-scan.json`: the game's own executable and its `libc.prx`
  contain third-party code and data that the bundled libraries contain too. In the packaged app they are all
  standard: MIT/BSD/BSL license texts (Sony's `libc.prx` carries them), the CRC-32 table (1024 bytes, in
  KosmicKrisp), zlib's fixed inflate tables (in FreeType), a 0..255 identity table (in libps4gpu) and short
  strings (largest 2180 bytes).
- Developer home-folder and Homebrew paths are warnings: the prebuilt libps4gpu archives keep `__FILE__`
  strings of the build machine (`/Users/<name>/.../build/ps4gpu/...`); debug info is stripped (`strip -S`).

## 4. First-launch pipeline (macOS)

Setup window: choose the decrypted game folder; optionally a DLC folder and an existing save folder. The
builder validates before anything is written:

1. The folder contains `eboot.bin` and `sce_sys/param.sfo` (a `.pkg` file or a folder with only a `.pkg`
   is rejected with "extract the package first").
2. param.sfo parses (`\0PSF`, bounded tables); `TITLE_ID` has a bundled profile (CUSA12636 only today);
   another title id is rejected by name.
3. `eboot.bin` is an ELF or a SELF whose blocked segments are plaintext. Encrypted or compressed segments
   are rejected ("decrypted game files are required"); this is a Go port of `ps4_intake.plaintext_image`
   with the same checks and the same reconstruction, including the PT_SCE_LIBVERSION trailer mapping.
4. The prepared ELF's SHA-256 must equal the profile's (the hooks file pins it too); another executable
   version is rejected with its APP_VER.

The launcher keeps the folders of the two games in `~/Library/Application Support/PS4Recomp/launcher.json`. The DLC,
save, other game and menu choices are written to `config.toml` (`[dlc] folder`, `[saves] folder`), the keys the
in-game menu edits; nothing else in the file changes. Then the build runs:

| Stage | Work | Progress |
| --- | --- | --- |
| prepare | validate, write `work/eboot.elf` | step |
| translate | `ps4-recomp -elf work/eboot.elf -app-dir <game> -compile=false -opt 2 -hooks profiles/.../hooks.json` with the bundled `toolchain/` as working directory | step |
| configure | `build.ninja` edits (section 2), bundled include and library paths, target `arm64-apple-macos26.0`. The commands are shell strings and the translator writes absolute paths unquoted, but the app and "Application Support" contain spaces: a symlink `src/.toolchain` gives the toolchain a space-free relative path | step |
| compile | every `build *.o` edge, one job per performance core, failures stop the build after running jobs end | n/N objects, percent |
| link | `ps4_app` | step |
| package | `<TITLE>.app` wrapper: `Contents/MacOS/{ps4_app, libvulkan.1.dylib, libvulkan_kosmickrisp.dylib, kosmickrisp_mesa_icd.json}`, `Info.plist` with the game's title, icon from `icon0.png`; `codesign --force --sign -` on each Mach-O (`ps4_app` before it enters the bundle) | step |

Each stage writes to `build.log`; the launcher shows stage, percent, the log (live) and a Cancel button
(SIGTERM to the builder, which stops its compiler processes and removes the staging folder). The build
happens in a staging folder and replaces the previous build only when it succeeded, so a failed rebuild
leaves a working game in place.

Outputs, all under `~/Library/Application Support/PS4Recomp/CUSA12636/`:

```text
config.toml                   runtime settings (unchanged format)
addcont/                      default DLC folder (runtime default)
app-build/current/
  stamp.json                  rebuild key (section 5) and provenance
  build.log
  game/guest_image.bin        working directory of the game
  game/<TITLE>.app            the built game (game-derived; never leaves the Mac)
  src/                        generated C and build.ninja (kept for the iOS build; objects are removed)
```

Run: the launcher starts `game/<TITLE>.app/Contents/MacOS/ps4_app` with `PS4_APP_DIR=<game folder>` and the
working directory `game/`, writes its output to `logs/game.log`, hides its window while the game runs and
shows the exit status (and the log tail when it failed) afterwards.

## 5. Versioning and rebuild rules

`stamp.json` records the key: launcher version, toolchain id (hash of the bundled toolchain), profile id,
optimization level, SHA-256 of `eboot.bin`, `sce_sys/param.sfo` and every `sce_module/*` file. At each start
the launcher recomputes the key (about 0.2 s); the game is rebuilt only when it differs or the build is
missing. Choosing another game folder with identical files does not rebuild.

## 6. iOS: personal IPA from the Mac

The launcher's "Build iPhone/iPad app" action (after a successful macOS build) asks for an output folder and
runs `recomp-builder build-ios`: it needs full Xcode with the iOS SDK (`xcrun --sdk iphoneos --show-sdk-path`;
when `xcode-select` points to the Command Line Tools, an installed `/Applications/Xcode*.app` is used through
`DEVELOPER_DIR`). It copies the macOS build's generated sources, replaces the embedded game path in `main.c`
(as `ios_build.neutral_app_root`), applies `ios_ninja`'s edits with the bundled iPhoneOS libraries,
compiles, links, checks the Mach-O platform, assembles `<TITLE>.app` (Info.plist from the bundled template,
title from param.sfo, icons scaled from `icon0.png` with `sips`, the KosmicKrisp driver in `Frameworks/`,
`guest_image.bin` in the bundle), signs ad hoc with the entitlements file and zips `Payload/` into
`<TITLE>.ipa` in the chosen folder. The IPA is meant for SideStore/AltStore-style re-signing, as before.

`guest_image.bin` is embedded: the iOS host already looks for it in the bundle's resource path, it must match
the translated code exactly, and the personal IPA never leaves the user's hands. Generating it on the device
would need the translator on iOS (no).

## 7. iOS: first-launch import

When no game folder is configured, the iOS app shows a setup screen instead of the "copy files with the
Files app" text: "Choose game folder", "Choose DLC folder (optional)", "Import saves (optional)", "Start".
Each picker is a `UIDocumentPickerViewController` for folders. For the game and DLC folders the user chooses
"Use in place" (a security-scoped bookmark stored in the app's preferences; no copy, nothing duplicated) or
"Copy into the app" (copied into `Documents/` on a background queue with byte progress and Cancel). Saves are
always copied into `Documents/saves`. The game folder is validated (eboot.bin, param.sfo, the TITLE_ID the
IPA was built for). At each launch the host resolves the bookmarks, starts security-scoped access and sets
`PS4_APP_DIR` / `PS4_ADDCONT_DIR` before anything reads them; a stale or unreadable bookmark brings the setup
screen back with the reason. Folders in Documents (the Files-app way) keep working.

## 8. Failure handling

| Condition | Message / behavior |
| --- | --- |
| No Command Line Tools | "Install Apple's Command Line Tools" with a button that runs `xcode-select --install`; retry checks again |
| Xcode license not accepted | the clang message, plus `sudo xcodebuild -license accept` |
| Folder is a `.pkg` or lacks eboot.bin/param.sfo | names the missing file; "extract the package first" |
| Other title or executable version | names TITLE_ID / APP_VER and the supported one |
| Encrypted or compressed SELF segment | "the executable is encrypted; decrypted game files are required" |
| Less than 2 GB free | refused before the build |
| Translator, compiler or link failure | stage name, last 40 log lines, the log path; the previous build stays |
| Cancel | builder stops, staging removed, previous build stays |
| Game exits with an error | exit status and the tail of `logs/game.log` |
| iOS: no iOS SDK | "Install Xcode from the App Store"; the macOS game is unaffected |
| App bundle quarantined (downloaded, not notarized) | macOS asks the user to allow the app in System Settings > Privacy & Security; if the bundled helper tools are still blocked, the launcher shows `xattr -dr com.apple.quarantine <app>` |

## 9. Measurements and verification (this Mac: 8 cores, 6 performance; Xcode 27.1, Go 1.27.2)

| What | Result |
| --- | --- |
| Packaged app | `build/macos-app/Persona Dancing Recomp.app` 76 MB, zip 23 MB, 365 files, iOS libraries included; `codesign --verify --deep --strict` passes; bundle-scan: no failures, the shared-run and developer-path warnings of section 3 |
| SELF to ELF port | byte-identical to `ps4_intake.plaintext_image` for `eboot.bin` (b3946a65...) and all 12 PRX modules, and for 11 synthetic cases including encrypted, compressed, duplicate-mapping and trailer layouts |
| `build.ninja` edits | Go output equal to `tune_ninja` + `wire_ninja` (`-O2`, and `-O2` with the runtime at `-O0`) and to `ios_ninja` (both GPU backends) |
| First build, CLI, clean support folder | 56 s wall: check 0.06 s, translate 3.2 s, compile 52.3 s (180 files, 6 jobs, 271 s CPU), link 0.2 s, package 0.2 s. `ps4_app`: platform MACOS, minos 26.0, system libraries only. The game ran 45 s: GPU backend ready, 60 flips/s, no FATAL/ERROR lines |
| Launcher, clean support folder (`launcher.json` seeded, `PS4RECOMP_LAUNCHER_AUTOPLAY=1`) | from `open` to the game's first frames 56 s (build 49 s); 42 s of play at 60 flips/s, no FATAL/ERROR. Second start: 4 s to frames, no rebuild (stamp unchanged). After an app update (build number 2): rebuilt automatically, 56 s to frames |
| DLC and saves | `set-folders` wrote `[dlc]`/`[saves]` into a fresh `config.toml`; the game read the DLC folder (53 add-ons listed) and the save root from it |
| iPhone/iPad build | 51 s (compile 49.6 s); IPA 22 MB: `ps4_app` platform IOS minos 26.0, KosmicKrisp in `Frameworks/`, `guest_image.bin` byte-equal to the Mac build's, entitlements as `ios_build.py`, `codesign --verify --deep --strict` passes; the setup screen is linked |
| iOS setup screen | `ps4_ios_setup.m` compiles for iPhoneOS and the iOS simulator. In a simulator build (`tools/ios_build.py --sdk iphonesimulator`, metal-compute) without a game folder the app shows the setup screen (log line `no game folder yet: showing the setup screen`); Start stays disabled until a usable folder is chosen. That simulator build first failed: `ps4_ios_host.m` called `ps4gpu_present_hz()` without the shadPS4 backend (a regression from the 120 Hz change of decision 0009); it is now guarded and falls back to 60 Hz |

Not verified: the folder pickers, bookmarks and copying were not exercised (no simulator or device UI input); the launcher's windows were not seen or clicked (screen access for the app was declined
in this session; the build, rebuild and play paths ran through the launcher without UI input); the game's
picture was not inspected (frame counters only); nothing ran on an iPhone or iPad; the quarantine path of
a downloaded copy was not exercised.

## 10. Trade-offs and open points

- The launcher is not notarized. Users must approve it once in System Settings. A Developer ID and
  notarization would remove this; the separate-process design keeps that possible.
- Every user compiles about 180 files (minutes, not seconds) and needs about 1 GB of disk for the build.
- The bundled static libraries are built for macOS 26.0 (KosmicKrisp needs Metal 4); older macOS is not
  supported.
- The app supports exactly one executable version per profile; other versions need a new profile (hooks are
  pinned to one ELF hash).
- The project code, the translator and the runtime are GPL-2.0 (the owner chose GPL-2.0-only); the app
  ships them in binary and (runtime) source form, the license files of THIRD_PARTY_NOTICES.md section 5, the
  FreeType credit and the offer of the corresponding source (this repository at the app's commit plus the
  pinned third-party revisions) in `Resources/licenses/`.
- The prebuilt libps4gpu archives name the build machine's folders in `__FILE__` strings; building them
  with `-ffile-prefix-map` would remove that.
- `PS4RECOMP_LAUNCHER_AUTOPLAY=1` is a development hook without UI.
