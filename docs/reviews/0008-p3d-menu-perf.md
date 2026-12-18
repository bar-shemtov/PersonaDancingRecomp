# Local PR 0008 — P3D menus at 60 fps on the shadPS4 backend

- Branch: `fix/p3d-menu-perf`
- Reviewer: self-review by the coordinating agent (Claude); the fix was produced by a delegated
  subagent and checked by the coordinator. Not an independent review.
- Date: 2026-10-12

## Scope and acceptance

User playtest after PR 0007 (Metal HUD on): gameplay and main menu 60 fps, song selection
~45 fps, settings ~25 fps. Acceptance: root cause measured per frame, menus at ~60 fps with the
HUD on, unchanged rendering (pixel A/B), integration tests passing.

## Changes

- shadPS4 patch (`vk_rasterizer`, `vk_pipeline_cache`): on KosmicKrisp, direct VS/PS draws with
  triangle fans become triangle lists through a CPU-written u32 index buffer (Vulkan fan order,
  restart honoured), and restart-off 16-bit strips are widened to u32, so KosmicKrisp no longer
  unrolls them in compute and restarts the Metal render encoder per draw. Skipped for GPU-written
  indices, rewrites over 4 MiB, GS/tess stages and indirect draws; `PS4GPU_NO_INDEX_REWRITE=1`
  disables it.
- Development aids: `PS4GPU_STATS=1` per-frame draw/command/barrier counts,
  `PS4GPU_RAW_DUMP_DIR` full-resolution frame dumps.
- Docs: continuation note.

## Verification

| Check / command | Actual result | Limits |
| --- | --- | --- |
| Per-frame counts (`PS4GPU_STATS=1`) | settings 600 draws / 301 fans / 24 strips; costume 654 / 98 / 9; pause 359 / 93 / 8; main menu, song list, gameplay 0 fans | in-game, HUD on |
| fps with the HUD on (runs `menu-fix-*`) | settings 25 -> 60-61, costume/partner 44-48 -> 60-61, pause -> 60-61; main menu, song list, gameplay 60 | pause baseline from an older run |
| Full-res A/B on settings, rewrite off vs on | 25 vs 60 fps; 0 differing pixels in the 1200x920 panel over 4 frames | animated background differs between any frames |
| `srt_walker_test`, `ps4gpu_seam_test` (agent) | pass | — |
| `build_ps4gpu.py check-patch`, `refresh_boot_overlay.py --check`, `graphics_test.py`, `git diff --check main...HEAD` (coordinator, 2026-10-12) | reproduce / rc=0 / clean | graphics_test covers the metal-compute path |

## Review findings

Remaining spare-capacity items (all screens now 60 fps): ~30 RectList draws per frame still
use KosmicKrisp's compute tessellation; shadPS4 ends rendering for barriers 60-90 times per
frame; the shadPS4 pipeline cache stays disabled; no offline replay for the shadPS4 path;
brief 35-47 fps dips around the gameplay fail/result transition not investigated. Agent clone
`references/shadPS4-upstream` (12 commits past c9018ee, nothing relevant) recorded in the
ignored `references/SOURCES-added.md` (a local note now summarized in THIRD_PARTY_NOTICES.md section 6).

## Integration decision

Ready. Serial `--no-ff` merge into `main` (unchanged since the base).
