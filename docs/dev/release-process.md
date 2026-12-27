# Release process

The shared artifacts are the game-free macOS app (decision
[0010](../decisions/0010-distribution-without-game-code.md)) and the game-free Linux AppImage (decision
[0012](../decisions/0012-linux-appimage.md)). They contain no game code, data, title or artwork; each user
builds the game from their own files on first launch. GitHub Actions builds and publishes them; the same
steps also run by hand.

## What a release contains

Only these files, built on a runner that has no game files at all:

| File | What it is |
| --- | --- |
| `PersonaDancingRecomp-<version>[-<label>]-macos-arm64.dmg` | a disk image with the launcher app from `tools/package_macos_app.py --release`: the translator, `recomp-builder`, the runtime sources, the prebuilt game-independent libraries for macOS and iPhoneOS (so the app can build the user's personal IPA) and the license texts |
| `PersonaDancingRecomp-<version>[-<label>]-linux-x86_64.AppImage` | the Linux launcher from `tools/package_linux_app.py appimage`: the launcher, the tools, a prebuilt kit (translator, Ninja, Python, `libps4gpu.so`, SDL3, static FFmpeg H.264, OpenSSL `libcrypto` and FreeType, codec sources) and the license texts |
| `linux-package.json` | the AppImage's record: pinned sources and hashes, build image digest |
| `LICENSE`, `THIRD_PARTY_NOTICES.md` | the project license (GPL-2.0-only) and the third-party notices |
| `macos-package.json`, `macos-bundle-scan.json` | the app's packaging record (revisions, pins, hashes, sizes) and no-game-content scan (`package.json` and `bundle-scan.json` in `build/macos-app/`) |
| `SHA256SUMS.txt` | SHA-256 of every file above (`shasum -a 256 -c SHA256SUMS.txt`) |

Never part of a release: an IPA, anything from `generated/` or `local/`, game files. The packager fails
when `bundle-scan` finds game-derived content; on the runner the scan has no game folder to compare
against, so its name, symbol, title-id and game-path checks run (the report says so), and the workflow
also rejects game-like or IPA file names in the disk image.

### The disk image

`tools/macos_dmg.py` makes the window that opens with the image: the app, the Applications folder and an
arrow between them, on a picture in the launcher's look. `apps/macos-dmg/Pictures.swift` draws that picture and
the app's icon. The tool writes the window's layout (`.DS_Store`) itself instead of asking Finder, which a
release runner does not allow. The positions are in both files. To look at a change, run it on any built app:

```sh
python3 tools/macos_dmg.py --app "build/macos-app/Persona Dancing Recomp.app" --output build/macos-app/test.dmg
open build/macos-app/test.dmg
```

## Workflows

`.github/workflows/release.yml` (shared setup: `.github/actions/macos-toolchain`):

| Trigger | Result |
| --- | --- |
| push to `main` | prerelease `nightly-<yyyymmdd>-<hhmm>-<sha>` (UTC), titled `Nightly <date> <time> (<sha>)`. The releases page orders one day's releases by tag name, so the time comes before the commit. The workflow keeps the newest `NIGHTLY_KEEP` nightlies (repository variable, default 10) and deletes older ones with their tags; versioned releases are never removed. A rebuild of the same commit gets its own release. Disk image: `PersonaDancingRecomp-<Info.plist version>-nightly-<yyyymmdd>-<hhmm>-<sha>-macos-arm64.dmg` |
| push to `ci/release-*` | dry run for packaging changes, with no publish step. Only the workflow artifact is produced. |
| push of a tag `vX.Y.Z` | release `vX.Y.Z` with `PersonaDancingRecomp-X.Y.Z-macos-arm64.dmg` and `…-linux-x86_64.AppImage`, marked as the latest release (the tag must have this form) |
| `workflow_dispatch` | on `main` with `publish` checked: the nightly. On any other ref, or without `publish`: a dry run; the files are only a workflow artifact (`release-files`, kept 14 days) |

The `build` job (macOS runner, `contents: read`) fetches the pinned sources, builds the GPU stacks for
macOS and iPhoneOS, packages the app and checks it. The `linux` job (Ubuntu runner in the pinned
`manylinux_2_28` container, glibc 2.28 and GCC 14) runs `tools/package_linux_app.py deps`, `appimage` and
`check` (game-like names, no glibc symbol newer than 2.28, `libps4gpu.so` exporting only `ps4gpu_*`, the
launcher drawing every screen offscreen). `workflow_dispatch` takes `platforms` (`both`, `macos`, `linux`)
for a dry run of one platform; publishing needs both. The `publish` job (Ubuntu, the only job with
`contents: write`) downloads that artifact and creates the release with `gh` and the workflow's
`GITHUB_TOKEN`; no other secret is used. A newer push to the same ref cancels a running build
(concurrency group per ref). The repository variable `NIGHTLY_DISABLED=true` stops nightly and dry-run branch builds on
pushes (tags and manual runs still build).

The [game-free CI checks](testing.md#ci) run on pull requests, pushes to `main` and
manual dispatch. A push to a `ci/release-*` branch still triggers a separate packaging
dry run, even before a pull request opens.

### Release notes

The `publish` job writes the notes: a download table (platform, file, guide), a note that the game
files are your own, GitHub's generated list of pull requests merged since the previous release of the
same kind (nightly after nightly, `vX.Y.Z` after `vX.Y.Z`) with its compare link, and a collapsed
section with checksums, licenses, the toolchains and the workflow run. If the change list cannot be
generated, the notes fall back to the compare link.

### Why nightlies are prereleases

GitHub's `/releases/latest` never resolves to a prerelease. Marking each nightly as a full, latest release
would make every push to `main` look like a stable release and would replace a versioned release as
"latest" until the next tag. So nightlies stay prereleases, and the README and user guides link to
`/releases`, which lists the newest first. When the first `vX.Y.Z` release is published,
`/releases/latest` points at it. The old rolling `nightly` release is treated as a nightly and is
removed once ten newer ones exist.

### Runner and toolchain

The build needs Xcode 27.1 or newer (macOS 26+ and iOS 27.1 SDKs), the Homebrew packages of
`tools/build_ps4gpu.py` (`BREW_PINS`, `MESA_BUILD_BREW`), Go 1.27.1 or newer and Python 3.11 or newer.
State of the GitHub-hosted images on 2026-10-24 (`actions/runner-images` README and image READMEs):

| Label | OS | Xcode |
| --- | --- | --- |
| `macos-26` / `macos-latest` (arm64) | macOS 26.6 | 26.0.1 to 26.6 only (iOS SDK up to 26.5): too old |
| `xcode-27` (arm64, **preview**) | macOS 27.0.1 | 27.0 (default), 27.1 (`/Applications/Xcode_27.1.app`, build 27A9275), 27.2 beta; iOS SDKs 27.0 to 27.2 |

The workflows therefore use `runs-on: xcode-27` and `sudo xcode-select --switch /Applications/Xcode_27.1.app`.
The setup action fails at once, naming the installed Xcode versions, when that Xcode is missing or its SDKs are
older than macOS 26.0 / iOS 27.1. The image's Go toolcache stops at 1.26, so `actions/setup-go` installs Go
1.27.2; `actions/setup-python` selects Python 3.14. When the preview label changes (for example to a
`macos-27` image at general availability), set the repository variables instead of editing the workflows:

- `MACOS_RUNNER`: a JSON runner label, for example `"macos-27"` or `["self-hosted","macOS","ARM64"]`;
- `XCODE_APP`: the Xcode to select, for example `/Applications/Xcode.app`.

A self-hosted Mac must be Apple silicon with Homebrew in `/opt/homebrew`; the job installs the Homebrew
packages there. Pull requests never use it: `ci.yml` runs `pull_request` events on the GitHub-hosted
`xcode-27` label whatever `MACOS_RUNNER` says (update that literal when the hosted label changes), and
`release.yml` has no pull request trigger. Repository setting for the owner to make: Settings > Actions >
General > "Approval for running fork pull request workflows from contributors" set to "Require approval
for all external contributors", so no fork workflow runs before a maintainer has read it.

### Pins and caches

Third-party actions are pinned to full commit SHAs (version in a comment). Homebrew cannot install old
versions, so the job installs the current packages and then checks the library pins (`BREW_PINS`: boost,
fmt, xxHash, Abseil, robin-map, glslang, vulkan-loader) exactly: their headers and ABI enter
libps4gpu (a Homebrew rebuild revision such as `1.92.0_1` of a pinned version matches), and a newer
Homebrew stops the build with the package name until the pins are updated
deliberately. The Mesa build tools (`MESA_BUILD_BREW`: llvm, spirv-llvm-translator, meson) may drift
(`--allow-brew-drift`); their versions go into the KosmicKrisp cache key and the GPU stage manifest. On
2026-10-24 Homebrew had llvm 23.1.4 (pinned 23.1.2).

`tools/ci_cache_keys.py` derives exact cache keys (no fallback to older entries): the pinned sources
(`references/`, `build/ps4gpu/deps`, the FreeType tarball), the Homebrew downloads, and the two
KosmicKrisp drivers (key over the Mesa pins, meson options, the iOS patch, the build code, the Xcode build,
the Mesa build tool versions and Python). A cached driver is reused with `build_ps4gpu.py build
--kosmickrisp-from` and `build-ios --kosmickrisp-ios-from`; libps4gpu, the static libraries and the
launcher are built fresh in every run. Go's module and build cache comes from `actions/setup-go`.

Cost: on a private repository GitHub bills macOS minutes at a multiplier (10x in 2026); a release run takes
tens of minutes, a CI run about ten. `NIGHTLY_DISABLED` and fewer pushes to `main` keep this down.

## Build a release by hand

1. Update the tree: all checks in [testing](testing.md) pass, `THIRD_PARTY_NOTICES.md` matches the
   pins in `tools/bootstrap.py` and `tools/build_ps4gpu.py`.
2. Build the inputs: `python3 tools/build_ps4gpu.py build` (macOS libraries) and `build-ios` (iPhoneOS
   libraries, so the app can build the user's personal IPA).
3. `python3 tools/package_macos_app.py --release --version X.Y.Z` writes `build/macos-app/`: the app,
   `PersonaDancingRecomp-X.Y.Z-macos-arm64.dmg`, `bundle-scan.json` and `package.json`. It builds the game-independent
   iPhoneOS libatrac9 and FreeType when they are missing; `--release` fails when the iPhoneOS libraries or a
   license text are missing.
4. Read `bundle-scan.json`: `ok` must be true and `failures` empty. The scan looks for game-derived
   file names, translated-code symbols, title ids, game paths and, on a machine with the game folder,
   64-byte windows of the local executable, modules and guest image.

## Rules

- The app is ad-hoc signed and not notarized; users open it with "Open Anyway"
  ([troubleshooting](../user/troubleshooting.md)).
- Source must accompany any distribution: the translator and GPU code are GPL. License texts go
  into the bundle from `LICENSE` and the pinned sources; the release notes name the commit.
- Never publish an IPA or any build output from `generated/`: they contain translated game code.
- Do not create release tags or releases by hand beside the workflow; push a `vX.Y.Z` tag instead.
- Record versioned release checks in the GitHub pull request and link the release run in the release notes.
