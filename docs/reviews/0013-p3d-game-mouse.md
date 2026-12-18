# Local PR 0013 — Cursor-aware mouse in the game's menus, save folder, window mode

- Branch: `feat/p3d-game-mouse`
- Reviewer: self-review by the coordinating agent (Claude); produced by delegated subagents.
  Not an independent review. User playtest on 2026-10-13.
- Date: 2026-10-13

## Scope and acceptance

Mouse support in the original P3D menus that knows where the cursor is (the user rejected a
plain mouse-to-button mapping), a save-folder setting, fullscreen and window-size settings,
and a record of the pending feature list.

## Changes

- Mouse: 22 more executable-profile hooks (`runtime/boot/p3d-cusa12636-hooks.json`, 23 in
  total) in the shared list widget (`0x2005f3`), the pad update (`0x1f17e6`), the music-select
  state machine and the prompt, title, message and result code. Hover selects, click confirms,
  right click goes back, the wheel scrolls, all through the game's own state; unexpected guest
  state logs `[mouse] ERROR` and leaves the menu to the pad. `[input] mouse` (default on),
  dev-only `PS4_MOUSE_SCRIPT`. The game's own pointing-device path is disabled by its main init
  and unused by its menus.
- `[saves] folder` with `PS4_SAVEDATA_DIR` override, System page field; an unusable folder
  fails the mount with a warning.
- `[display] fullscreen` and `windowHeight`, live from the Display page.
- Pad: a key tap between two pad reads is no longer lost.
- Tooling: probes use a copy of a shared test save and the staged DLC; `haiku-worker` agent
  definition; roadmap status section.

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| `game_mouse_test.py`, `config_test.py`, `pad_mapping_test.py`, `pad_script_test.py`, `appcontent_test.py`, `savedata_test.py` (coordinator) | 105/105, 131/131, 37/37, pass, pass, pass | synthetic |
| `refresh_boot_overlay.py --check`, `build_ps4gpu.py check-patch` (coordinator) | reproduce | — |
| Game runs `mouse-int-4`, `mouse-s1..s4`, `mouse-yn1` (agent; real mouse and `PS4_MOUSE_SCRIPT`) | title, main menu, song list, costume menus, settings, after-song window, result verified; CUSTOM, config and Yes/No by script on a dev build | pause mid-song, character list, message-window click not exercised |
| Window runs `window-d1..d3` (agent) | 960x540 and 1600x900 content measured; fullscreen drawable display-sized | no clean fullscreen window reading |
| Build `generated/p3d/mouse-5` from `checkpoint-112`, user playtest | mouse, fullscreen and window size work in a short test | user: needs more testing later |

## Review findings

Open: menus without mouse support (SOCIAL, COLLECTION, TUTORIAL, save/load dialogs, difficulty
arrows and Sort, long character lists); no mouse toggle in the settings menu; item rectangles
were measured from frames; the save-folder field and the Yes/No, CUSTOM and config mouse paths
need a real-input check; pending features are listed in `docs/features-roadmap.md`.

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
