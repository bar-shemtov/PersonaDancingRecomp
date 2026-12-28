# Combining P3D and P5D

Each game can use the other's disc: its songs, dancers, stages, movies, outfits and add-ons. The aim is one
game with the features of both. This guide says how the current state works, how to change and
test it, and what is still missing. The user's view is in
[Songs of the other game](../user/settings-and-controls.md#songs-of-the-other-game).
[Persona 4's songs](persona4.md) can be added to both as well.

## Why it works

P3D (CUSA12636) and P5D (CUSA12380) are two builds of one program with one numbering for their content:

- Songs are `100 × title + n`: 1xx are P3's and 2xx P5's. Characters follow the same rule. Both executables have
  the song, item and stage tables of both titles. [Game IDs and tables](game-ids.md) lists them.
- A file that is only on one disc is named by such a number, so the two discs do not clash.
- Both games already ship some content of the other, as add-ons. The code to play it was there.

So no assets are converted. The game that was started (the base) reads two more archives, and hooks correct the
places that assume the other title's content is missing or an add-on. Two parts exist in one executable only, the
song's display and the message windows. A build that is given both games
[copies the other one's code](#the-display-of-each-song-and-event).

## What was added

| Part | Where | What it does |
| --- | --- | --- |
| Settings | `core/ps4_config.c`, `[otherGame] folder` and `dlcFolder` (`PS4_OTHER_GAME_DIR`, `PS4_OTHER_ADDCONT_DIR`) | The two folders; empty means off |
| Archives | `games/p3d/p3d_other_game.c`, `p3d_mount_base_archives` | Checks the title ID in `param.sfo`, mounts the folder at `/other0` and binds its `ps4.cpk` and `data.cpk` with a lower priority. A path that both discs have comes from the base game |
| Songs | `enable_songs`, `p3d_song_available`, `p3d_song_addon` | Lists the 25 songs of the other disc after the game's own, once its rules open them |
| Titles and captions | `p3d_hook_init_resources`, `p3d_song_title_part`, `p3d_sprite_record`, `p3d_hook_telop_*` | Song titles are pictures: loads the other game's sheet next to the own one |
| Outfits | `p3d_hook_outfits_*`, `p3d_saved_costume`, `p3d_saved_hair` | Lets the other game's dancers wear what they own, not only their default |
| Add-ons | `add_addon_slots`, `modules/libSceAppContent` | Fills the other title's empty add-on slots and scans the second add-on folder. A number the base game has is skipped |
| Menus | `games/p3d/p3d_title.c`, `p3d_style.c`, `[display] menuLook` | Shows either title's menus in either game; the main menu's dancers come from both casts. See [Menus of either game](#menus-of-either-game) |
| Song display and message windows | `pkg/graft`, `runtime/boot/graft-*.json`, `games/p3d/p3d_graft.c` | Each song and event keeps the look of its own game. See [below](#the-display-of-each-song-and-event) |
| Folder choice | macOS and Linux launchers (Extras), `ps4_ios_setup.m` | The user picks the folders; the same game twice is refused |

The paths are below `pkg/runtime/` of the [translator overlay](translator-overlay.md). One source serves both games: `kGames`
in `p3d_other_game.c` has one entry per base game with its addresses, and the profiles in `runtime/boot/`
place the hooks. The guest side of each hook is in the
[function guide](p3d-functions.md#songs-of-the-other-game).

### Menus of either game

The two executables are more than one numbering: they are one source tree (`E:\P3DP5D\xrd757`) built twice, and
each contains **both** versions of nearly every menu. Both discs also hold both sets of menu files. Only about 90
functions differ.

- `cc3a0` (P5D `cf4e0`) returns a constant, 0 for Persona 3 and 1 for Persona 5, and the shared code branches on
  it. It is replaced by an answer **per caller**, from the return address: the functions in `LOOK_RANGES` get the
  title of the chosen menus, all others the running game. `RULE_RANGES` lists the callers inside those functions
  that decide which songs and dancers there are, their order, or what gets unlocked; they get the running game
  too, or the title of the song while its results are written. Without that the song list would drop the
  game's own songs. `SUBJECT_CALLS` are calls about one song or character, whose number is the answer.
- The main menu's open, task and return functions and the help window's create function call one version directly.
  They are replaced. The other version is code that the program never reaches, so the translator would skip
  it: hooks of kind `entry` ask for it.
- Each title draws its menu background and screen wipe in its own task, and creates only its own at boot. The
  other one is created there too. When the other main menu opens, the title screen's is hidden and the other
  one is shown as its own title screen does, since it covers the stage until the camera is in place. P3D's title
  screen expects its background to exist when you return, so there it is set idle instead of closed.
- `init_P3.bin` or `init_P5.bin`, the pictures all menus share, is requested for both. Each game's menus open the
  song title sheet by its own name, but the picture numbers come from the running game. The
  running game's sheet is therefore always loaded a second time under the other's name, and the other sheet gets a
  name of ours. All songs of the other title, DLC included, show their title from that sheet (`p3d_song_title_part`):
  their display looks for the sheet of its own title only.
- SOCIAL (`1160e0`, P5D `119220`) follows the look as a whole: both executables have both versions, both event
  tables (P3D `63aea0` and `63bfa0`) and both reward tables. The events' save flags are 0x1c00 to 0x1cb7 for
  Persona 3 and 0x1cc0 to 0x1d77 for Persona 5, so they never meet. `commuRewardTable.c` and the conditions in
  `128790` get the title of the character asked about, whoever asks. The Progress page counts both titles' events.
- Square on SOCIAL's list of characters changes to the other title's board (`p3d_social.c`). Each board has places,
  portraits and pictures for its own eight characters only, so the screen closes as with Circle, the button legend,
  the help line and the wipe are exchanged behind the closed wipe, and the screen starts again with the other look.
  `p3d_title_look` answers the other title until SOCIAL is left, `p3d_title_menu_look` stays the menus' own.
- Another choice in the settings applies without a restart (`p3d_style.c`), in the main menu only: no song or screen is
  taken from the player. An open menu leaves as if an item had been confirmed, but opens no screen; a menu about to open
  waits. Behind the closed wipe the game stops the menu music, exchanges the same pieces as SOCIAL does, loads the
  other clicks and opens the other main menu on the same item. It leaves with item 0's camera move, since CONFIG and SYSTEM have
  none and would never end. The menu's code for "which screen opens" is `20fd50` (P5D `212840`). `menus p3` and `menus p5` of the
  [dev control](testing.md) do it in a test.
- COLLECTION lists its own cast from the running game. The other eight dancers are added after it
  (`p3d_hook_collection_characters`, `da77a`), and [Persona 4's](persona4.md) after them. A dancer is known, and not `???`, once one of their songs was cleared.
- The 3D stage behind the main menu is only on its own disc, so the other look needs the other game's folder.
  Without it `p3d_title_look` answers with the running game.
- The next dancer of the main menu comes from `140d50` (P5D `144010`), a list of each dancer's friends. With the
  other game's folder the casts take turns.
- Beside the dancer, Persona 5's menu shows a black and white portrait. It finds the picture by the dancer's number
  without the hundreds (`5c8c40`), so the Persona 3 cast got those of Persona 5's and Elizabeth had none.
  `p3d_portraits.c` asks for more textures with the menu's own and fills them with the pictures of
  `p3d_portrait_data.c`. `tools/dev/portraits.py` draws those from close pictures of the 3D models in COLLECTION's View Mode
  (L1 zooms in), standing in their own poses from before a song. It keeps the thin lines the models already have and smooths nothing;
  the worn patterns behind them are our own. The dancer's height on the stage comes from a table with the same numbers
  (`43e8f0`), where Morgana and the twins are raised; `p3d_hook_menu_place` picks the rows for Junpei, Ken and Elizabeth.

The title screen still looks like the running game.

- The menu music is one cue sheet per title (`sound/bgm/p3d_bgm.acb`, `p5d_bgm.acb`) with the same cue numbers, so
  `p3d_title_media.c` loads the other file. The menus' clicks are group 1 of the common sounds (cues from 10000), also
  numbered alike; the other groups of that sheet are not, so it is loaded as a second player for the clicks only.
- In a build without the other game's code, the picture beside SOCIAL's choices is still that of the event: it has
  the same parts in both titles, so the message window draws the other title's sheet (`message_win_p3.bin`, `message_win_p5.bin`) with two part numbers and the place of the eyes changed.
  The event's number tells whose it is, whichever menus are shown.

### The display of each song and event

The two executables differ in 46 functions. Most are the message windows (`48c50`–`4eb10`, P5D `48c50`–`51c50`) and the
song's display with its notes, score, combo and FEVER (`188cd0`–`19d890`, P5D `18bf90`–`1a0380`). Each executable has
its own version only. Everything they call or read is in both.

- **At build time**, `full_boot_build.py --other-game` (or the app's builder, from the chosen folder) prepares the other
  `eboot.bin` too. `pkg/graft` copies those functions and the constants behind the loaded modules, at the same
  distance from each other, so branches and jump tables inside the copy stay valid. References that leave the copy are
  changed to the same function or variable of this executable. The translator then handles the copy like any other
  code: it is compiled ahead of time, and nothing is loaded or changed at run time.
- **The profile** `runtime/boot/graft-<from>-into-<to>.json` holds the ranges, the entries and the address of each
  counterpart. [`graft_profile.py`](../../tools/dev/graft_profile.py) writes it: it pairs the functions that are
  equal in both executables and reads the counterparts from the pairs. The translator checks both SHA-256 values and every
  reference, and refuses one that is not listed.
- **At run time**, `p3d_graft.c` replaces the ten functions through which the common code enters either version. A song
  gets the version of its number (`[data+218]` of the loading task), an event that of its number. Two kinds of
  message window are in a table that the game copies at boot, with their function and data size; an event of the other
  title exchanges the entries, and the 14 text colors.
- Copied code asks `cc3a0` too. It always gets its own title.
- The pictures need no change: each version asks for its own files by name, and both discs are mounted. The message
  windows' are loaded at boot, the other title's after the game's own.
- The pause menu, with the CONFIG and CUSTOMIZE pages opened from it, exists in both executables and needs no copy.
  `p3d_title.c` lets the menus' functions answer with the song's title for as long as the song has a pause menu (created at
  `5cc91` with the song, closed by `1689c0`) or its results are shown (until `756b0`), except the loading screen. The button legend is made once
  for all menus, so it loads the pictures of both looks (`13edfb`).
- `recomp_graft_base` is 0 in a build without the other game. Everything then shows the running game's display,
  as it does when the other folder is missing at run time.

### Progress of each title

Each title's songs, partners, outfits and SOCIAL go by its own rules, as if it were played alone. Both executables
contain the rules of both: which songs open which (P3D `64fb00`, P5D `653b10`), the outfits each dancer starts with, and the
events' conditions and rewards. Most of the records belong to a song, dancer or item and never meet.

- Some totals do not say which title they are about: added-up combos, perfects, ranks, the most modifiers
  used at once, a few "done once" flags and the outfits worn. `p3d_records.c` keeps a second set for the title that is
  not running, in the counters `160` to `17e` of the save, which the games' code does not use
  ([numbers](game-ids.md#progress)). It is in use while the results of that title's song are written
  (`71bc0`) and while a condition of one of its characters is checked (`128790`).
- After a song the game looks for new events of one title's characters; the other's follow.
- The CUSTOMIZE modifiers are one list, unlocked by the SOCIAL events of both.

### What stays separate

- **Executables.** Each game is still built from its own `eboot.bin` and is its own program.
- **Saves.** P3D and P5D keep their own save files, and nothing is copied between them. Outfits are stored
  for each dancer, so those of the other game's dancers have their own slots in the base game's
  save. Unlocked ones are saved like its own.
- **Without the other folder** the songs are hidden again and its dancers wear their defaults. The choices stay in the save.

### Two faults found on the way

- The virtual file system never reused mount slots, so loading stopped after 32 add-on mounts
  (`kernel/vfs/ps4_vfs.c`; `appcontent_test.py` covers it).
- Songs with the full cast ran at 35–45 fps because quads and uploads split the render passes. See
  [Render passes on Apple GPUs](../../runtime/gpu/README.md#render-passes-on-apple-gpus).

## Working on it

1. Find the P3D code: `cc3a0` answers "which game" (0 P3D, 1 P5D) and `646f80` is the song table. The
   [function guide](p3d-functions.md) lists what is known.
2. Add the hook to `runtime/boot/p3d-cusa12636-hooks.json` and write it against `ps4_game` or a table with an
   entry for each game, never with a P3D address in the code path of P5D.
3. Get the P5D addresses with `tools/dev/port_hooks.py` and read them in the P5D listing: matching
   instructions are a proposal, not proof. The menus of the two games differ, so test both.
4. Refresh the patch and index ([overlay workflow](translator-overlay.md)) and run the fixtures
   `p3d_other_game_test.py`, `p3d_title_test.py`, `p3d_title_media_test.py`, `p3d_records_test.py`, `p3d_social_test.py`, `p3d_style_test.py`, `p3d_graft_test.py`, `p3d_dev_control_test.py`, `appcontent_test.py` and `config_test.py`.
5. Look at it in both games with [`drive_game.py`](testing.md#controlling-the-game):

   ```sh
   python3 tools/dev/drive_game.py --build generated/p3d/my-build --game /path/to/CUSA12636 \
     --other-game /path/to/CUSA12380 --output local/probes/p5-song --shots 4 "play 205 perfect"
   ```

Songs worth testing: 101 and 201 (one dancer), 118 *Burn My Dread* and 218 *Yaldabaoth ~ Our Beginning* (the full
cast, the heaviest scenes), and one of each game with partners from the menu.

## What has been seen

| Check (2026-12-26, M1 Pro) | P3D as base | P5D as base |
| --- | --- | --- |
| Other game's songs start with a correct picture | 201–205, 218, 219, 222 | 118 |
| 60 fps at 1440p in the full-cast songs | 118 and 218 | 118 and 218, first 40 s |
| Played by hand | The user played a while | Not reported |
| iPhone | Starts; the other game's songs not tested | No build |

Progress of each title (2026-12-27, P3D as base, blank save): the song list starts with the four starters of each
title. Song 208 cleared through its result screen opened new events for Persona 5's characters; its combos, perfects,
rank and outfit went to the second set and Persona 3's stayed 0. After a restart SOCIAL showed them and the next save
kept them. P5D as base starts with the same songs; no song was played through there.

SOCIAL's boards (2026-12-27): changed back and forth and left from the other one, in both games with both menu
styles. In P3D an event of Persona 5's was started from there, came back to that board and saved. COLLECTION listed both
casts in both games, once `progress outfits` had revealed them.

The picture beside SOCIAL's choices was seen in both directions, and the other title's menu music file was
loaded; its sound was not compared. The combined add-ons have a fixture, but no recorded check in the game.

## Towards one game

Most of what this section once listed is done: the social scenes, rewards and records of both casts, the look of each
song and COLLECTION. What is left for one game with everything (ideas, not decisions; record the choice in
`docs/decisions/`):

| Feature | What is known | First question |
| --- | --- | --- |
| One save | P3D and P5D keep their own files | One save with both parts, or the base game's save plus a second file owned by the port? |
| Song list | The other game's songs come last, then Persona 4's | One list with a filter for P3, P4, P5 and add-ons |
| Tutorial and trophies | Not looked at | Which of them read the title directly? |
| One start | One launcher, two games to build | Start either game, or one base game only? |

Smaller things that are missing or fragile are in [open work](open-work.md).
