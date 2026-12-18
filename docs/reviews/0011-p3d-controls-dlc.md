# Local PR 0011 — Controller remapping and DLC listing

- Branch: `feat/p3d-config-menu-2`
- Reviewer: self-review by the coordinating agent (Claude); produced by delegated subagents.
  Not an independent review. User playtest on 2026-10-12.
- Date: 2026-10-12

## Scope and acceptance

Phase 2 of `docs/features-roadmap.md`, first part: controller picker and press-to-bind remapping
saved in config.toml, a scrollable Controls page, and DLC listing/mount through libSceAppContent.

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| `config_test.py`, `pad_mapping_test.py`, `build_ps4gpu.py check-patch`, `refresh_boot_overlay.py --check` (coordinator) | 58/58, 37/37, reproduces, reproduces | synthetic input |
| Game probes `controls-4`, `controls-5` (agent, window captures) | bind modal, conflict modal, save, remapped pad.Y acts as Cross, pad scrolling | — |
| AppContent fixture and DLC probe (agent) | game reports added DLC costumes | costume use not verified |
| User playtest (build `controls-4`) | remapping, paired DualSense, keyboard, Neo toggle work | see findings |

## Review findings

From the playtest, carried to the next branch: DLC content does not work in game; Esc quits
without a confirmation; the mouse works only in the settings menu, not the game's menus; a
resolution choice independent of Neo mode is wanted; Neo mode drops frames on this Mac; the
30 fps cap halves game speed (the game is frame-locked); multi-key keyboard bindings are
confusing in the Controls page.

## Integration decision

Ready for the working features. Serial `--no-ff` merge into `main`.
