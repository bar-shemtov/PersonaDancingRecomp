# Continuation: P3D macOS boot on the shadPS4 GPU backend

> **Historical handoff (2026-10-11).** The stops and the "iOS stays deferred" gate described here were passed long ago (the game
> is playable on macOS and on iOS; see `README.md`, decision 0005 and local PRs 0006 to 0018). Kept as evidence only.

Handoff for the next agent. Self-notes, not an independent review. Facts come
from commit messages and local agent notes (not distributed).

## Objective

Run the full PS4 Persona 3 Dancing executable on macOS ARM64 with the game's own
output in the window. iOS stays deferred (`docs/decisions/0002-full-macos-before-ios.md`).
Track boot, title, gameplay, and semantic correctness as separate results.

## Branch and state

- Branch `feat/ios-port` (pointer and touch outside gameplay): the button legend the game draws at the bottom
  right acts as buttons (hooks in `mainmenu/keyHelp/keyHelp.c`: `0x13fb80`, `0x13fb54`), the SORT menu and notice
  windows have hooks, and a fallback in the pad hook presses Cross / Circle for clicks on screens no hook owns
  (skips the logos and the opening movie: with a click at 15 s the title is reached at ~20 s instead of ~115 s);
  the fallback is off while note input is judged (`0x194424`). Details: `runtime/gpu/README.md`; evidence:
  local agent notes (not distributed).
- Branch `feat/p3d-game-mouse`: cursor-aware mouse in the game's own menus (`[input] mouse`, default on):
  instruction hooks in the shared list widget, the pad layer and the music select menus
  (`runtime/boot/p3d-cusa12636-hooks.json`, runtime `modules/libScePad/ps4_p3d_menu_mouse.{h,c}`,
  `core/ps4_game_mouse.{h,c}`). Details: `runtime/gpu/README.md`; progress and evidence:
  local agent notes (not distributed). Development input `PS4_MOUSE_SCRIPT`; test
  `tools/boot_tests/game_mouse_test.py`. The shared test save has the first-boot network question answered
  (pristine copy kept as `SYSTEM.DAT.orig`), so probes reach the title (~116 s) without input.
- Branch `feat/p3d-config-menu-3`: render resolution `[display] renderHeight` (540..2160, 16:9), independent of
  Neo mode, through a translator instruction hook (`runtime/boot/p3d-cusa12636-hooks.json`, `-hooks`); applied by a
  menu-driven restart (a live change is not possible, see `runtime/gpu/README.md`). Progress:
  local agent notes (not distributed).
- Branch `feat/p3d-config-menu-2` (from `checkpoint-095`, after local PR 0010): phase 2 controller
  picker and remapping (`[input]`, `[input.keyboard]`, `[input.pad]` in config.toml; Controls page
  press-to-bind). Progress: local agent notes (not distributed); details in `runtime/gpu/README.md`.
- Previous branch: `feat/p3d-config-menu` from `checkpoint-090` (local PR 0009 merged: shadps4 is the
  default build, `tools/run_p3d.py` launcher, `PS4_PERF_OVERLAY=1`). Phase 1 of
  `docs/features-roadmap.md`: config.toml + ImGui in-game menu (overlay/HUD toggles, 30/60 cap,
  Neo toggle at next launch). Progress: local agent notes (not distributed). Phase 1 works in
  probes `local/p3d/boot/config-menu-{1..5}` (pad-scripted; window shots in `config-menu-shots-*`):
  menu opens/closes with L3+R3, overlay/HUD/cap 30-60/Neo toggles apply and save, cap 30 gives 30-31
  flips/s, `isPS4Pro=true` at launch reports `sceKernelIsNeoMode -> 1` (62 s, no FATAL), malformed
  file kept. F1/Esc/mouse are wired but were not exercised automatically (no Accessibility access
  for synthetic key events). Details: `runtime/gpu/README.md` (Settings menu and config file). The remote is
  `origin` (GitHub); push main and task branches after merges (no force pushes).

- `main` includes local PR 0006 (`checkpoint-070`): the full P3D boot to playable on macOS
  (shadPS4 GPU backend, translator fixes, ATRAC9 audio, save data).
- `main` also includes local PR 0007 (`checkpoint-080`): audio and 60 Hz frame-pacing fixes, Metal HUD.
  User playtest after it: gameplay and main menu 60 fps, song selection ~45 fps, settings ~25 fps.
