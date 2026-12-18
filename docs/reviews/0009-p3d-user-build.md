# Local PR 0009 — Default fast build, launcher, perf overlay, feature roadmap

- Branch: `fix/p3d-user-build`
- Reviewer: self-review by the coordinating agent (Claude); changes produced by delegated
  subagents and checked by the coordinator. Not an independent review.
- Date: 2026-10-12

## Scope and acceptance

User report after PR 0008: Metal HUD missing and settings menu still slow. Acceptance: find what
the user ran, make the fast build the default and hard to get wrong, show the HUD/overlay on
screen, settings at 60 fps on a fresh build; plus the requested feature roadmap.

## Changes

- `tools/full_boot_build.py`: default `--gpu-backend shadps4` and `--opt 2`; early error without
  the ps4gpu bundle; dirty-tree flag in provenance.
- `tools/run_p3d.py`: launcher for the newest build with identity, staleness and HUD report.
- `PS4_PERF_OVERLAY=1`: own fps/frame-time overlay in the ps4gpu presenter, unit-tested.
- Docs: continuation, status, runtime/gpu README, decision 0004 update note, `docs/features-roadmap.md`.

## Verification

| Check / command | Actual result | Limits |
| --- | --- | --- |
| Shell history + binary strings | user ran `generated/p3d/ajm-1` (rev `checkpoint-067`, no HUD code, no fan rewrite) | — |
| Fresh build with new defaults (`user-check-1`) | byte-identical to `menu-fix-1`; settings 59-61 flips/s with HUD; window capture shows HUD FPS 60.00 | scripted navigation |
| `user-check-3` with/without `PS4_PERF_OVERLAY=1` | 60-61 flips/s; overlay reads 60.0 / 16.7 | 30 s runs |
| `perf_overlay_test`, `srt_walker_test`, `ps4gpu_seam_test`, `graphics_test.py` (agent) | pass | — |
| `build_ps4gpu.py check-patch`, `run_p3d.py --dry-run` (coordinator) | reproduces / reports user-check-3 correctly | — |

## Review findings

Open: `Signal 11 at host address 0x158 (no guest context)` on Cmd-Q seen with the old build, not
checked on the current one; in-game HUD toggle via `CAMetalLayer.developerHUDProperties` not
wired yet; config menu features per `docs/features-roadmap.md`.

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
