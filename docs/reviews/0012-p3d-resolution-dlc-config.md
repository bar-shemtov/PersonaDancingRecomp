# Local PR 0012 — Render resolution, DLC folder setting, quit prompt

- Branch: `feat/p3d-config-menu-3`
- Reviewer: self-review by the coordinating agent (Claude); produced by delegated subagents.
  Not an independent review. User playtest on 2026-10-12.
- Date: 2026-10-12

## Scope and acceptance

User feedback after PR 0011: a render resolution independent of Neo mode, DLC configured in
config.toml without a per-launch environment variable, a confirmation before Esc quits, the
launcher's relative DLC path, and probes that never touch the player's saves.

## Changes

- Translator: executable-profile instruction hooks (`-hooks`, SHA-256 and instruction text
  checked; `runtime/boot/p3d-cusa12636-hooks.json`). P3D hook at `0x1d40fe` in the main init
  (`0x1d4050`) replaces the 1920x1080 / 3840x2160 size chosen from `sceKernelIsNeoMode` with
  `[display] renderHeight` (540..2160 step 180, 16:9). Applies at launch; the menu offers a
  restart. A live change was tested and rejected: the game builds its layers once at boot.
- DLC: `[dlc] folder` (default `addcont` next to config.toml), shared scanner with per-entry
  warnings, DLC menu page; the launcher resolves a relative `PS4_ADDCONT_DIR`.
- Menu: Esc quit confirmation; 30 fps cap labelled as halving game speed. A mouse-to-pad
  mapping was built and removed at the user's request (no cursor awareness).
- Probes: copy of the shared test save, staged DLC by default.

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| `config_test.py`, `pad_mapping_test.py`, `appcontent_test.py` (coordinator) | 90/90, 37/37, 8/8 runs | synthetic |
| `go test`/`go vet` `pkg/emitter`, `pkg/cli`; `check-patch`; `refresh_boot_overlay.py --check` (coordinator) | pass | — |
| `srt_walker_test`, `perf_overlay_test`, `ps4gpu_seam_test` (agent) | pass | — |
| Game runs `res-*` (agent) | 900p/1440p base and Neo render at the chosen size, 58-61 fps; Neo 2160p 44-50 fps | M1 Pro |
| Build `generated/p3d/menu3-1` from `checkpoint-106`, user playtest | quit prompt, DLC from the default folder (53 entries), resolution change work | — |

## Review findings

Open: cursor-aware mouse support for the game's menus (next branch); scripted pad navigation in
the settings menu was ignored in 2 of 6 agent runs (cause unknown); 4K-to-window downscale is a
linear blit; multi-key keyboard binding UX; a short 13-36 fps dip after a save in the user run.

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