- `main` also includes local PR 0008: triangle fans and restart-off 16-bit strips rewritten to u32
  lists on KosmicKrisp; settings, costume/partner and pause screens 60 fps with the HUD on (were
  25 / 44-48 / 25). Spare items: RectList compute tessellation, barrier-split rendering, shadPS4
  pipeline cache off, gameplay result-transition dips (`docs/reviews/0008-p3d-menu-perf.md`).
  Settings navigation script: `cross@135000+100,cross@139000+100,down@144000+150,down@146000+150,down@148000+150,down@150000+150,cross@153000+150`.
  The main menu can appear as late as ~155 s (run `user-check-1-settings` missed it); the later
  `down@165000..171000` (2 s apart) `,cross@174000+150` variant reached settings in two runs.
- Branch `fix/p3d-user-build` (after PR 0008): the user's report "HUD gone, settings still slow"
  came from running the stale `generated/p3d/ajm-1` build (project `checkpoint-067`, before PRs 0007 and
  0008; no HUD code, old pacing, no fan rewrite). Changes: `full_boot_build.py` defaults to
  `--gpu-backend shadps4 --opt 2`; `tools/run_p3d.py` runs the newest shadps4 build and prints which
  one; `PS4_PERF_OVERLAY=1` draws a small fps/frame-time panel. A fresh main build is
  byte-identical to `menu-fix-1` and shows Apple's Metal HUD on the shadPS4/KosmicKrisp path
  (window screenshot: FPS 60.00, GPU ~12.5 ms on the main menu).
- Earlier branch (merged): `fix/p3d-audio-perf` from `checkpoint-070`, for the user's playtest issues.
  Done on it: Metal HUD on by default (`checkpoint-072`, opt-out `PS4_METAL_HUD=0`); AudioOut paced by
  the CoreAudio device (`checkpoint-073`); drift-free 60 Hz vblank/flip clock (`checkpoint-074`, `checkpoint-075`):
  ~59.8 flips/s instead of ~45.5, movie audio 99.9% instead of 77% (the movie crackle). Title
  audio continuous in tests; the user's "stops after 2 s" did not reproduce without input.
  Open: ~0.1% residual movie dropouts; 3 host underruns per 200 s after 26-44 ms guest
  audio-thread stalls.
- Menu performance (evidence: local agent notes (not distributed), build menu-prof-1 at
  `checkpoint-076`): settings screen 59.4-60 fps with `PS4_METAL_HUD=0` vs 43.6-46.7 fps with the HUD
  on (same timeline); costume/partner screen 44-47 fps with the HUD; in-song pause/Dance
  settings 25 fps with the HUD (not measured without). Guest code is 15-18% of busy samples;
  the shadPS4 GPU command thread is ~50-60% busy, mostly KosmicKrisp draw submission and a new
  Metal render encoder per draw (`kk_flush_gfx_state` -> `cs_start_render`), and the HUD adds
  per-encoder FramePacing work. The earlier user report predates the 60 Hz pacing fix. Next:
  reduce render-encoder restarts (shadPS4 render-pass/dynamic-state usage or KosmicKrisp), profile
  the pause screen without the HUD, silence per-frame log lines (`sceNpCheckCallback`,
  `[videoout] presented frame`, ~58 lines/s each). The shadPS4 backend's pipeline cache is
  disabled by default (`runtime/gpu/shim/core/emulator_settings.h`).
- Agent hand-off notes (ignored, kept current while agents run): local agent notes (not distributed)
  (`audio.md`, `metal-hud.md`, earlier `callback.md`, `stall.md`, `gpu-integration.md`).
- The runtime source of truth is the ignored `local/ps4recomp-full`; `runtime/boot/p3d-boot.patch`
  is regenerated with `tools/refresh_boot_overlay.py` (`--only <path>` while other work is
  unfinished, `--check` to verify) and the shadPS4 diff with `tools/build_ps4gpu.py refresh-patch`
  / `check-patch`.

## Observed status

shadPS4 backend (`--gpu-backend shadps4`, `-O2`):

- ATLUS 5.7 s, P-STUDIO 8 s, CRIWARE 11 s, opening movie from 12 s.
- Title logo about 133 s; PRESS ANY BUTTON about 137-154 s; then the attract loop.
- About 45 flips/s after the title.
- Current stop: CPU jump-table gap at `0xd24be` after the title. Being fixed.

Not done or not verified:

- Gameplay: not reached. Audio: not verified.
- Movie picture: luma noise traced to the recompiled CRI MPEG decoder (`checkpoint-054`).
  `checkpoint-055` and `checkpoint-057` fixed SIMD forms it uses. No commit records a clean movie.
- The `metal-compute` build (no longer the default) still boots (135 flips in 60 s, no FATAL). Its
  steady flip was 466 ms at `-O0` (`checkpoint-054`).

## Decisions

- 0003 `docs/decisions/0003-gcn-compute-renderer.md`: Metal compute. Selectable fallback since
  2026-10-12 (`--gpu-backend metal-compute`).
