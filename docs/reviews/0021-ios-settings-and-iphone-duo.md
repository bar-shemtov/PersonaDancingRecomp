# Local PR 0021 — Native iOS settings screen, phone-sized overlay, iPhone Duo support

- Branch: `feat/ios-settings-ui`
- Reviewer: self-review by the coordinating agent (Claude); produced by delegated subagents.
  Not an independent review. User test on the iPhone Air (2026-10-24).
- Date: 2026-10-24

## Scope and acceptance

User feedback on the phone: the ImGui settings menu looked bad, scrolled poorly, had too much text
and small targets; the performance overlay was cut off and tiny. Then: support the iPhone Duo and
link every iOS binary against the iOS 27.1 SDK.

## Changes

- iOS: native UIKit settings sheet replacing the ImGui menu (same change path, game paused while
  open, controller and keyboard cursor navigation, press-to-bind, licenses page); macOS keeps ImGui.
- Performance overlay scaled to the display (about 12 pt on a 3x phone), inside the image and the
  safe area.
- iPhone Duo: one image area for presenter, pause button, overlay and touch, kept clear of camera
  regions and of the fold where a half still holds 3/4 of the image width; relayout on every size,
  safe-area, scale, hinge and scene-geometry change; display link follows the scene.
- Builds reject any iOS Mach-O linked against an SDK older than 27.1; `build-ios` refuses an
  outdated Mac build (it had produced an IPA without the new settings screen).

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| All 25 `tools/boot_tests/*_test.py`, recomp-builder Go tests, `check-patch` (coordinator) | pass | — |
| Settings preview in the iPhone, iPad and iPhone Duo simulators (agents) | layout, scrolling, pull-downs, binding capture, dark mode, closed/open Duo displays | controller, folder pickers, half-folded postures not exercised |
| Personal IPA from the packaged app (coordinator) | `ps4_app` and `libvulkan_kosmickrisp.dylib` sdk 27.1 | — |
| User test on the iPhone Air | native settings screen works; overlay scales well; pausing while open accepted | — |

## Review findings

Open: no run on a real iPhone Duo; fold thresholds are judgement calls; the overlay panel is opaque;
L3+R3 does not close the native screen (Circle does).

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
