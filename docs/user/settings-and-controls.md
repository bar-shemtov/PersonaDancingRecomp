# Settings and controls

Open **CONFIG → PORT** in the main menu. The quick settings are **Persona 5 menus**, **FPS counter**,
**Mouse and touch** and **Skip intro**. Choose **OK** in CONFIG to save them.
Skip intro skips the logos and opening movie on the next launch.

| Open | Change |
| --- | --- |
| Display | Resolution, scaling, frame rate and display options for this device |
| System and saves | Menus (Persona 3 or Persona 5), PS4 Pro mode, Skip intro and save settings |
| Cross-save | [Your own server](#cross-save) and the code that links your devices |
| Progress | Unlock songs, ALL NIGHT, partners, outfits and SOCIAL events in the current save |
| DLC | Add-on folder and list of detected add-ons |
| Custom controls | Active controller, button and keyboard bindings |

These pages save edits independently of CONFIG's OK button. On desktop, select
a binding and press Cross or Enter to replace it. Square or right-click adds
another input. Triangle or Backspace unbinds it. Check the conflict prompt before
moving an input from another action. On iPhone and iPad, choose the action in
**Controller & Buttons**. Keyboard bindings appear with a keyboard connected.
Mobile groups save imports and DLC under **Saves & DLC**.

## Picture quality

**CONFIG → PORT → Display → Quality** sets several rows at once. Each can also be changed by itself, which shows as **Custom**.

| Quality | Resolution | Anti-aliasing | Depth of field | Shadows | Anisotropic filtering |
| --- | --- | --- | --- | --- | --- |
| Low | 720p | FXAA | Off | Half size | Game |
| Medium | 900p | FXAA | On | Half size | Game |
| High (default, as on the PS4) | 1080p | Game | On | Full size | Game |
| Ultra | 2160p | Game | On | Full size | 16× |

Resolution and shadows change when the game restarts, the rest at once. A **frame rate** of 30 halves the work of the GPU
and saves battery. It applies while a song runs, at its normal speed.

## Menus of either game

**CONFIG → PORT → System and saves → Menus** chooses whose menus you see, in either game: this game's, Persona 3's
or Persona 5's. **Persona 5 menus** among the quick settings switches between the two. It needs no restart: with the main menu open, it changes as soon as you close the settings.
Anywhere else it changes the next time the main menu opens, so a song is never interrupted. The main menu, song
list, outfits, CONFIG, COLLECTION, TUTORIAL, and SOCIAL follow it, and so do the menus' music and clicks. The title screen stays that of the game you started.
Songs and SOCIAL events look like their own game with either choice: a Persona 5 song has Persona 5's display, pause
menu and results, a Persona 5 event its text box. The QUIT row of the main menu is only in P3D with Persona 3's menus.

SOCIAL opens with that game's characters. Press **Square** on the list of characters to change to the other game's,
which look as they do there. Your save keeps the progress of the two SOCIALs apart. COLLECTION lists the dancers of both games, and those of Persona 4 with its folder.

The other game's menus need the [other game's folder](#songs-of-the-other-game); without it you see this game's.
With the folder set, dancers of both games take turns in the main menu.

## Unlocking songs, outfits and SOCIAL

**CONFIG → PORT → Progress** changes the save you are playing. It is made for testing; back up the save first if
you care about its progress.

| Row | Effect |
| --- | --- |
| Open all songs | A switch. Your records stay as they are, and turning it off locks the songs again |
| ALL NIGHT difficulty | A switch for the fourth difficulty of every song. The game also opens it once you have played the last song |
| Unlock all partners | Cannot be undone in this save |
| Unlock all outfits | Costumes, hair and accessories, of both games with the other game's folder. COLLECTION also shows every dancer. Cannot be undone in this save |
| Unlock all events | Every SOCIAL event, marked as new |
| Mark all events as seen | Finishes SOCIAL without its rewards. The CUSTOMIZE modifiers it gives are unlocked |
| Start SOCIAL over | Locks every event. The game unlocks those you have earned again |

The switches change at once. Press one of the other rows twice to run it. The page opens once the main menu has been shown. The game writes the changes at its next save, for example
when you go from the song list back to the main menu.

## Cross-save

**SYSTEM → CROSS-SAVE** in the main menu carries your save between your devices: Mac, iPhone, iPad and Linux. The original used
PlayStation Network. Here it uses a small server that you run yourself, for example on a home server;
[how to set it up](../../server/cross-save/README.md). Without one nothing is sent anywhere.

Link your devices once:

1. On the first device choose **CROSS-SAVE**. The settings open. Enter your **server**, then choose **Create a link code**.
2. On each other device enter the same server and, under **Enter a link code**, the code of the first one. It is hidden there: choose **Link code** to see it, again to hide it.

After that **Save** sends this device's save to the server and **Load** gets the one that is there. Both show the two saves with date and time played
and ask before one replaces the other. It never happens by itself, so save on one device before you go on with the other.

- The progress in the songs of all games is in it, Persona 4's too. DLC, settings and controls are not. P3D and P5D have separate saves.
- **Load copies your current save first**, to `cross-save-backups` in the game's folder of saves. The last five copies are kept.
  To go back, close the game and put the copy's `SYSTEM` folder in place of the one in `user_…/savedata`.
- The code is the key to your saves. Whoever has it can read and replace them, and without any linked device or the code they cannot be read again. Write it down.
- "Failed to access save data" means that the server did not answer or refused. The Cross-save page tells why.
- On iPhone and iPad a server at home needs a permission. Choose **Allow** when iOS asks about devices on your local network, or turn the app on
  in Settings → Privacy & Security → Local Network. A server with an `https` address on the internet does not need it.

## Settings file

- macOS uses `~/Library/Application Support/PS4Recomp/CUSA12636/config.toml`.
- Linux uses `$XDG_DATA_HOME/PS4Recomp/CUSA12636/config.toml`, normally
  `~/.local/share/PS4Recomp/CUSA12636/config.toml`.
- On iPhone and iPad, look for `config.toml` in the app's folder in Files.

Edit the file with the game closed. The game applies defaults, then the file,
then per-run overrides. On desktop `PS4_CONFIG_PATH` selects a different file.

| Section | Keys |
| --- | --- |
| `[system]` | `isPS4Pro` (Neo mode), `skipIntro` (both next launch) |
| `[display]` | `showFpsCounter`, `metalHud` (macOS, Apple's Metal HUD, default off), `frameRateCap` (30, 60, 120, 240; applies in songs, menus run at 60; 240 has not been tested on a 240 Hz screen), `renderHeight` (0 or 540 to 2160 step 180, next launch), `fullscreen`, `windowHeight`, `scalingFilter` (0 linear, 1 FSR 1), `sharpness` (0 to 10), `anisotropicFiltering` (0, 2, 4, 8, 16), `antiAliasing` (0 off, 1 FXAA), `gameAntiAliasing` (the game's own, default on), `depthOfField` (default on), `fullShadows` (default on; off: half size, next launch), `pauseButton` (auto, on, off), `touchControls` (iPhone and iPad: auto, on, off), `buttonIcons` (auto, ds4 = PlayStation, xbox), `menuLook` ([whose menus](#menus-of-either-game): auto, p3, p5; from the next main menu) |
| `[dlc]`, `[saves]` | `folder` (DLC root; save-data root, default `~/Library/Application Support/PS4Recomp/saves`) |
| `[otherGame]` | `folder`: your folder of the other game, `dlcFolder`: its DLC; [both are added to this game](#songs-of-the-other-game) (next launch) |
| `[persona4]` | `folder`: your folder of Persona 4: Dancing All Night, `dlcFolder`: its DLC, `japaneseFolder`: a copy with Japanese voices; [more](#persona-4s-songs) (next launch) |
| `[input]` | `controller` (auto, keyboard, device), `controllerName`, `mouse`; `[input.keyboard]` and `[input.pad]` bindings by action |

A malformed file is reported and ignored (and never overwritten). Per-run overrides include
`PS4_METAL_HUD=1`, `PS4_PERF_OVERLAY=1`, `PS4_ADDCONT_DIR`, `PS4_SAVEDATA_DIR`, `PS4_OTHER_GAME_DIR`, `PS4_OTHER_ADDCONT_DIR`,
`PS4_PERSONA4_DIR`, `PS4_PERSONA4_DLC_DIR` and `PS4_PERSONA4_JAPANESE_DIR`.

## Songs of the other game

With your own decrypted copies of both games, P3D can play the 25 songs from P5D's disc with their
dancers, stages, partners and movies, and P5D the 25 from P3D's. In the launcher, add both
games and leave **Both in one** on; each game then also gets the other's DLC folder. Or close the
game and write the folders in its `config.toml`. For P3D those are P5D's folders:

```toml
[otherGame]
folder = "/path/to/CUSA12380"
dlcFolder = "/path/to/P5D add-ons"
```

The songs follow the game's own in the song list. Each game unlocks as if you played it alone: it starts with
the same few songs and outfits, its songs open each other, and its conversations give its own outfits. The totals
its conversations ask for, such as combos and ranks, count that game's songs only. The CUSTOMIZE modifiers
are shared. To open everything at once, use [the Progress page](#unlocking-songs-outfits-and-social). The outfits you pick for them are saved for each dancer, apart from those
of the game's own dancers. The DLC of both games is listed once: most of it is the same in both.

Adding or changing the other game's folder rebuilds the game once, because the display of its songs and the text
box of its conversations are part of its program.

The other folders are only read. Remove the lines to hide the songs again; the outfits and results stay in
the save.

## Persona 4's songs

Both games can also play the songs of Persona 4: Dancing All Night, with your own decrypted copy of its US release
(CUSA12112, version 01.00). In the launcher, open **Folders & options…** of the game you play and choose the folder under
**Persona 4**, then build the game again. Its DLC folder is a choice of its own.

The songs come with their dancers, outfits, accessories, partners and voices, the notes and FEVER of Persona 4, its logo at the start and
the personas at the end. They are open from the start. Its story is not included. Scores, outfits and replays are saved in
`persona4.bin` next to the game's save; copy both when you move a save. Persona 3 and Persona 5 each keep their own.

The voices follow the language set in CONFIG. The US release has English voices only, so Japanese ones need a second copy of the
game that has them, chosen under **Persona 4 in Japanese**. On iPhone and iPad copy it into the app's folder as `persona4-japanese`. Of that copy only
`data/ps4.cpk` is used, so a folder with just that file is enough.

## Shortcuts

Press F1 on macOS or Linux, or hold L3+R3 for one second on a controller.
Touch: during a song, long-press the pause button at the top centre, or beside the fold on a partly folded
iPhone Duo (a tap pauses the game);
elsewhere hold two fingers still for one second. The game sees no input while the menu is open.

The menu's first page, **GAMES**, shows which of the three games are in this one, with their songs and add-ons, and
switches between the menus of Persona 3 and Persona 5. **DLC** lists the add-ons of each game.

**Keyboard** (remappable): arrows or WASD for the d-pad; Space, Return, K or Z for Cross; L, O or X
for Circle; J, U or C for Square; I, Y or V for Triangle; Q and E for L1 and R1; 1 and Left Shift for
L2; 2, 3, Left Control and Right Shift for R2; R, Tab, P or M for Options. Cmd-Q quits; Ctrl-Cmd-F
toggles full screen. Controllers use the extended-gamepad mapping, DualSense and DualShock included.

**Mouse** (macOS and Linux): in the game's own menus hovering selects, clicking confirms and the wheel scrolls.
**Touch** (iOS): menus by tap and drag (taps select, a second tap confirms, flicks scroll); in songs the
outer thirds of the screen are the six targets, a flick or swipe scratches, and hold notes follow
the finger. Hardware keyboards work on iPad.

## Known limits

- In the partner picker, lists longer than eight entries support dragging the list or using
  directional controls. Tapping or clicking a row directly is disabled for those lists.
- Short frame-rate dips: about 13 to 36 fps for roughly 4 seconds after a save, and 35 to 47 fps
  around the gameplay fail/result transition (observed on an M1 Pro).
- On an iPhone, songs drop to 45 to 58 fps for a second or two where a scene gets heavier (observed on an iPhone Air).
  Keep the resolution at 1080p: 900p was worse, and 1440p gets the phone hot and then runs at about 46 fps.
- Neo mode at 2160p runs at 44 to 50 fps on an M1 Pro; 60 fps at 1440p and below.
- The render resolution cannot change during play (the game builds its layers once at boot;
  restart to apply it). The 4K-to-window downscale is a plain linear blit.
- The frame rate setting applies during songs only; menus step once per frame. Some moving parts of a song's display
  do too: at 30 they take twice as long, at 120 half.
- Binding several keyboard keys to one button is confusing in the controls page.

The original feature design (rationale, reference projects, implementation order) is kept in
[the archived design record](../../archive/docs/features-design.md).
