# UI design

One look and one set of interaction rules for every screen this project draws itself. The screens should
feel like part of the game. Persona 3's look: bright saturated blue, white capitals, a triangle mosaic, a large
ringed disc, white selection bands, white button-hint pills and light dialogue boxes. Persona 5's look: red
and black shards, stars inside each other, cut-out letters and boxes with crooked edges. All shapes are drawn in code. No
game images, fonts, logos, characters or other game files belong in the repository.

The values live in [`runtime/gpu/ps4gpu/ui_theme.h`](../../runtime/gpu/ps4gpu/ui_theme.h), plain `#define`
constants that C, C++, Objective-C and Swift read. Change a value there, not in a renderer.

| Surface | Renderer | Follows this document |
|---|---|---|
| iOS setup, dialogs, launch errors | UIKit (`ps4_ui_kit.m` in the runtime overlay) | yes |
| iOS on-screen controls | UIKit (`ps4_ios_touch_pad.m`) | yes |
| In-game settings menu on every platform, quit and restart prompts, pause button, gesture feedback | Dear ImGui draw lists (`menu.cpp`, `menu_draw.h` in `runtime/gpu/ps4gpu`) | yes |
| Performance overlay | presenter (`runtime/gpu/ps4gpu/perf_overlay.h`) | yes (`INK` panel, white text) |
| macOS launcher | SwiftUI (`apps/macos-launcher`, shapes in `LauncherTheme.swift`) | yes |
| macOS app icon and disk image window | SwiftUI (`apps/macos-dmg/Pictures.swift`, with the launcher's shapes) | yes |
| Linux launcher | Dear ImGui with the SDL3 renderer (`apps/linux-launcher`, shapes in `launcher_theme.h`) | yes |
| macOS alerts and file panels, iOS file pickers and menus, Linux folder dialogs (portal) | system | stay native |

## Setup and settings

The desktop launchers have one screen: the two games side by side, each with one main button that says
what comes next (Add game, Build, Update, Play). Folders and options are one step away, in a box over it,
and a change there is saved at once. On iPhone and iPad setup goes **Game → Extras → Import → Play**, because
the Mac has already built the code.

Validate a game before building it. Show the build's progress by default and keep the full log behind
Details.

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
| `NIGHT` | `#0B0C7C` | settings menu backdrop top, its help and prompt bar |
| `DEEP` | `#0A2F9E` | backdrop top, title bars |
| `SKY` | `#0956D6` | backdrop bottom |
| `DISC` | `#0A58DA` | the ringed disc on the backdrop |
| `ROW` | `#0A3FB0` | rows and buttons on blue; blue text on white |
| `PANEL` | `#0879D0` | the settings menu's list disc; only white text on it |
| `CYAN` | `#35D4F5` | rings and ornaments, never text |
| `WHITE` | `#FFFFFF` | the selected band; text on blue |
| `MUTED` | `#CFE0FF` | secondary text on blue |
| `PALE` | `#9DA6E6` | the settings menu's pages that are not open |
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
| `P5_RED` | `#D50A14` | Persona 5's look: backdrop and selected band; only white text on it |
| `P5_DEEP` | `#7C0208` | Persona 5's look: shade of the backdrop |
| `P5_BLACK` | `#0B0A0C` | Persona 5's look: plates and list panels; text on white |
| `P5_SMOKE` | `#2A272B` | Persona 5's look: rows on black |
| `P5_MUTED` | `#D9D2D4` | Persona 5's look: secondary text on black |
| `P5_CYAN` | `#6CF0EE` | Persona 5's look: switches that are on (black text), ornaments |
| `P4_YELLOW` | `#FFD21E` | Persona 4's strip and mark on the Games page; only black text on it |
| `P4_SHADE` | `#F2A900` | dots on that strip |

## Type, spacing and shape

- Four roles: display (28 pt, black weight: screen titles), heading (18 pt, heavy: sections and buttons),
  body (17 pt, medium) and caption (13 pt, medium). Upright system font, scaled with the user's text size.
- Screen titles and section headings are white capitals with a hard drop shadow (2 pt right and down,
  `INK`). Sentences, rows and button titles keep normal case. Screen readers get the text as written.
- Spacing steps: 4, 8, 12, 16, 24 pt. Corners 6 pt. Tappable controls are at least 48 pt high. Dialogs
  are at most 560 pt wide.
- In Persona 3's look only name tags lean (0.2 pt sideways per pt of height); rows, buttons and boxes are
  upright. In Persona 5's the edges of boxes and buttons do not meet at right angles, and titles and main
  buttons are turned by 2 to 5 degrees.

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
- **In-game settings menu**: see [below](#in-game-settings-menu). The quit and restart questions are
  dialogue boxes with an amber primary answer.
- **Launchers** (macOS and Linux, the same design): the window is torn in two, Persona 3 at the left on its disc
  and mosaic, Persona 5 at the right on red shards and stars. Each half has the game's name, its main button,
  what is in the game, and "Folders & options…". The black bar below them holds the switch that puts the songs,
  dancers and SOCIAL of both games in either one. A box over the window has the style of its game. The
  button Return presses is the filled one.
- `tools/dev/launcher_preview.py --output generated/macos/launcher-preview` renders the macOS launcher's screens
  to PNG files without building or running anything. `tools/dev/linux_launcher_preview.py --output
  generated/macos/linux-launcher-preview` does so for the Linux launcher on a Mac; on Linux it is
  `persona-dancing-launcher --preview DIR`.

Over gameplay, draw only what the player asked for (menu, overlay) or must see (pause button, hold
progress), keep it small and away from the note targets, and add no backdrop or decoration.

## In-game settings menu

One menu for macOS, Linux, iPhone and iPad, drawn with Dear ImGui draw lists by the presenter
(`runtime/gpu/ps4gpu/menu.cpp`, shapes in `menu_draw.h`). It does not use ImGui widgets, windows or
navigation: rows, values, focus and input are the menu's own, so every platform gets the same look and
rules. It follows the game's CONFIG and song list screens, drawn from scratch.

**Look.** The menu and its dialogs have the look of the game's menus of this run (`[display] menuLook`): the
description below is Persona 3's. `ps4gpu_draw::Tone` gives Persona 5's colour for each token. In its look the
backdrop is red with shards, black cracks and stars; SETTINGS is in cut-out letters; the disc is a black
panel with a slanted edge on torn white paper; the focused row is a red band with white text; ON is cyan;
the open page, section labels, dialogs and their buttons are crooked boxes, the primary answer red. What belongs
to one game keeps its colours in both looks (`ps4gpu_draw::Raw`).

Headings are Barlow Condensed Black and text is Barlow Semi Condensed SemiBold (`runtime/gpu/ps4gpu/fonts`, SIL OFL
1.1), with Noto Sans for the characters they lack.

**Layout.** Laid out in units on a canvas at least 1280 units wide or 720 high (the drawable scaled to fit;
on touch screens a unit is never smaller than 0.85 points, so rows stay at least 44 points high). The
canvas keeps clear of the side insets the host reports.

A screen that is higher than wide, up to 1100 units (a phone held upright, an unfolded one), has its own arrangement: the pages
are a line of tabs below the header, the list takes the full width and a value goes below its label when both do not fit.
The Games page shows the three games as bands, one below the other. `PS4_MENU_FAKE_DEVICE` shows it on a Mac.

- Backdrop over the whole drawable: `NIGHT` to `DEEP` from top to bottom, a few still four-point sparkles
  and a scatter of confetti triangles (cyan, pink, yellow, lime) along the leading edge.
- Header: SETTINGS in heavy white capitals with an `INK` shadow. At the other end the marks of the three games:
  3 on a blue disc, 4 on a yellow screen, 5 on black paper, dimmed for a game that is not there. With Persona 3
  and 5 both there, the corner is torn off and shows the other game's look. The marks open the Games page.
- The pages stand in a column at the leading side, as in the games' main menus: GAMES, DISPLAY, SYSTEM, PROGRESS,
  CONTROLS, DLC between the L1 and R1 prompts (none for touch). The open one is larger, with an outline.
- The list disc: a large `PANEL` circle whose leading arc shows, a white rim and a dotted white ring
  outside it. Rows lie across it and are clipped by the arc, as in the song list.
- Rows: white text on the disc. The focused row is a full-width white band with `ROW` text and a short
  `INK` bar at its leading edge. Section labels are heavy capitals with a
  sparkle and a line.
- Values sit at the trailing end of the row: a choice is `◀ value ▶` with round `INK` arrow buttons that
  dim at either end; a switch is a two-part ON | OFF pill (the active part amber with `INK` text for ON,
  `INK` with white text for OFF); a level is a track with a knob and its number. A locked value (an
  environment variable fixed it) is dimmed and carries a lock mark.
- Bottom bar (`NIGHT`): the help line at the leading end, white (errors in `DANGER_ON_BLUE`), and the prompt
  bar at the trailing end. The help line names consequences only: applies on next launch or after a
  restart, locked by a variable, a failed save, a binding conflict. Self-explanatory rows have none.
- Dialogs (quit, restart, press-to-bind, binding conflict): a `PAPER` box with a slanted `ROW` name tag
  over a dimmed screen, answers as buttons in a row; the primary answer is amber.

**Games page.** The menu's first page is torn in two like the launcher: Persona 3 on blue at the left, Persona 5 on red
at the right, and Persona 4 on a yellow strip below. Each part says if the game is playing now, added or not, how many
songs its disc has and how many add-ons were found, and whose menus are used. Its buttons open its list on the DLC
page and switch to its menus, which asks for the restart. A game that is not there is dark and says what to do.
The arrows go to the nearest button that way. The game fills the view (`ps4gpu_menu_set_games`, `p3d_games_menu.c`);
without it the page has one row with the running game.

**DLC page.** The folder, then one row for each game with its number of add-ons. Selecting it lists them.

**Controls page.** A switch for mouse and touch, the controller choice, then a binding table: input name,
keyboard cell, controller cell. The focus moves between cells with left and right. A cell whose input also
drives another button shows a yellow warning mark. Capturing shows a dialog with a countdown ring.

**Platforms.** The host supplies the same callbacks everywhere (`Ps4GpuMenuHost`). Rows that do not apply
are left out: Fullscreen and Window size on iOS, Touch controls off iOS, the Metal HUD outside macOS.
Folder fields take typed text on desktop. On iOS the host adds action rows instead (choose the DLC folder,
import saves, licenses), which open the system document picker or a text view
(`Ps4GpuMenuHost.actions`). The UIKit settings screen is retired.

**Input.**

| Action | Controller | Keyboard | Mouse and touch |
|---|---|---|---|
| Move | d-pad, left stick (repeats after 0.4 s, every 0.1 s) | arrows | hover; drag or wheel scrolls |
| Change a value | left / right | left / right | the arrows, the switch halves, the track |
| Select, change | Cross | Return, Space | click or tap the row |
| Back, close | Circle | Escape | the Close prompt |
| Page | L1 / R1 | Q / E | the page names and their L1 / R1 marks |
| Default of the focused setting | Square | Backspace | |
| Controls cell: add, clear | Square, Triangle | right click, Backspace | |
| Close the menu | L3+R3 held | F1 | |

The prompt bar shows the actions that work now, drawn as glyphs of the last input: PlayStation or Xbox
style buttons for a controller (`[display] buttonIcons`: auto follows the controller's labels, or always
PlayStation, or always Xbox), key caps for the keyboard and mouse, plain tappable labels for touch. Every
prompt is also a button.

**Motion.** The disc and rows ease in over 0.22 s when the menu opens and slide 0.15 s on a page change; the
focus band glides 0.12 s; dialogs grow in 0.15 s. Nothing moves on its own.

**Preview.** `tools/dev/settings_menu_preview.py --output generated/settings-menu-preview` draws every page to PNG files in
both looks, for several sets of games and for the sizes of a Mac window, a phone and a tablet. It compiles the real
`menu.cpp` with placeholder data and needs no game and no GPU, only the build folder of `tools/build_ps4gpu.py`.

Escape with the menu closed opens the quit question. The game's own QUIT item on the main menu asks in
the game's style instead and quits through `ps4gpu_menu_quit_now()`.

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
