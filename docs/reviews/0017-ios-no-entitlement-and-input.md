# Local PR 0017 — iOS without the memory entitlement, GPU lockup fix, keyboard, pause button

- Branch: `feat/ios-no-entitlement`
- Reviewer: self-review by the coordinating agent (Claude); produced by delegated subagents.
  Not an independent review. User device test of `noent-final` on the iPhone (2026-10-14).
- Date: 2026-10-15

## Scope and acceptance

Run the iOS app without the Increased Memory Limit entitlement (decision 0008), find the cause of
the iPhone GPU lockup the user hit (decision 0009), iPad hardware keyboard, a settings-menu
trigger that touch play cannot fire by accident, and a pause button for songs.

## Changes

- Compact guest layout fallback on iOS (2112 MiB window + alias, 1857 MiB direct memory, GPU pool
  lowered to 1536 MiB after checking its four code sites); shadPS4 page table sized to the window
  (about 512 MiB less footprint everywhere); `PS4_ADDRESS_BUDGET_GIB` emulation and
  `address_layout_test`.
- iOS: CADisplayLink requests 120 Hz during songs; KosmicKrisp sets the layer residency set on
  iOS; the Apple Metal HUD is not enabled on iOS and its option is hidden; present statistics and
  driver error logging.
- Input: UIPress keyboard mapped to the macOS key names, menu key repeat, keys released on focus
  loss; settings menu by holding the pause button (songs), two still fingers (elsewhere), L3+R3
  held 1 s, F1; pause button (vector replica of the game's OPTIONS legend icon) during songs.

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| All 22 `tools/boot_tests/*_test.py` (coordinator, 2026-10-15) | pass (config 160, game_mouse 282, pad_mapping 41) | synthetic |
| `refresh_boot_overlay.py --check`, `build_ps4gpu.py check-patch`, `ps4gpu_seam_test` | pass | — |
| macOS under a 7.25 / 5.375 GiB budget (agent) | compact layout chosen, full song cleared, costume screen with DLC | emulation |
| iPhone Air without the entitlement, user run | compact layout, 3.3 GiB available, song played by touch (4.8 ms touch-to-pad); GPU lockup after ~86 s | — |
| iPhone lockup runs (agent, `lock-1..3`) | HUD on: 4 lockups in ~33 min; HUD off: 0 in ~23 min; 120 Hz reached 110-117 frames/s | not proven (about 6% chance by luck) |
| macOS probes `pause-p1`, mouse probe (agent) | pause tap, hold for settings, hidden in menus and results; quick L3+R3 ignored | one-finger scripts |
| iOS build `generated/ios/r19` | compiles, links; sent to the user | not run on a device |

## Review findings

Open: confirm no lockup without the HUD over long sessions; 120 Hz averages about 55 frames/s in
heavy scenes on the iPhone Air (60 holds steadily); compact layout margins are thin (GPU pool works
at 1536, fails at 1280 MiB); real two-finger hold and keyboard untested on devices; the pause
button emblem is a replica, not the game's texture; the game's USB-keyboard state is not cleared on
focus loss.

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
