# Local PR 0007 — Fix P3D audio crackle and frame pacing; profile menus

- Branch: `fix/p3d-audio-perf`
- Reviewer: self-review by the coordinating agent (Claude); changes produced by delegated
  subagents and checked by the coordinator. Not an independent review.
- Date: 2026-10-12

## Scope and acceptance

The user's first playtest of the playable build: audio crackle from the opening movie on and a
reported dropout at the title, slow menus, and a request for the Metal HUD. Acceptance: root
causes measured, fixes with tests, game runs confirming the effect, and the user's playtest.

## Changes

- Metal HUD on by default (`PS4_METAL_HUD=0` opts out).
- AudioOut: per-port rings mixed by one CoreAudio render callback; Output/Outputs block on
  device consumption like the PS4; capture/trace diagnostics.
- Frame pacing: drift-free 60 Hz vblank and flip clock (fixed epoch, time-constraint threads)
  in `ps4_videoout.c` and the shadPS4 present thread. Root cause of the crackle: the game ran
  at ~45.5 flips/s because timed sleeps overshoot ~4.4 ms on this host, so CRI Mana produced
  only ~76% of the movie audio.
- Per-frame log lines made opt-in (`PS4_NP_TRACE`, `PS4_VIDEOOUT_TRACE`) with a once-per-second
  fps summary.
- Menu profile recorded (docs): the Metal HUD costs ~15 fps on the settings screen; the shadPS4
  GPU command thread (KosmicKrisp draw submission, a render encoder per draw) is the busy one.

## Verification

| Check / command | Actual result | Limits |
| --- | --- | --- |
| `tools/boot_tests/{audioout,vblank_clock,graphics,videoout_present,ajm}_test.py` | all rc=0 (2026-10-12) | synthetic fixtures |
| `ps4gpu_seam_test` (agent run, under the game lock) | 38/38 incl. 300 flips at 16.67 ms mean | host scheduling |
| `refresh_boot_overlay.py --check`, `build_ps4gpu.py check-patch`, `git diff --check main...HEAD` | reproduce / clean | — |
| Game runs `attempt-audio-fix-1..3` | flips 45.5 -> ~59.8/s; movie audio content 0.766 -> 0.999; host underruns ~90/s -> 3 per 200 s | no input; frames and WAVs analyzed by agents |
| User playtest (2026-10-12) | good: gameplay and main menu 60 fps, song selection 45 fps, settings 25 fps | HUD on during the playtest |

## Review findings

Open, carried to the next branch: settings menu ~25 fps and song selection ~45 fps (the HUD
accounts for part of it; render-encoder restarts per draw remain); ~0.1% residual movie
dropouts; occasional 26-44 ms guest audio-thread stalls.

## Integration decision

Ready. Serial `--no-ff` merge into `main` (unchanged since the base).
