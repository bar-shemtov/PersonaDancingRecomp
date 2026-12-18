# Local PR 0010 — In-game settings menu, phase 1

- Branch: `feat/p3d-config-menu`
- Reviewer: self-review by the coordinating agent (Claude); produced by a delegated subagent.
  Not an independent review.
- Date: 2026-10-12

## Scope and acceptance

Phase 1 of `docs/features-roadmap.md`: config file with env precedence, an in-game menu with
live performance-overlay and Metal HUD toggles, a 30/60 frame cap, a Neo toggle at next launch,
and a read-only controls page; verified in game runs.

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| `config_test.py`, `pad_script_test.py`, `build_ps4gpu.py check-patch` (coordinator) | 35/35, pass, reproduces | — |
| `ps4gpu_seam_test`, `perf_overlay_test`, `srt_walker_test` (agent) | pass | — |
| Game probes `config-menu-1..5` with window captures | menu, toggles, cap 30/60, HUD hide/show, Neo launch verified | pad input only; F1/Esc/mouse untested (no synthetic-event permission) |

## Review findings

Open: F1/Esc/mouse need a manual check; Esc quits the game when the menu is closed; the menu
freezes if the game stops presenting; phase 2 items (controller remapping, DLC, resolution and
fullscreen, mouse/touch for the game, >60 fps after timing research, Controls page scrolling).

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
