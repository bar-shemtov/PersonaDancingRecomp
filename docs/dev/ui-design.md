# UI design

One look and one set of interaction rules for every screen this project draws itself. The screens should
feel like part of the game: bright saturated blue, white capitals, a triangle mosaic, a large ringed disc,
white selection bands, white button-hint pills and light dialogue boxes. All shapes are drawn in code. No
game images, fonts, logos, characters or other game files belong in the repository.

The values live in [`runtime/gpu/ps4gpu/ui_theme.h`](../../runtime/gpu/ps4gpu/ui_theme.h), plain `#define`
constants that C, C++, Objective-C and Swift read. Change a value there, not in a renderer.

| Surface | Renderer | Follows this document |
|---|---|---|
| iOS settings, setup, dialogs, launch errors | UIKit (`ps4_ui_kit.m` in the runtime overlay) | yes |
| iOS on-screen controls | UIKit (`ps4_ios_touch_pad.m`) | yes |
| In-game menu, quit prompt, pause button, gesture feedback | Dear ImGui (`menu.cpp`, `menu_theme.h` in `runtime/gpu/ps4gpu`) | yes |
| Performance overlay | presenter (`runtime/gpu/ps4gpu/perf_overlay.h`) | yes (`INK` panel, white text) |
| macOS launcher | SwiftUI (`apps/macos-launcher`, shapes in `LauncherTheme.swift`) | yes |
| Linux launcher | Dear ImGui with the SDL3 renderer (`apps/linux-launcher`, shapes in `launcher_theme.h`) | yes |
| macOS alerts and file panels, iOS file pickers and menus, Linux folder dialogs (portal) | system | stay native |

## Setup and settings

Desktop setup follows **Game → Extras → Build → Play**. On iPhone and iPad the
third step is **Import** because the Mac has already built the code. Highlight
the current step, validate the game before moving on and allow skipping extras.
Show build progress by default and keep the full log behind Show Details.

In CONFIG the game draws PORT with its own cursor, sounds and button legend.
Use short labels. Reserve extra text for consequences such as replacing saves,
restart requirements, conflicts and errors. Keep alternate binding gestures
discoverable. The [function guide](p3d-functions.md) describes the handoff from
an action row to the desktop or mobile settings page.

## Colour

Text and its background keep a contrast of at least 4.5:1; `tests/runtime/ui_theme_test.py` checks the
pairs in use and that this table matches the header.

| Token | Value | Use |
|---|---|---|
| `DEEP` | `#0A2F9E` | backdrop top, title bars |
| `SKY` | `#0956D6` | backdrop bottom |
| `DISC` | `#0A58DA` | the ringed disc on the backdrop |
| `ROW` | `#0A3FB0` | rows and buttons on blue; blue text on white |
| `CYAN` | `#35D4F5` | rings and ornaments, never text |
| `WHITE` | `#FFFFFF` | the selected band; text on blue |
| `MUTED` | `#CFE0FF` | secondary text on blue |
| `PAPER` | `#F0F3FA` | dialogue boxes |
| `PAPER_LINE` | `#A9B4CC` | edges of white pills |
| `INK` | `#141A33` | text on light and on amber; text shadows |
| `INK_SOFT` | `#464D66` | secondary text on light |
| `ORANGE` | `#FFA412` | primary actions, current values, the selection mark |
| `YELLOW` | `#FFE23A` | warnings and section marks on blue |
| `AMBER_TEXT` | `#8A4B00` | warnings on light |
| `DANGER` | `#B00F3A` | destructive actions on light |
| `DANGER_ON_BLUE` | `#FFD0D8` | destructive actions on blue |
| `CROSS` | `#8FB4FF` | the cross symbol, on `INK` |
| `CIRCLE` | `#FF8088` | the circle symbol, on `INK` |
| `SQUARE` | `#F3A0DC` | the square symbol, on `INK` |
| `TRIANGLE` | `#52DDB5` | the triangle symbol, on `INK` |
| `PINK` | `#FF4FA8` | mosaic only |
| `PURPLE` | `#7A4BE0` | mosaic only |
| `LIME` | `#B8F03C` | mosaic only |

## Type, spacing and shape

