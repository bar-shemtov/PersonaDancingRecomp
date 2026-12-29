# Persona 4's songs

With a folder of Persona 4: Dancing All Night (P4D, CUSA12112, US, version 01.00), P3D and P5D play its songs with its dancers,
outfits and add-ons. P4D's story and progress are not part of it. The user's view is in
[Persona 4's songs](../user/settings-and-controls.md#persona-4s-songs). For the two other games see
[combining the games](combined-games.md).

Nothing of P4D is in the repository: `runtime/boot/graft-p4d-into-p3d.json` and `graft-p4d-into-p5d.json` hold addresses only.

This guide and the code name P3D's addresses. `AT` in `p3d_persona4.c` gives P5D's from `p3d_persona4_places.h`; an address that
is not there stops the game with its number. P5D's hooks are the same ones at their places there.

## Why it works

P4D is an older build of the same engine. P3D still knows title 0, "p4": song group 0 is empty, the folder
`dance/player/p4` and the `..._p4` tables are missing. P4D's files have the same formats. Its songs are numbered 1 to 42 and its
dancers 1 to 32, so they keep their numbers.

Songs 27 to 30 and 37 to 42 have a movie and no dancer; 33 to 36 are add-ons with a dancer. 31 is the tutorial and 32 a
story song; they are not listed.

## How it is put together

It is in `pkg/runtime/games/p3d/p3d_persona4*.c` of the [translator overlay](translator-overlay.md); the top of `p3d_persona4.c` says
what is in which file, and `p3d_persona4_parts.h` has what they share. The hooks are listed
under "Persona 4's songs" in the [hook index](p3d-hook-index.md); those in P4D's own functions are in
`runtime/boot/p4d-cusa12112-hooks.json`.

| Part | What it does |
| --- | --- |
| Settings | `[persona4] folder`, `dlcFolder`, `japaneseFolder` (`PS4_PERSONA4_DIR`, `PS4_PERSONA4_DLC_DIR`, `PS4_PERSONA4_JAPANESE_DIR`) |
| Build | `--persona4 FOLDER` for `full_boot_build.py`, `ios_build.py` and `linux_build.py`, or the launchers. Without it the runtime leaves the songs out and says so in the log |
| Archives | Its two archives and the song add-ons are bound below the game's own. The game allows 16 open archives; `p3d_hook_file_limits` raises that, or pictures fail to load without an error |
| Tables | Songs, outfits and stages are read from the user's `eboot.bin` and archives at the start |
| Song display | Notes, score, gauge, FEVER, the name and the logo are P4D's own code (`danceUiMain.c`), copied by `pkg/graft`. The scene calls it as it calls P3D's. `p3d_display_*` translate what differs |
| Opening | P4D's logo and its wipes, chosen by its own random rule, with their sounds |
| Voices | The audience, the partner and the others on the stage talk by P4D's code, with P4D's voices. In the menus dancers answer when their song, they as a partner or a costume is chosen: `p3d_menu_voice` and `p3d_outfit_voice` pick the lines as P4D does |
| Ending | The persona at the end of a song, with its music |
| Menus | Songs, titles, outfits, partners, results and replays in P3D's menus. `menu_place` says where a dancer stands beside them |
| Pictures of movies | P4D's are a small television off the middle. `p3d_movie_badge.c` makes round ones like P3D's when the file is read, or a framed square in Persona 5's menus, which show no transparency. The background before the song is P4D's Midnight Stage, moved from the middle of its file to the corner |
| Before a song | The "Let's dance" screen shows P4D's picture of the song's stage (`kGrounds`, from `bg/`); `p3d_hook_ground_number` gives the game the song as its number. `p3d_hook_ground_size` keeps the game from drawing it twice as large, as it does its own small ones. P4D has no poses for the dancers there, so each has three of ours in `p3d_pose_data.c`: where the hands, feet, chest and head are. `p3d_pose.c` works out the turns of the bones and writes them over the dancer's step when the game reads it, with the face at rest. Hair and clothes hang as the outfit's model (`.GMD`) has them and sway a little. The scarves on the forearms of Rise's Arabian Armor are the exception: they are turned to hang down, whichever way the arm points (`scarf`). Each time a motion starts again the game fades the outfit's own motion in from the dancer's step, which would make such clothes fly up; `p3d_hook_motion_again` leaves that out for Persona 4's dancers. Margaret follows her own three poses instead, which both games' `data.cpk` have for the add-ons with her (`dance/player/p3/pose/pcp116_*.GAP`). The next visit shows the next pose (`P4_POSE=N` keeps one). `p3d_hook_line_place` and `p3d_hook_line_height` stand the dancers where their own size needs them |
| Movies on the stage | In parts of songs 1 to 24 and 26 a movie covers the stage behind the dancer: `movie/dm016/dm016_01.usm`, asked for by kind 6 of the stage's events. P3D's program can still play them. `p3d_hook_scene_movie` gives it P4D's number for the name; a file that is not found is left out without a word |
| Song names | The names in the menus are pictures. P4D's own are in another typeface, sit further right and are cut off in the list, so `p3d_song_names.c` sets them in the lettering of P3's and P5's titles: it cuts letters out of the title sheets in `mainmenu/init_p3.bin` and `init_p5.bin` while the game reads those packs, and makes a sheet of names, two lines each like the others. (The loose `mainmenu/music_title_p3d.spr6` and `_p5d.spr6` have the Japanese games' titles in other typefaces; no menu shows them. The names' sheets only take their place as files.) The menus' look decides which sheet is shown. `tools/dev/title_letters.py` measured where the letters are and how pairs are spaced (`p3d_song_letters.h`). The two Japanese names are in English as on P4D's western disc |
| Faces | P4D has no round faces for the settings of a song. `p3d_face_badge.c` draws them at the start from the portraits on the user's disc, in the ink and white of P3D's. The sheet replaces `mainmenu/commonP3.spr6` as it is read: the game never loads that file itself. A file it does load must not be used, as both requests would get the faces |
| Accessories | Glasses, masks, headphones, contact lenses and wigs come after P3D's own items in its lists, with P4D's names, help texts and rules for what goes together. `p3d_accessory_places.c` turns P4D's files of where a dancer wears them into the lists P3D reads |
| Save | `persona4.bin` next to the game's own save: records, crowns, outfits, accessories, favorites and replays. The game's save has no room for them. A favorite is found by the place in the cast, 4 bytes each: `p3d_cast_place` gives a place that is in a block of the port |
| COLLECTION | CHARACTER has the fourteen dancers with their outfits, poses and voices, and SCORE the songs. The voices are the lists of P4D's viewer; the add-ons' dancers have none there and get Yu's lines that they do say. The poses are the menu's step, up to two of the dances in P4D's viewer and the pose for the persona (P3D's viewer has room for that many) |

