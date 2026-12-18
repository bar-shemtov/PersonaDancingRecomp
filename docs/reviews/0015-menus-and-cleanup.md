# Local PR 0015 — Pointer support for the remaining menus, touch scratch, test cleanup

- Branch: `feat/menus-and-cleanup`
- Reviewer: self-review by the coordinating agent (Claude); produced by delegated subagents.
  Not an independent review. User device test of build `menus-1` on 2026-10-14.
- Date: 2026-10-14

## Scope and acceptance

Housekeeping after the iOS merge (stale tests, the host game path in iOS builds), item-level
pointer and touch support for the menus that only had the legend and the generic fallback, and
gameplay touch that uses the game's own drawn targets with a better scratch than the middle band.

## Changes

- Tests: bootstrap, integer_flags, macos_host and graphics tests repointed to current builds and
  sources; overlay equality through `refresh_boot_overlay.py --check`; graphics_test builds as the
  Metal-compute backend.
- `tools/ios_build.py`: no host game path in iOS binaries (fails if it remains).
- Menus: TUTORIAL, SOCIAL, COLLECTION (lists, viewer, score list, credits), CROSS-SAVE, GAME MODE
  and the song list's drawn difficulty arrows; mouse toggle on the Controls page; 38 hooks.
- Gameplay touch: nearest drawn target per finger, button follows a sliding finger, scratch by a
  swipe with either thumb (the game's Vita swipe rule per finger), by the middle band, and by the
  black side bars on wide phones; no tap fallback from the loading screen to the end of the song.

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| All 21 `tools/boot_tests/*_test.py` in default mode (coordinator, 2026-10-14) | pass (game_mouse 267, config 131, pad_mapping 37) | synthetic |
| `refresh_boot_overlay.py --check`, `build_ps4gpu.py check-patch` | reproduce | — |
| macOS probes `menus-v1..v4`, `menus-r1..r5` (agent, scripted mouse/touch) | coverage table in local agent notes (not distributed); scratch counter rises for every scripted swipe | not every viewer list probed |
| iOS builds `menus-1`, `bars-1` | compile, link, installed on both devices | no device test runs by agents |
| User device test of `menus-1` | new menus work by touch; swipe scratch works but is not ideal for play | side-bar scratch (`bars-1`) not yet tried |

## Review findings

Open: character lists with more than 8 entries are drag-only; the viewer's accessory lists,
Favorite, VR Mode, SOCIAL event playback and tutorial practice were not probed; a finger that goes
down during a stall over 300 ms presses nothing; the prebuilt iOS GPU library still carries host
source paths; a bar touch stops a coasting list. Device checks are in `docs/ios-device-checklist.md`.

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
