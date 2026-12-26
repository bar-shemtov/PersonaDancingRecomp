# Combining P3D and P5D

Each game can use the other's disc: its songs, dancers, stages, movies, outfits and add-ons. The aim is one
game with the features of both. This guide says how the current state works, how to change and
test it, and what is still missing. The user's view is in
[Songs of the other game](../user/settings-and-controls.md#songs-of-the-other-game).

## Why it works

P3D (CUSA12636) and P5D (CUSA12380) are two builds of one program with one numbering for their content:

- Songs are `100 × title + n`: 1xx are P3's and 2xx P5's. Characters follow the same rule. Both executables have
  the song, item and stage tables of both titles. [Game IDs and tables](game-ids.md) lists them.
- A file that is only on one disc is named by such a number, so the two discs do not clash.
- Both games already ship some content of the other, as add-ons. The code to play it was there.

So no assets are converted and no code of the other executable runs. The game that was started (the base)
reads two more archives, and hooks correct the places that assume the other title's content is
missing or an add-on.

## What was added

| Part | Where | What it does |
| --- | --- | --- |
| Settings | `core/ps4_config.c`, `[otherGame] folder` and `dlcFolder` (`PS4_OTHER_GAME_DIR`, `PS4_OTHER_ADDCONT_DIR`) | The two folders; empty means off |
| Archives | `games/p3d/p3d_other_game.c`, `p3d_mount_base_archives` | Checks the title ID in `param.sfo`, mounts the folder at `/other0` and binds its `ps4.cpk` and `data.cpk` with a lower priority. A path that both discs have comes from the base game |
| Songs | `enable_songs`, `p3d_song_available`, `p3d_song_addon` | Lists the 25 songs of the other disc after the game's own, unlocked |
| Titles and captions | `p3d_hook_init_resources`, `p3d_song_title_part`, `p3d_sprite_record`, `p3d_hook_telop_*` | Song titles are pictures: loads the other game's sheet next to the own one |
| Outfits | `p3d_item_owned`, `p3d_hook_outfits_*`, `p3d_saved_costume`, `p3d_saved_hair` | Gives the other game's dancers all costumes, hair and accessories |
| Add-ons | `add_addon_slots`, `modules/libSceAppContent` | Fills the other title's empty add-on slots and scans the second add-on folder. A number the base game has is skipped |
| Folder choice | macOS and Linux launchers (Extras), `ps4_ios_setup.m` | The user picks the folders; the same game twice is refused |

The paths are below `pkg/runtime/` of the [translator overlay](translator-overlay.md). One source serves both games: `kGames`
in `p3d_other_game.c` has one entry per base game with its addresses, and the profiles in `runtime/boot/`
place the hooks. The guest side of each hook is in the
[function guide](p3d-functions.md#songs-of-the-other-game).

### What stays separate

- **Executables.** Each game is still built from its own `eboot.bin` and is its own program.
- **Saves.** P3D and P5D keep their own save files, and nothing is copied between them. Outfits are stored
  for each dancer, so those of the other game's dancers have their own slots in the base game's
  save. Ownership is only answered while the game runs, never saved.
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
   `p3d_other_game_test.py`, `p3d_dev_control_test.py`, `appcontent_test.py` and `config_test.py`.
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

No song of the other game has been checked through to its result screen by the agent that wrote this. Outfits
and the combined add-ons have fixtures, but no recorded check in the game.

## Towards one game

Missing for one game with everything (ideas, not decisions; record the choice in `docs/decisions/`):

| Feature | What is known | First question |
| --- | --- | --- |
| Social scenes of both casts | The scripts and rooms are on each game's disc. `cc3a0` selects menus, saves and social content at 969 call sites | Can `cc3a0` answer for the other game during one scene, and which of the 969 sites must not change? |
| Rewards, unlocks and records | Kept in each save; the other game's songs are simply unlocked | One save with both parts, or the base game's save plus a second file owned by the port? |
| Song list | The other game's songs come last | One list with a filter for P3, P5 and add-ons |
| Look of the menus | Each base game has its own menus, wipes and sounds; P5D's port pages still look like P3D's | Follow the base game, or let the user choose? |
| Collection, tutorial and trophies | Not looked at | Which of them read the title directly? |
| One start | One launcher, two games to build | Start either game, or one base game only? |
| P4D | Not started. Another program and platform generation | Is its content in formats this engine reads? |

A sensible first step is a list of the `cc3a0` call sites by purpose, and then one social scene of the other
game in P3D as a test of the idea.
