# Local PR 0019 — Game-free macOS app, personal IPA flow, README, credits and license

- Branch: `feat/distribution`
- Reviewer: self-review by the coordinating agent (Claude); produced by delegated subagents.
  Not an independent review. No user test of the launcher yet.
- Date: 2026-10-16

## Scope and acceptance

Make the repository buildable and shareable: an accurate README, credits for every third-party
project, a bootstrap script, a project license, archived superseded files, and a macOS app plus
iOS flow that contain no game intellectual property — the game is built on the user's own Mac
from their own decrypted files (decision 0010).

## Changes

- README rewrite, THIRD_PARTY_NOTICES.md, `tools/bootstrap.py` (pinned sources, toolchain checks).
- LICENSE: GPL-2.0-only (owner's choice); Go 1.27.1+ (pinned directive restored).
- 17 slice-era files and the Metal-compute benchmark moved to `archive/`.
- `Persona Dancing Recomp.app` (Swift launcher, `platform/apple/macos-app`) with the Go build tool
  `tools/recomp_builder` (translator, system clang, link against prebuilt game-independent
  libraries, ad-hoc signing); "Build iPhone/iPad App..." makes a personal IPA; iOS first-launch
  setup with folder pickers; `bundle-scan` rejects game content and host paths in packages.
- Host build paths stripped from every bundled library.

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| All 23 `tools/boot_tests/*_test.py`, `recomp_builder` Go tests, `check-patch`, `check_foundation.py` (coordinator) | pass | — |
| `bootstrap.py --check --references --ios` (agent) | 69 ok after the Go upgrade | — |
| Launcher on a clean state (agent, autoplay hook) | build 49-56 s, game ran 42 s at 60 fps; second start 4 s; rebuild after a version bump | UI not clicked |
| Launcher window (coordinator screenshot) | setup screen renders | only the first screen seen |
| Personal IPA build (agent) | 51 s, iPhoneOS, entitlements, guest image matches | not installed |
| Packaged app (coordinator) | 0 `/Users/` strings in all Mach-O files; bundle-scan passes | Homebrew prefix strings remain as warnings |

## Review findings

Open: the launcher's progress view, Cancel and missing-tools screens and the iOS pickers were not
exercised by a person; Gatekeeper path for a downloaded copy untested; macOS 26 and P3D 01.00
only; `tools/boot_tests/tiling_oracle.c` is GPL-3.0 (from GPCS4) and must stay out of conveyed
trees or be rewritten (later resolved: replaced by `tests/runtime/tiling_reference.c`, written from
shadPS4 only); Mesa components inside the KosmicKrisp dylib not fully license-audited;
`config.json` (owner's OpenCode config) is tracked; `AGENTS.md` and `platform/apple/AGENTS.md`
have stale lines (owner's files).

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