Differences between the two programs that have caused faults:

- **Two song numbers.** P4D's song record has two: the first for motions, notes, events and stage, the second for the music and the
  title. They are the same up to 31; then song 32 has music 42 and the ones after it have the number before (34 "Break Out Of..."
  has `mns034` and `music033`). The port uses the first one everywhere and `music_of` for the other. With one number for both,
  the add-ons' songs had the next one's music and title, and the song list played the next one's excerpt (`p3d_hook_excerpt`; it is
  number 78000 and the second number in all three games). The stage tables hold the second one too; it is replaced when they are read.
- **Voices.** P4D's are in three files that go on from 22000 and 24000, by who speaks. P3D's results only know the first.
- **The glow of the stages.** The files `dance/env/*.ENV` still hold the values of P4D's version for the Vita. Its PS4 program knows
  three sets of them (`0x5ca04`, by the numbers it calls middleGray, bloomScale and adaptedLum) and puts softer ones in their place.
  P3D uses what the file says: the glow was twice as strong and faces were white. `p3d_hook_stage_light` does what P4D does.
  During the notes the picture is darker than P4D's: that is P3D's setting "BG brightness".
- **The curtain of a failed song.** P3D's program (`0x7b630`) lets picture `0x6c` of the song display's sheet fall. In P4D's sheet
  that number is a purple ring; its own program (`0x7ba40`) takes `0x8c`, and so does `p3d_hook_fail_curtain`.
- **Settings of a song.** Modifiers from `0x8000` on are one bit higher in P4D (`persona4_modifiers`). Nine of P3D's do not exist
  there. `apply_modifiers` does `combofail`, `autogauge` and the full gauge at the start of `maxgauge` after each frame. Hooks in
  P4D's copied functions do `smallboost`, `noimmunity`, the rest of `maxgauge`, `autoscratch`, `scratchmiss`, `speedchange` and
  `waver`; they are in `runtime/boot/p4d-cusa12112-hooks.json` and named in `graft-p4d-into-p3d.json`, or the copy leaves them out
  without a word.
