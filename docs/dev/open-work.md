# Open work and technical debt

The one list of what is wrong, missing or fragile and not finished. Reviewed 2026-12-27.

- Add an entry when you leave something undone, with what was seen and where to start. Remove it with the change that
  settles it.
- What a user meets is also in [the known limits](../user/settings-and-controls.md#known-limits).
- What to do next is the user's choice; the [handoff](agent-handoff.md#recommended-work-in-order) proposes an order for the rest.

## Wanted next

| What | What is known |
| --- | --- |
| Persona 4's songs in P5D | Only P3D has them. See [below](#persona-4-in-p5d) |
| Touch in long partner lists | See [below](#touch-in-persona-5s-menus) |

### Persona 4 in P5D

- `p3d_persona4.c` has its hooks' addresses and about 200 guest addresses of P3D as numbers. They need a table for each
  game, as `kGames` in `p3d_other_game.c`.
- The 130 or so hooks need their P5D addresses: `tools/dev/port_hooks.py` proposes them, each one has to be read.
- It needs `runtime/boot/graft-p4d-into-p5d.json` from `tools/dev/graft_profile.py`. The builders and the launcher offer the
  folder as soon as that file exists, except `takesPersona4` in `LauncherApp.swift`, which names Persona 3.

### Touch in Persona 5's menus

`ps4_p3d_menu_mouse.c` has the places of Persona 3's menus in `g_list_sites`; `p5d_list_layout` replaces those that were
measured in Persona 5's.

All lists were measured there and tapped once with P3D as the base game. What is left:

- The window with the partners hangs at the partner's box. It was measured with 6 entries for the second and third box on the screen.
  With more than 8 entries a tap chooses nothing, in both looks; a drag works.
- With P5D as the base game SOCIAL was tapped. The outfit lists (`0x105c4d`, `0x105ad4`) are entered in `ps4_game.c` from the
  identical code around the calls; nobody has tapped them, as the test save has no unlocked dancer.
- The places are changed once, before a list's first use (`p5d_placed`), and never back. SOCIAL, the one screen that changes its
  look while the game runs (Square), has lists of its own for each look.
- `PS4_MOUSE_DEBUG=1` logs each list with its caller, `touch <x> <y>` ([dev control](testing.md)) taps. Extend
  `tests/runtime/game_mouse_test.py` with each new place.

## Persona 4's songs in P3D

- **Not tested:** two dancers with accessories at once; RANDOM and its ban for accessories; the preview of accessories on Kanji,
  Naoto, Kanami, Margaret and Adachi; accessories in a song on an iPhone.
- The menu voices were checked by their numbers and with Rise, Yosuke, Yu and Margaret. Not tested: the add-ons' dancers, Japanese,
  and the outfit lists of CUSTOMIZE and COLLECTION. In COLLECTION's own list of voices Rise's and Hatsune Miku's were played. A voice is left out when its files are still loading.
- The height of the shoes was compared by eye with one outfit of Rise; P4D's code for it was not read.
- COLLECTION offers no more than two of each dancer's dances as poses. Not tested: VR Mode with
  Persona 4's dancers, and SCORE's HARD, ALL NIGHT and online ranking of its songs.
- The "Let's dance" screen shows Persona 3's mall (`bg_101`) behind Persona 4's dancers. P4D has pictures of its stages, but this
  screen wants 1024 x 1024 points for songs with dancers and P4D's are 2048 x 2048 in BC7. For songs with a movie one is used.
- Teddie's face has 7 shapes for the mouth and P3D's poses ask for up to 15. `p3d_hook_face_shape` leaves the others out, so
  the mouth can stay shut in the menus.
- Yukiko's wigs change one of the two textures of her hair with costumes 0 and 28.
- The hit sounds that P4D takes from its common sounds were not compared with the original by ear.
- Every modifier works in its songs. The nine that Persona 4 does not have were made from P3D's code; their strength was not
  compared with a song of Persona 3 by numbers. In COMBO FAIL a scratch that is missed counts only with SCRATCH MISS.
- Every song was started once and song 25 was played almost to its end. Most of the others were not played to their end.
- Song 30's add-on (`ADDCONTDLCD0000E`) was not in the dump, so that song was never played.
- `p3d_persona4.c` does everything from tables to save files in more than 2,700 lines. Split it by the parts in
  [its guide](persona4.md#how-it-is-put-together) before P5D gets the songs.
- `P4_END`, `P4_WIPE` and `P4_PARTNER` are switches for tests that are read in every build.

## Menus and progress of both games

- The title screen always looks like the running game.
- Another menu style needs a restart of the game.
- Pictures beside SOCIAL's choices are drawn by the running game's window in a build without the other game's code.
- The saves of P3D and P5D are separate. An outfit or record won in one is not in the other.
- P5D as the base has been tested less than P3D: no song of Persona 3 was played to its results there, and there are no recorded
  runs on a phone.
- The combined add-ons have a fixture and no recorded check in the game.
- More on this in [Towards one game](combined-games.md#towards-one-game).

## Performance and stability

- **GPU resets on the iPhone Duo.** Five timeouts on iOS 27.3 have no known cause ([the record](../decisions/0009-iphone-gpu-lockup.md)).
- Frame rate dips after a save and at the end of a song ([the numbers](../user/settings-and-controls.md#known-limits)).
- The [pipeline cache](pipeline-cache.md) holds what was seen in earlier runs. A song's first run can still
  stutter where a new effect appears.
- The pinned LibAtrac9 reads outside its memory for damaged input
  ([first item of the handoff](agent-handoff.md#recommended-work-in-order)).
- A controller that disconnects during a song does not pause the game on iPhone and iPad.

## Build, tests and release

- **Nothing in CI runs a game.** There are no game files on its machines, so every claim about a menu or song comes from a local run
  that somebody described in a pull request.
- **The macOS package is built after the merge only.** The nightly failed three times in a row on 2026-12-27 before anyone looked.
  Look at the Release run after each merge that touches the launcher, the builder or the overlay. The run also fails when GitHub has no
  machine for it; start it again then.
- The builder exists twice: in Python (`tools/`) for developers and in Go (`tools/recomp_builder/`) for the launcher.
  `recomp_builder_test.py` compares parts of them. A difference in how the executable is prepared
  made the launcher refuse correct dumps.
- The overlay is one patch of 50,000 lines. Branches that both change it cannot be merged by hand:
  merge one, apply the other's change to the checkout and write the patch again.
- The launcher is not notarized, so macOS asks before the first start.
- `set-folders` of the builder accepts an add-on folder that does not exist.
- An app on a phone runs until its provisioning profile expires. The port does not warn before that.
