# Local PR 0020 — Launcher and iOS boot fixes from the first user test of the shared app

- Branch: `fix/launcher-game-check`
- Reviewer: self-review by the coordinating agent (Claude). Not an independent review.
  User test on 2026-10-24 (Mac launcher, personal IPA on the iPhone Air through SideStore).
- Date: 2026-10-24

## Fixes

- Launcher: the game-folder check never reported (the run was held weakly and the last output
  could be lost), so Continue stayed disabled.
- recomp-builder: the configure step failed because the path remap named the staged build folder
  absolutely; it is `$PWD` now.
- build_ps4gpu: the iOS stage was rebuilt from an empty `libps4gpu.a`, so the app's iPhone build
  failed at link; bundling now checks the symbols the game links.
- iOS: the game crashed at boot creating `./ps4gpu-user` inside the read-only app bundle (the
  personal IPA carries `guest_image.bin`); the folder is in Documents, set before the GPU layer
  reads it, with a Documents fallback in the shim.

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| Bundled `recomp-builder check-game`, `build-macos`, `build-ios` (coordinator) | pass; IPA 22.5 MB contains the fix | — |
| User test | setup window, Mac build and Play work; personal IPA installed with SideStore boots on the iPhone with the game folder used in place | — |
| `check-patch`, `refresh_boot_overlay.py --check` | pass | boot tests not rerun for these small changes |

## Review findings

Open (user feedback, next branch): the settings menu on the phone (layout, scrolling, text,
touch targets) and the performance overlay (cut off, too small).

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
