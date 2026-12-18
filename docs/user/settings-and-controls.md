# Settings and controls

How to change the game's settings and what the controls are. The in-game settings menu writes
the settings file; the file can also be edited by hand while the game is not running.

**Settings file.** `~/Library/Application Support/PS4Recomp/CUSA12636/config.toml` (or
`$PS4_CONFIG_PATH`), a TOML subset written with the defaults at the game's first start and by the in-game menu. Defaults, then the file, then
environment variables (the complete list is the header comment of `core/ps4_config.h` in the
patched translator checkout, `local/ps4recomp-full/pkg/runtime`):

| Section | Keys |
| --- | --- |
| `[system]` | `isPS4Pro` (Neo mode, next launch) |
| `[display]` | `showFpsCounter`, `metalHud` (macOS, Apple's Metal HUD, default off), `frameRateCap` (30, 60, 120, 240; 120 and 240 apply in songs), `renderHeight` (0 or 540 to 2160 step 180, next launch), `fullscreen`, `windowHeight`, `scalingFilter` (0 linear, 1 FSR 1), `sharpness` (0 to 10), `anisotropicFiltering` (0, 2, 4, 8, 16), `antiAliasing` (0 off, 1 FXAA), `pauseButton` (auto, on, off), `touchControls` (iPhone and iPad: auto, on, off), `buttonIcons` (iPhone and iPad: auto, ds4) |
| `[dlc]`, `[saves]` | `folder` (DLC root; save-data root, default `~/Library/Application Support/PS4Recomp/saves`) |
| `[input]` | `controller` (auto, keyboard, device), `controllerName`, `mouse`; `[input.keyboard]` and `[input.pad]` bindings by action |

A malformed file is reported and ignored (and never overwritten). Per-run overrides include
`PS4_METAL_HUD=1`, `PS4_PERF_OVERLAY=1`, `PS4_ADDCONT_DIR` and `PS4_SAVEDATA_DIR`.

**Opening the settings menu.** macOS: F1 (Esc asks to quit). Controller: hold L3+R3 for one second.
Touch: during a song, long-press the pause button at the top centre, or beside the fold on a partly folded
iPhone Duo (a tap pauses the game);
elsewhere hold two fingers still for one second. The game sees no input while the menu is open.

**Keyboard** (remappable): arrows or WASD for the d-pad; Space, Return, K or Z for Cross; L, O or X
for Circle; J, U or C for Square; I, Y or V for Triangle; Q and E for L1 and R1; 1 and Left Shift for
L2; 2, 3, Left Control and Right Shift for R2; R, Tab, P or M for Options. Cmd-Q quits; Ctrl-Cmd-F
toggles full screen. Controllers use the extended-gamepad mapping, DualSense and DualShock included.

**Mouse** (macOS): in the game's own menus hovering selects, clicking confirms and the wheel scrolls.
**Touch** (iOS): menus by tap and drag (taps select, a second tap confirms, flicks scroll); in songs the
outer thirds of the screen are the six targets, a flick or swipe scratches, and hold notes follow
the finger. Hardware keyboards work on iPad.

## Known limits

- In the partner picker, lists longer than eight entries support dragging the list or using
  directional controls. Tapping or clicking a row directly is disabled for those lists.
- Short frame-rate dips: about 13 to 36 fps for roughly 4 seconds after a save, and 35 to 47 fps
  around the gameplay fail/result transition (observed on an M1 Pro).
- Neo mode at 2160p runs at 44 to 50 fps on an M1 Pro; 60 fps at 1440p and below.
- The 30 fps cap halves game speed (the menu labels this).
- The render resolution cannot change during play (the game builds its layers once at boot;
  restart to apply it). The 4K-to-window downscale is a plain linear blit.
- Frame caps of 120 and 240 apply during songs only; menus and the HUD step per frame.
- Binding several keyboard keys to one button is confusing in the controls page.

The original feature design (rationale, reference projects, implementation order) is kept in
[the archived design record](../../archive/docs/features-design.md).
