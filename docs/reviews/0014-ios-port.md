# Local PR 0014 — iOS port: P3D runs on an iPad and an iPhone

- Branch: `feat/ios-port`
- Reviewer: self-review by the coordinating agent (Claude); produced by delegated subagents.
  Not an independent review. User playtests on 2026-10-13 and 2026-10-14.
- Date: 2026-10-14

## Scope and acceptance

Decision 0002's gate (the full game runs on macOS) is met, so the iOS target started: an IPA of
the AOT-translated game for the user's devices, with touch, pointer and lifecycle support, and
the macOS behaviour unchanged. Compilation, linking, execution and gameplay are tracked
separately in `docs/decisions/0005-ios-port.md`.

## Changes

- Decision 0005: shadPS4 + KosmicKrisp path on iOS, 16 GiB guest window with PS4-sized direct
  memory, Increased Memory Limit entitlement, data in the app's Documents folder.
- Build: `tools/ios_build.py` (iphoneos and simulator, unsigned/ad-hoc IPA), `build_ps4gpu.py
  build-ios` (libps4gpu and KosmicKrisp `b628375` + iOS patch), `tools/ios_device_run.py`
  (sign, install, launch, pull logs; device lock).
- Runtime: UIKit host, RemoteIO audio, fibers on a hand-written AArch64 switch (no ucontext),
  host pause (GPU, game clock, audio) with the game's own pause through
  `sceSystemServiceGetStatus`, native-scale drawable, Game Mode keys.
- Input: button legend as buttons, generic pointer fallback outside gameplay, Apple Pencil and
  trackpad pointer, touch gestures for lists, note buttons under fingers during a song; 31
  executable-profile hooks in total.
- Settings menu: phone and tablet layout, drag scrolling, close button, Circle closes.
- macOS: Dock icon in the macOS shape, title-named app wrapper from the user launcher; app name
  and icon come from the local game folder on both platforms.

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| `config`, `pad_mapping`, `game_mouse`, `savedata`, `appcontent`, `vblank_clock`, `audioout`, `fiber` tests (coordinator, 2026-10-14) | 131, 37, 221, pass, pass, pass, pass, 50 checks | synthetic |
| `build_ps4gpu.py check-patch`, `refresh_boot_overlay.py --check` (coordinator) | reproduce | — |
| macOS build `generated/p3d/mac-1` at `checkpoint-120`, 70 s probe (coordinator) | 0 FATAL, 60-61 flips/s with four seconds at 53-59 | not rerun at the branch head |
| iPad Pro M5, address space (user screenshot, device log) | with the entitlement 12.0 GiB, 2 x 16 GiB fits; without it 5.0 GiB, neither window fits | free personal team through Xcode |
| iPad, user playtest of `dev-8` | 20 minutes, stable 60 fps in all songs, saves and 53 DLC | controller input |
| iPhone Air, user test of `dev-11` | boots and plays, sharp picture; earlier build fell from 60 to about 48 fps after minutes | thermal, 1x drawable at the time |
| iPad, scripted runs `life-1..3`, `run-7`, `touch-run-1..2` (agents) | pause/resume in the same process, legend taps, list drags, note touches; 0 FATAL | scripted input, one finger |

## Review findings

Open, listed for the user in `docs/ios-device-checklist.md`: real finger feel and multi-touch,
the pause menu after returning mid-song (reported missing once; changed, unverified), the phone
layout of the settings menu on a real phone, pencil and trackpad pointer, thermal behaviour on
the iPhone at native resolution. SideStore's own app ID still lacks the entitlement (the Xcode
route uses another team). The iOS binary embeds the Mac's game path. Four older tests
(`macos_host`, `fiber` bindings, `bootstrap`, `integer_flags`) point at files that are not in
the repository. Menus without item-level pointer support, and scratch by touch, are next.

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