- 0004 `docs/decisions/0004-shadps4-gpu-spike.md` (accepted 2026-10-11): shadPS4's
  video core behind `runtime/gpu/`. Phases A and B committed.

## Build and run the shadPS4 backend

```sh
python3 tools/build_ps4gpu.py build      # once; --kosmickrisp-from DIR reuses a verified ICD
python3 tools/full_boot_build.py --output generated/p3d/gpu-shadps4-N --jobs 6
                                         # fresh output directory per build; defaults:
                                         # --gpu-backend shadps4 --opt 2
```

To play (user path), run the newest shadps4 build in the foreground:

```sh
python3 tools/run_p3d.py                     # newest generated/p3d/* shadps4 build
python3 tools/run_p3d.py --list              # builds, newest first
python3 tools/run_p3d.py --build generated/p3d/gpu-shadps4-N
PS4_METAL_HUD=0 PS4_PERF_OVERLAY=1 python3 tools/run_p3d.py   # own overlay instead of Apple's HUD
```

It prints the binary, SHA-256, build revision, backend and HUD support, warns when later
commits changed `runtime/` or the build tools, sets `PS4_APP_DIR`
(`local/p3d/intake-1/extracted/CUSA12636` unless given), runs from the build directory, passes
the environment through and holds the same one-instance lock as `boot_probe.py`.

Details: `runtime/gpu/README.md`. Launch only through `tools/boot_probe.py`, which holds
the one-instance lock:

```sh
PS4_GCN_PIPELINE_CACHE_DIR=$PWD/local/p3d/boot/pipecache-N \
PS4_SCANOUT_DUMP_DIR=$PWD/local/p3d/boot/frames-N PS4_SCANOUT_DUMP_EVERY=5 \
PS4_PAD_SCRIPT="cross@<start_ms>+<duration_ms>" \
python3 tools/boot_probe.py --binary generated/p3d/gpu-shadps4-N/ps4_app \
  --app-dir local/p3d/intake-1/extracted/CUSA12636 \
  --output local/p3d/boot/attempt-N --timeout 240
```

`PS4_PAD_SCRIPT` takes comma-separated `button@start_ms+duration_ms` steps (cross, circle,
square, triangle, options, up, down, left, right, l1, r1, l2, r2, l3, r3, touchpad); a malformed
script exits 2. These logical buttons bypass the controller remapping. `key.<Name>` and
`pad.<Name>` steps (e.g. `pad.B`, `key.Space`) are raw host inputs that go through the bindings in
config.toml like a real key or controller. Start after the title (about 137-154 s). A timeout is not
success.

## Development tools

- Replay, `metal-compute`: capture with `PS4_GPU_REPLAY_CAPTURE` and `PS4_GPU_REPLAY_FLIPS`
  during a probe; replay with `tools/boot_tests/gpu_replay.py <capture> [--png-dir DIR]`.
- Replay, shadPS4 path: `python3 tools/with_game_lock.py -- build/ps4gpu/cmake/gpu_replay
  <replay-dir> <first> <last> <out-prefix>`.
- Seam test: `tools/with_game_lock.py -- build/ps4gpu/cmake/ps4gpu_seam_test` (29 checks).
- Frame dumps: `PS4_SCANOUT_DUMP_DIR` (first three frames, then every
  `PS4_SCANOUT_DUMP_EVERY`, default 30).
- SIMD/x87 oracle (development only, Rosetta 2): `tools/oracle/simd_diff/README.md`.
- Suites: `tools/boot_tests/*_test.py` (graphics, gcn_*, videoout_present, tiling, videodec, gpu_replay).

## Next steps

1. Fix the `0xd24be` jump-table gap; run past the title with the pad script; record the next stop.
2. Replay `local/p3d/replay/movie-410` on the shadPS4 path; confirm luma against a reference.
3. Capture and replay more frames (menus, movie, 3D scenes); only `dialog-86c` is replayed so far.
4. Define the first gameplay milestone and its acceptance check.
5. Done 2026-10-12: `shadps4` is the default backend (decision 0004 update).

## Do not

- Modify `references/` checkouts. New downloads go in `references/SOURCES-added.md` (a local note; now THIRD_PARTY_NOTICES.md section 6).
- Copy code from GPCS4 or OpenOrbis (GPL-3.0) or fpPS4 (LGPL). Read only. The vendored
  `libps4gpu` is GPL-2.0-or-later.
- Stage game bytes, `local/`, or `generated/`.
- Launch the game outside `tools/boot_probe.py` or `tools/with_game_lock.py`.
- Treat a coverage triangle, a zero return, a timeout, or a live process as a rendered game.
