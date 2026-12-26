# iOS device checklist (P3D)

Updated 2026-12-20. Record the revision, SDK, OS, device model, memory mode,
frame cap and resolution for each new run. Keep identifying details private.
Older build labels below identify historical observations. Scripted results
use `PS4_MOUSE_SCRIPT` or `PS4_PAD_SCRIPT`. Record real touch separately.

## First checks on a new device

1. Verify setup with the player's extracted folder, launch again and confirm the
   folder remains available. Play a song through results and check save persistence.
2. On iPhone Duo, start on the outer display and open, rotate, partially fold and
   close without restarting. Check camera clearance, the image, pause button,
   overlay, six touch targets and side-bar scratches after every transition.
   Compare tabletop and book layouts with [the geometry rules](ios-app-internals.md).
   Mid-song, hold a note and fold, open and close under the thumb: the note stays held and nothing
   scratches or slides. In the book posture the pause button sits right of the fold; tap and long-press it.
   Note hitches or audio drift while the hinge moves.
   With a controller, connect and disconnect it while the settings sheet is open (the list updates) and
   during a song. Rest a palm on the screen edge while holding notes: they stay held.
3. Leave mid-song, return and verify pause, audio sync and input. Include one
   sustained session with the Metal HUD off and note any freeze or thermal slowdown.

On 2026-12-20 the physical Duo running iOS 27.3 recorded five presentation thread aborts in
`SubmitExecution`. Each coincided with a GPU firmware event reporting `DSF Pause Timeout` (704).
The available game log reached the main menu fully open in landscape (951×669 pt at 3×) and ended
on the Display page with device loss. It used the 16G layout, 60 fps cap, 1080p game image, linear
scaling, no AA and no HUD. No report identified a guilty command buffer. The installed revision is
unknown. Recheck the Display page without moving the hinge, then repeat through rotations and folds.
Compare app and GPU event timestamps. The resize synchronization changes have no confirmed link to
the timeouts. Check flat and folded portrait separately, including controls below the centre gap.

It happened again on 2026-12-26 (iOS 27.3.1, open landscape, 2x drawable, 60 fps, about 14 minutes into a session, in a
song): the same `DSF Pause Timeout` (704) with the GPU idle and at its lowest performance state, so neither load nor the
3x drawable is needed. The iOS driver patch now drops the frame on a timeout or internal error of the
Metal queue instead of losing the device, up to 64 failed commits in 10 s, and logs
`[kosmickrisp] GPU error <code>: ... (continuing)`. That recovery has not been seen on a device: after
the next reset, look for that line and whether the picture and input go on.

