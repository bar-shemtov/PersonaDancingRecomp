# Local PR 0024 — CI checks and nightly releases of the game-free macOS app

- Branch: `ci/release-workflow` (pushed to `origin`; not merged by this task)
- Reviewer: self-review by the agent that did the work (Claude). Not an independent review.
- Date: 2026-10-25

## Scope and acceptance

Owner request: a GitHub Actions workflow that builds nightly/latest releases on pushes to `main`.
Acceptance: the release contains only the game-free launcher zip, license/notice files, records and
SHA-256 checksums; `bundle-scan` passes on a runner without game files; no IPA and nothing game-derived
is uploaded; pushes to `main` publish a rolling `nightly` prerelease, `v*` tags a versioned release, other
refs only a workflow artifact; a separate CI job runs every check that needs no game files; actions pinned
to commit SHAs, least-privilege permissions, no secret beyond `GITHUB_TOKEN`.

## Changes

- `.github/workflows/release.yml`, `.github/workflows/ci.yml`, `.github/actions/macos-toolchain`: the
  workflows ([release process](../dev/release-process.md)); runner `xcode-27` (preview image) with
  `/Applications/Xcode_27.1.app`, overridable by the repository variables `MACOS_RUNNER` and `XCODE_APP`.
- `tools/ci_cache_keys.py`: exact cache keys from the pins (sources, Homebrew downloads, KosmicKrisp).
- `tools/bootstrap.py`: `--sources-only`; any Xcode bundle (`Xcode_27.1.app`) counts as full Xcode.
- `tools/build_ps4gpu.py`: `build-ios --kosmickrisp-ios-from` reuses a cached iPhoneOS driver; temporary
  repositories commit without detached `git maintenance` (a race that made `refresh_boot_overlay.py --check`
  fail intermittently with "Directory not empty"; same fix there).
- `tools/package_macos_app.py`: builds the game-independent iPhoneOS libatrac9/FreeType itself (the iOS
  toolchain no longer needs a game build first); `--release` fails on missing iOS libraries or license
  texts; `--label` for nightly zip names.
- Tests: `PS4RECOMP_NO_GAME=1` skips the parts that need a `generated/p3d` build
  (`tests/runtime/game_build.py`); `PS4RECOMP_NO_REALTIME=1` reports missed real-time deadlines in the
  audioout and vblank fixtures as SKIP (CI virtual machine).
- Docs: release process (design, runner findings, nightly-as-prerelease rationale), testing (CI, the two
  variables), README and macOS app guide link to `/releases/tag/nightly`, building.

## Verification

| Check / command | Actual result | Limits |
| --- | --- | --- |
| Fresh clone `local/ci-test/repo-ci`, clean environment, the CI commands (`bootstrap --sources-only`, unit, Go, foundation, overlay, check-patch, all runtime tests with `PS4RECOMP_NO_GAME=1`) | all pass in 167 s; 4 tests skip their game-build parts | this Mac, not a VM |
| Fresh clone, the release build steps (`release.yml` replica) | cold 302 s, with cached KosmicKrisp drivers 173 s; bundle-scan ok (371 files, 3 warnings), iOS libraries included, no missing license, no `/Users/` path in the app | no game folder for the byte-window scan, by design |
| Workflow files | parsed with PyYAML; every `run:` block passes `bash -n` | `actionlint` not installed (not added without the owner's consent) |
| GitHub CI run (archived) | failed: audioout and vblank_clock missed real-time deadlines on the VM (functional checks passed) | led to `PS4RECOMP_NO_REALTIME` |
| GitHub CI run (archived) | passed, 5 min 21 s | |
| GitHub release dry run (archived) | failed at `bootstrap.py --ios`: `Xcode_27.1.app` not recognized as full Xcode | fixed |
| GitHub release dry run (archived) | passed, 6 min 47 s cold; artifact `release-files`: checksums verify, 491 zip entries, no game-like names, no `/Users/` paths; publish job skipped (not `main`) | |
| GitHub CI runs (archived) and (archived) | failed: vblank_clock "paused time 451.6 ms" / "422.7 ms" (a 300 ms sleep overslept on the VM) | timing bounds of the pause and stall checks moved to `EXPECT_RT` |
| GitHub release dry run (archived) | passed, 4 min 14 s with every cache hit (Homebrew downloads, sources, KosmicKrisp drivers reused through `--kosmickrisp-from` / `--kosmickrisp-ios-from`, Go) | |
| GitHub CI run (archived) (commit removing the temporary trigger) | passed, 3 min 57 s; audioout and vblank_clock report `SKIP real-time` lines | |
| The CI-built app's `recomp-builder` with the owner's game folder (local, ignored outputs, deleted afterwards) | `build-macos` 52 s, `build-ios` 48 s (IPA); the game ran 45 s at 60 flips/s, no FATAL/ERROR (game lock held) | launcher window not exercised |

## Review findings

- `workflow_dispatch` is refused (HTTP 404) for a workflow that is not on the default branch, so the branch
  got a temporary push trigger for the release dry runs (commit `ci: TEMPORARY ...`); the last commit removes
  it. The CI result of the branch head is reported with the hand-over, not in this record.
- Homebrew has llvm 23.1.4 (pinned 23.1.2); the Mesa build tools may drift and are recorded, library pins
  are checked exactly.
- `xcode-27` is a preview image; the label may change at general availability (repository variables).

## Integration decision

Ready for the owner's merge (the temporary trigger is removed). On the first push to `main` the release
workflow publishes the first `nightly` prerelease.
