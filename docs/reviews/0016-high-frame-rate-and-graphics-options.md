# Local PR 0016 — 120/240 Hz during songs; FSR 1, anisotropic filtering and FXAA

- Branch: `feat/high-framerate`
- Reviewer: self-review by the coordinating agent (Claude); produced by delegated subagents.
  Not an independent review. No user playtest yet.
- Date: 2026-10-14

## Scope and acceptance

Frame-rate caps above 60 Hz (decision 0006) and upscaling and graphics options (decision 0007),
with today's output and timing unchanged at the default settings.

## Changes

- Frame rate: the present clock runs at 60/120/240 Hz while a song is played (note-input marker
  `0x295e92`) and at 60 Hz elsewhere, because menus, movies and the HUD advance per frame while
  the song clock, notes, judgement and dancers follow the audio. `frameRateCap` 30/60/120/240;
  `CADisableMinimumFrameDurationOnPhone` on iOS.
- Graphics options (Display page, live, default off): FSR 1 upscaling with sharpness and an area
  downscale above the drawable size, anisotropic filtering 2-16x for mipmapped linear samplers,
  FXAA. MetalFX is not used: temporal needs motion vectors the game does not produce; spatial
  needs Metal object export that KosmicKrisp does not implement.

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| All 21 `tools/boot_tests/*_test.py` (coordinator) | pass (config 153, game_mouse 268) | synthetic |
| `check-patch`, `refresh_boot_overlay.py --check`, `ps4gpu_seam_test` (231 present ticks at 8.3333 ms) | pass | — |
| Song at cap 60 vs 120 (agent, `hfps-1`) | start to result 16.15 s vs 16.13 s; identical frames at equal song time; 87-111 frames/s in the song at 120 | no-input runs (all misses) |
| FSR 1 / area downscale / FXAA A/B crops, GPU cost (agent) | crisper text at 720p+FSR, smoother edges at 2160p; 0.15-0.7 ms per frame | AF not compared on a 3D stage |
| Build `generated/p3d/gfx-fps-1` from `checkpoint-132`, 60 s probe at cap 120 (coordinator) | 0 FATAL, menus 60-61 flips/s | — |
| iOS `generated/ios/gfx-fps-1` | compiles and links; sent to the user as an IPA | not installed by us, not run |

## Review findings

Open: judgement with real hits at 120 Hz, HUD intro and MISS pop-ups run faster at 120/240,
iOS may need a display-link frame-rate hint for 120 Hz, 240 Hz is beyond every tested device,
MetalFX spatial needs a KosmicKrisp export patch, device GPU cost of the options is unmeasured.

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