For the fully open Duo, compare the physical hold with the app's device and scene logs.
On iOS 27.3 the camera-down hold with a horizontal hinge reported device direction 4
(landscape right) while the scene stayed in its previous landscape direction. On the inner display
iOS chooses the interface orientation itself (Apple tech talk 111461, "Prepare your app for iPhone
Duo"). With `UIRequiresFullScreen` set, the open Duo kept the scene in upright portrait for the
camera-down hold while Safari and Notes rotated; `requestGeometryUpdate` for portrait upside down
was declined. Removing the key for iPhone (it stays as `UIRequiresFullScreen~ipad`) let the scene
rotate to `scene orientation 2` on the device. The scene delegate also returns the supported
orientations (iOS 27); whether that alone matters on the inner display was not isolated. Verify on the open Duo that camera-down portrait rotates the whole scene (log
`scene orientation 2`) with the keyboard and game aligned. Check both landscape directions with the
hinge vertical; neither should show a portrait pad. Save different pad layouts open and closed,
then fold and unfold to confirm each returns. The app must never rotate the game independently of its window.

The October Xcode 27.2 install on Duo establishes installation only. Prior simulator
and geometry checks are in [review 0021](../reviews/0021-ios-settings-and-iphone-duo.md).
[Review 0015](../reviews/0015-menus-and-cleanup.md) records installation of `menus-1`
and `bars-1` and a user report that touch menus and swipe scratch worked on `menus-1`.
That report did not enumerate every row or verify side-bar scratch.

Already verified by the user on earlier builds: 60 fps over a 20-minute iPad session in all
songs (`dev-8`), saves and all 53 DLC, sharp native-resolution picture on both devices (`dev-11`).

## Touch in the game's menus (new in `touch-2`)

Scripted on the iPad (`local/ios-signing/device-logs/touch-run-1`); never launched on the iPhone.

1. Song list, slow drag: rows and the white band follow the finger pixel by pixel; the highlighted
   song stays highlighted until it reaches an edge; nothing is confirmed.
2. Song list, flick: the list coasts and slows down; a new touch stops it; it stops cleanly at the
   first and last song.
3. Song list, taps: a tap on another song selects it (jacket and preview change); a second tap
   confirms. A touch that moves never confirms.
4. Song list, swipe left/right: the difficulty changes.
5. Costume and accessory lists, CONFIG, CUSTOM: a drag scrolls in row steps; on costume lists a
   tap previews and a second tap equips; on config a tap selects a row and tapping the value
   halves changes it.
6. Legend buttons at the bottom right (Back, Sort, Difficulty, Shuffle, Favorite, L1/R1 in the
   SOCIAL and COLLECTION viewers): act on touch-down and repeat while held.
7. Main menu, pause menu, step menus: one tap selects and confirms; drags do nothing.
8. Logos and the opening movie: a tap skips them. Notice windows close on a tap.
9. Feel: tap slop (10 layout units), flick threshold and coast length are untuned for real fingers.

## Touch in the menus added after `touch-2` (build `generated/ios/menus-1`, installed on both devices 2026-10-14)

Verified on macOS only, with scripted mouse and finger input (local agent notes (not distributed)).

1. TUTORIAL: rows by tap, drag to scroll, the two tabs ("Tutorial", "Game Help") by tap.
2. SOCIAL: a character by tap, an event by tap, Yes / No by tap; touching the portrait on the event screen must
   not change the character.
3. COLLECTION: CHARACTER (a tap selects and shows the model, a second tap opens the viewer), the viewer's menu
   and its outfit / voice / pose lists, SCORE (rows, drag, the two difficulty arrows), CREDIT (a tap opens the
   staff roll's pause menu: End).
4. SYSTEM -> CROSS-SAVE: Save / Load by tap (a message follows: signed out).
5. Song list: the two drawn difficulty arrows by tap. "Change game settings" -> GAME MODE rows by tap.
6. A partner list with more than 8 characters, if one exists: only a drag moves the cursor there.

## Touch during a song (redesigned after `touch-2`; build `generated/ios/menus-1`, installed on both devices 2026-10-14)

Verified on macOS with scripted fingers; the game's own scratch counter confirmed every scripted scratch.
Nothing is drawn for touch: the game's six targets are the buttons.

1. Thumbs on the targets: each side of the screen (the outer third) belongs to its three targets, the nearest
   target wins. Are the areas generous enough on the iPhone and the iPad? Any wrong button near a border?
2. Hold notes: keep the finger down; it may move a little (24 layout units) without losing the note.
3. Sliding from one target to the next: the old button is released and the new one pressed.
4. Scratch with either thumb: a quick swipe or flick anywhere, also starting on a target (the target's note is
   pressed as well). Does a normal tap ever scratch by accident? Does a deliberate flick always scratch (the
   threshold is the game's own: about 600 layout units per second, or 20 units within one frame)?
5. Scratch by touching the middle of the screen (between the two outer thirds): at once, no movement needed.
6. Hold a note with one thumb and flick the other; flick the holding thumb.
7. Fever: three scratch rings in a row by swipes.
8. Pause: tap the top centre; Back in the pause menu resumes.
9. Taps while a song loads and right after it ends do nothing now (they used to press Cross).
10. After a session, `Documents/logs/ps4-recomp.log` has `[touch] note input (...)` lines with the real latency
    and the number of scratches.

## Native settings sheet

The iPhone Air user confirmed the new screen, overlay scale and pause while
open. Check the following separately on each device.

1. Open with a long press on pause, a two-finger hold, F1 and held L3+R3.
2. Stop an inertial scroll with a tap over a frame-rate choice. Verify the
   value stays unchanged. Change a live setting deliberately and verify it
   after closing. Check a restart-required setting after relaunch.
3. Close with Done, swipe down and controller Circle. Check the game resumes
   without receiving the closing input. Test d-pad navigation and press-to-bind.
4. Open the sheet across rotations and folds and try the folder pickers.

## Look and dialogs (checked in the simulator only)

1. Settings, setup, a save dialog, a text-entry dialog and the launch error: text readable, nothing under
   the camera or the fold, also at the largest text size and with Increase Contrast and Reduce Motion.
2. Controller only: move, choose and cancel in each; the prompt pills match the controller's symbols. The
   press that answers a dialog does not act in the game.
3. Disconnect and reconnect the controller while a dialog is open.
4. A dialog that appears during gameplay while fingers are on the screen: nothing is answered by them.

## On-screen controls (upright and tabletop; not yet run on any device)

1. iPhone Duo inner display upright and in tabletop posture, no controller: picture on top, controls below,
   nothing on the fold. Closing, opening and rotating switches without a stuck button.
2. Play a song with them: d-pad and face notes, holds, two notes at once, scratches with each stick. Note
   missed or late inputs against the drawn-target touch play.
3. Slide between face buttons; rest two thumbs for two seconds (the settings must not open).
4. Connect and disconnect a controller: the controls hide and return ("Touch Controls" Automatic).
5. Open the settings and a save dialog while holding a button: nothing stays held afterwards.

## Leaving and returning

Scripted on the iPad with a background/foreground cycle (`life-1..3`): same process, 60 fps after.

1. Mid-song: leave (home gesture) and return; the game's own pause menu should be up (the user saw
   it missing on `life-2`; the status report was changed afterwards and is unverified). Resuming
   from it should sound in sync.
2. App switcher peek, Control Centre, notification pull-down, locking the device.
3. A call or an alarm during play.

## Pointer devices

Compiled only; cannot be injected.

1. Apple Pencil hover moves the selection in the game's menus and the pointer in the settings
   menu; touching down clicks.
2. Trackpad or mouse on the iPad: pointer hover, two-finger scroll in lists, secondary click = back.

## Performance and display

1. iPhone Air: frame rate and heat over a few songs at the native-resolution drawable (the user
   saw 60 fps falling to about 48 fps after a few minutes on the earlier 1x drawable). If it is
   worse, lower "Render resolution" in the settings menu and note the value that holds 60 fps.
2. Whether the Metal HUD now shows Game Mode on.
3. The app name and icon on the home screen.

## macOS (not device, but unseen)

1. `python3 tools/run_p3d.py`: Dock icon in the macOS shape, Dock label and menu-bar name with the
   game title.
