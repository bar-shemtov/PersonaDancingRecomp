# iOS app internals (developers)

Developer notes for the iPhone/iPad app. The player guide is [the iOS app](../user/ios-app.md); building is in
[building](building.md#build-from-source-ios); things to check on devices are in the
[device checklist](ios-device-checklist.md).

## iPhone Duo (foldable)

iPhone Duo (2026) has a 5.4-inch outer display (1398x2034 px; 678x466 pt in landscape in the simulator) and
a 7.6-inch inner folding display (Apple: 1878x2670 px; the Xcode 27.1 simulator: 951x669 pt in landscape).
Opening or closing it moves the app's scene between the two displays and resizes it; the game keeps
running. Sources: Apple's tech talk "Prepare your app for iPhone Duo"
(https://developer.apple.com/videos/play/tech-talks/111461/) and the UIKit headers of the iOS 27.1 SDK.

- The app must be linked against the iOS 27.1 SDK or newer (Xcode 27.1); otherwise iPhone Duo shows it at a
  compatibility size. `tools/ios_build.py` and the Mac app's iPhone/iPad build refuse an older SDK and check
  `LC_BUILD_VERSION` of every Mach-O in the app (`tests/runtime/ios_sdk_test.py`).
- Every size change (rotation, open, close, fold) recomputes the drawable size and the "image area", the part
  of the view the 16:9 game image is fitted into (`core/ps4_view_area.h`, `ps4_ios_view_area.h`). The image is
  kept out of the camera (UIKit reserved regions of iOS 27.1, and safe-area bands of 44 pt or more; on the
  closed device in landscape the image moves below the camera at full width) and out of the fold while the
  device is partially folded when one side still holds at least 3/4 of the image width (tabletop posture in
  portrait: the upper half at full width). In the book posture a side would hold less than half the width,
  so the image spans the fold. The presenter, the pause button, the performance overlay and the touch
  mapping use the same area. The display link follows the scene to the other display.
- In the book posture the fold runs through the top centre, so the pause button (drawing and hit
  rectangle) moves beside it, to the right unless the left is clearly shorter
  (`ps4gpu_pause_button_shift_for_fold`). The game's own targets and menus stay where the game draws them.
- A finger that is down while the image moves or changes size keeps its layout position and moves relative
  to it from then on (`core/ps4_game_mouse.c`), so a fold, rotation or resize is no scratch, slide, drag or
  lost tap. A 180 degree rotation that leaves the image rectangle unchanged is not detected. A touch the
  system cancels lifts only that finger.
- Upright (a view taller than wide) and in the tabletop posture the picture moves to the top or above the
  fold and on-screen DualShock 4 style controls go under it (`ps4_view_controls_split`, needing 260 pt of
  height; `modules/libScePad/ps4_touch_pad.h` for positions and fingers; `ps4_ios_touch_pad.m` for the view).
  They feed the same pad state as a controller (`ps4_pad_set_touch`); a tap or stick flick shorter than the
  time between two pad reads is still seen once. Automatic mode hides them while a controller is connected.
  Touches on them never reach the game view, so two resting thumbs do not open the settings. Seen only in the
  iPad simulator (upright, and with a made-up fold); presses went through the view's touch methods, not
  real fingers. Latency and multi-finger play are unmeasured.
- The game allows both portrait orientations on iPhone where iOS supports them. iPad keeps its landscape mask. In a portrait phone view
  at least 600 pt wide, reserve a 40 pt centre band when UIKit reports no division. This uses the
  simulator fold width so the controls stay below the midpoint when flat. A real division takes priority.
  The host checks again half a second after hinge status changes. The settings menu covers the whole view.
- Three further device losses on the portrait build coincided with GPU firmware signature 704.
  The surviving log ended about 18 seconds after returning to landscape. Two failures occurred
  during presentation and one during semaphore refresh. The cause remains unknown.
  To reduce presentation work, phone screens with a short side of at least 600 pt now use at most
  2 pixels per point (1902×1338 in inner landscape). This leaves the guest render size unchanged.
  Compare stability and text sharpness in both orientations. Verify upside-down rotation on hardware.
- Checked in the iPhone Duo simulator (Xcode 27.1, iOS 27.1) with the settings preview
  (`tools/dev/ios_settings_preview.py`) and the simulator build's setup screen; the game renderer needs Metal 4,
  which the simulator lacks. Seen there: closed in both landscape directions, open flat, and the book posture
  (fold region 40 pt wide, image spanning it). Not seen: the tabletop posture and portrait on the inner
  display (covered by `tests/runtime/view_area_test.py` only). Held fingers across layout changes and the
  moved pause button are covered by `tests/runtime/game_mouse_test.py` only. An Xcode 27.2 build was installed on a Duo. On-device rendering and folding remain unverified.

Known gaps: A controller that disconnects during a song does not pause the game; input falls back to
touch and keyboard. The cost of relayout while the hinge moves has not been measured on hardware.

## Native screens

Setup, dialogs, launch errors and the settings menu's sheets (folder pickers, licenses: `ps4_ios_settings.m`)
follow [UI design](ui-design.md); the settings menu itself is the in-game menu every platform uses
(`runtime/gpu/ps4gpu/menu.cpp`). The shared native parts are in
`ps4_ui_kit.m` (backdrop, buttons, rows, dialogue box, prompt bar, controller presses). Game and save
dialogs use `PS4UIDialog` instead of `UIAlertController`, so a controller can answer them. The in-game menu, pause button
and performance overlay take the same colours through `runtime/gpu/ps4gpu`.

`tools/dev/ios_settings_preview.py` builds these screens without game files; launch arguments open each
one (see `apps/ios/settings_preview/preview_main.m`). `-PreviewDialogCovered` presses a virtual
controller's A on a covered and then uncovered dialog and logs PASS or FAIL.

## Status of the setup screen

[Review 0020](../reviews/0020-launcher-and-ios-boot-fixes.md) records an iPhone boot
with a SideStore install and the game folder used in place. Remaining checks include
iCloud Drive and USB folder pickers, persistence after reboot, a full copy with
progress and cancellation, DLC and save import. See the [device checklist](ios-device-checklist.md).