- **The gauge** goes from -1, where a song ends, over 0, where it starts, to 1; 0.5 clears EASY and NORMAL, 0.8 HARD and ALL
  NIGHT. A note's part is a number for the judgement (PERFECT 2, GREAT 1, GOOD 0.1) divided by the song's notes, so a full combo of
  GREATs reaches 1 in any song. The tables of the two games are the same but for two rules. P3D adds 3% for every 20 notes in a
  row on HARD and ALL NIGHT too, P4D only on EASY and NORMAL. And P4D's FEVER brings the partner only when the gauge would clear
  the song (`0x121af7`), P3D's always (`0x18dc5f`).
- **`smallboost`** leaves 30% of each gain. A song of few notes cannot be cleared then: 254 PERFECT and 64 GREAT of 318 on ALL
  NIGHT make about 0.70 even with P3D's 3% (NOT CLEARED with a full combo, seen on a phone 2026-12-28). So with it
  `p4d_hook_gauge_gain` gives each PERFECT and GREAT at least 1.02 times its part of what clears the song. This is more than P3D
  gives. A miss still costs 20% on ALL NIGHT.
- **The camera of a summoning.** The cameras of a song have four places: the song's, a partner's, a second partner's, which P4D does
  not have, and one that only song 230 needs. The summoning's is in the last. In the third, a second partner's took its place: the
  summoning was seen from anywhere and lasted as long as that partner's dance. `P4_PARTNER=3,6` starts a song with two partners.
- **Partners at FEVER.** The game notes that a partner was seen in a song and stops (`datGame.c:318`) if the song is not one of its
  own. `p3d_song_record` gives those callers no record.
- **Costume of others on the stage.** They get costume 23. In song 25 Teddie is a person, dancer 32, who has no models for costume 0:
  the song crashed at its start.
- **Replays.** P3D's unpacked replay starts with a flags word and has one entry for two frames. P4D's has neither.
  `p3d_display_give_results` converts it. Before that a replay showed input that nobody had given.
- **Input.** P4D's display reads the pad itself. The hooks of P3D's note input (`0x194424`, `0x1944cd`, `0x1945dc`) do not run in
  its songs, so `p3d_persona4_flag` and `p3d_display_time` call them. Frame rates above 60, scratches with a finger and
  "a click is not a button now" depend on this.
- **Characters.** P3D's tables have no rows for dancers 1 to 32. Functions that index them get P4D's answer or a neutral one.
- **Stage records.** P3D's have the number of the picture before the song at `+0x38`, P4D's something the stage itself needs.
  Writing the song's number there left songs 14, 16 and 23, and maybe more, black while they loaded: no stage was ever asked for.
  Only the reader of the picture gets the number now. After a change to the tables start every song once.
- **Executable.** One dump tool names the section table in the header of `eboot.bin`, another does not. Both builders ignore it.
- **The list of sound players.** The game removes the first of its players without telling the next one (`0x211ad0`). Alone it never
  matters: all go together. Persona 4's stay when CONFIG changes the voices' language, and the next song list crashed.
  `p3d_hook_first_player` clears the pointer.
- **Costume numbers.** P3D takes the costumes of everyone but its own dancers for P5D's (`0xd09a0`). Costume 27 is an add-on there,
  and the model waited for that add-on for ever. `p3d_costume_addon` answers "none" for P4D's dancers.
- **Costume records.** P3D's disc still has a list of costumes for dancers 1 to 32 (`dressFormat000.bin`), but of an older form: the
  height of the shoes is a whole number in the byte where P3D has the parts of the model to hide, as bits. It hid the skin of the
  face in many outfits of Rise and Kanami and gave everybody the height 0. `p3d_costume_record` clears it and takes the height from
  P4D's `costume_info_table.arc`.

## Known limits

- P4D has no hair to choose; that line stays gray.
- Yukiko's wigs change one of the two textures of her hair with costumes 0 and 28.
- Song 30's add-on was not in the dump this was made with.

What was not tested or is not right yet is in [open work](open-work.md#persona-4s-songs).

## Testing

Use an unlocked save and [`play`](testing.md#controlling-the-game) with P4D's number: `play 16 perfect`. Song 16 is the shortest.
`P4_END=20` ends every song after 20 seconds; a persona shows up only at a real end. `P4_WIPE=N` picks the opening.
P4D itself is best looked at in its Free Dance mode.