- Four roles: display (28 pt, black weight: screen titles), heading (18 pt, heavy: sections and buttons),
  body (17 pt, medium) and caption (13 pt, medium). Upright system font, scaled with the user's text size.
- Screen titles and section headings are white capitals with a hard drop shadow (2 pt right and down,
  `INK`). Sentences, rows and button titles keep normal case. Screen readers get the text as written.
- Spacing steps: 4, 8, 12, 16, 24 pt. Corners 6 pt. Tappable controls are at least 48 pt high. Dialogs
  are at most 560 pt wide.
- Only name tags lean (0.2 pt sideways per pt of height). Rows, buttons and boxes are upright.

## Components

- **Backdrop** (full screens and pages): `DEEP` to `SKY` from top to bottom, the ringed disc off the
  trailing edge, the mosaic down the leading edge (one column behind a list), a few still sparkles.
- **List row**: `ROW` with white text. Selected: a `WHITE` band with `ROW` text and an amber sparkle at
  the leading edge.
- **Button**: primary is amber with `INK` text. Selected: an inverted box with an amber outline and a
  sparkle. One primary button per screen.
- **Dialogue box**: `PAPER` with a slanted blue name tag holding the title, over a dimmed screen.
- **Prompt bar**: one white pill per action, with the connected controller's own button symbols, or the
  DualShock 4 pictures when the player chooses them. Shown only while a controller is connected; lists only
  actions that work on that screen.
- **DualShock 4 pictures**: an `INK` plate with a light rim; the cross, circle, square and triangle in their
  own colour; L1, L2, R1, R2 as named pills. Drawn in code, without logos.
- **On-screen controls**: those pictures under the game picture, on the backdrop without a mosaic. A press
  shrinks the button and lights an amber glow; the d-pad lights the pressed arm; a stick's cap moves.
- **In-game menu** (Dear ImGui): a `DEEP` window with a capital title, the ringed disc off its trailing
  edge and one column of triangles in the leading padding; `SKY` marks the open page with an amber line, and
  an amber outline marks the focused control. The quit question is a dialogue box with an amber Quit.
- **macOS launcher**: one dialogue box per step on the backdrop, its name tag naming the step. Buttons are
  amber (the Return key's action) or white with blue text; keyboard focus is the system's focus ring.
  `tools/dev/launcher_preview.py --output generated/macos/launcher-preview` renders every step to PNG
  files without showing a window, building or running anything.
- **Linux launcher**: the same steps and boxes as the macOS launcher. Buttons are at least 48 pt high, the
  amber one answers Return, and keyboard or controller focus is the amber outline of the in-game menu.
  `persona-dancing-launcher --preview DIR` renders every step to PNG files the same way.

Over gameplay, draw only what the player asked for (menu, overlay) or must see (pause button, hold
progress), keep it small and away from the note targets, and add no backdrop or decoration.

## Interaction

Every screen works by touch or pointer, by controller and by keyboard.

| Action | Controller | Keyboard | Label |
|---|---|---|---|
| Move | d-pad or left stick (repeats after 0.4 s, then every 0.1 s) | arrows | |
| Choose | A (Cross) | Return, Space | Select |
| Back one level, cancel | B (Circle) | Escape | Back, Cancel |
| Second action of a screen | X (Square) | | (named by the screen) |
| Previous / next section | L1 / R1 | Q / E | Section |
| Close the settings | Menu | F1 | Done |
| Change a value | left / right | left / right | Change |

- A selection mark is never colour alone: the band or outline changes shape or adds the sparkle.
- A button held when a screen opens does nothing on it. The press that closes a dialog is not passed to
  the game.
- A dialog takes input only after a short delay, so a press meant for the game does not answer it.
- Controllers can connect and disconnect at any time; hints and lists follow.
- Errors say what happened and what to do, in a dialog or a full screen that stays until dismissed.

## Motion and accessibility

- Motion is short (0.12 s for selection, 0.22 s for a screen entering) and happens only after input.
  Nothing loops, flashes or moves on its own. With Reduce Motion it is immediate.
- With Increase Contrast the backdrop ornaments are left out.
- Layouts scroll or stack at large text sizes; no text is truncated to make a layout fit.
- Backdrop ornaments are static (redrawn only when the view or its traits change). Their cost has not
  been measured on a device.
