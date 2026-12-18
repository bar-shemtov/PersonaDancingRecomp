# Features roadmap: in-game settings, display, input, DLC

> **Archived design record (was `docs/features-roadmap.md`).** The live settings and controls are in
> `docs/user/settings-and-controls.md`.
>
> **Update 2026-10-16.** The pending list in "Status and pending items" is out of date: the game mouse, save folder, window modes,
> 120/240 Hz caps, FSR 1, anisotropic filtering, FXAA, iOS touch, the pause button and the no-entitlement iOS layout have all landed
> (local PRs 0013 to 0018). Treat the sections below as the design record; the README has the current status.

Status: proposal, 2026-10-12. Self review of read-only source inspection, not an
independent review. Base: branch `fix/p3d-user-build` (main includes local PR 0008,
`checkpoint-085`). Runtime source of truth is the ignored `local/ps4recomp-full/pkg/runtime`;
paths below are relative to the repository root, and `local/...` paths are ignored
local copies. No game bytes, DLC content, or user data are referenced.

## Summary

The user asked for a config menu "like the other ports": Neo mode, resolution,
frame cap up to 240 Hz, performance overlay, controller picker and remapping, DLC,
then mouse and touch. Today every setting is an environment variable or a hard-coded
constant. Nothing is persisted and nothing is changeable from inside the game.

Top recommendation: add one TOML config file per title, then an in-game Dear ImGui
menu drawn by the ps4gpu presenter, opened by a key or a pad chord. Build the
config file, the overlay toggle, and the frame cap first. The frame cap above 60 Hz
is a game-timing risk, not a display feature (section 3).

## Status and pending items (2026-10-12, after local PR 0012)

The sections below are the original proposal; this list is the current state. "User
verified" means the user's playtest of build `generated/p3d/menu3-1` (`checkpoint-106`) or earlier
builds named in `docs/reviews/0010..0012`.

Done, user verified: config.toml and the in-game menu, performance overlay and Metal HUD
toggles, Neo toggle, controller picker and remapping (paired DualSense, keyboard), render
resolution independent of Neo (`[display] renderHeight`, applied by restart), DLC from
`[dlc] folder` (costumes and songs), Esc quit confirmation.

In progress (branch `feat/p3d-game-mouse`): cursor-aware mouse for the game's own menus
(hover selects, click confirms, wheel scrolls) through translator hooks in the game's shared
list widget (local agent notes (not distributed)); `[saves] folder` setting; fullscreen and
window-size settings.

Pending, not started:

- Frame-rate caps above 60 Hz, up to 240 Hz: researched and implemented for macOS on branch
  `feat/high-framerate` (`docs/decisions/0006-high-frame-rate.md`): 120/240 apply during songs only
  (song clock, judgement and dancers follow the audio; menus and HUD tweens step per frame). iOS builds;
  device check of the 120 Hz present path pending.
- Touch input for the game's menus, after the mouse work; reuses the same hooks.
- Controls page: binding several keyboard keys to one button is confusing (user feedback; rare
  use).
- Short frame-rate dips: 13-36 fps for about 4 s after a save (user run of `menu3-1`, with a
  burst of tracked-page faults), 35-47 fps around the gameplay fail/result transition.
- Scripted D-pad input was ignored by the settings menu in 2 of 6 agent runs (cause unknown).
- 4K-to-window downscale is a plain linear blit.
- iOS without the Increased Memory Limit entitlement (user idea, 2026-10-13): implemented as an
  automatic fallback, not yet run on a device (`docs/decisions/0008-ios-without-memory-entitlement.md`).
  When 2 x 8 GiB cannot be reserved the iOS host uses a compact layout: a 2112 MiB guest window (plus
  its GPU alias), 1857 MiB of direct memory and a 1536 MiB GPU pool (P3D's own value, 2048 MiB, is
  lowered through `PS4_GPU_POOL_SIZE`). On macOS under an iOS-like address-space budget
  (`PS4_ADDRESS_BUDGET_GIB=7.25,5.375`) it boots, clears a full song and opens the costume screen with
  DLC; peak address space 6.91 GiB. shadPS4's BDA page table is now sized by the window, which also
  lowers the footprint by about 0.5 GB on every layout. Next: device runs with and without the
  entitlement (iPad Pro M5, iPhone Air).

Dropped or accepted as is (user decision, 2026-10-12): live render-resolution change during play
(the game builds its layers once at boot; restart is the supported path); Neo mode at 2160p
running at 44-50 fps on an M1 Pro (60 fps at 1440p and below); the 30 fps cap halving game
speed (labelled in the menu); the plain mouse-to-pad mapping (removed); the crash after quit
(Signal 11 at host `0x158`; not reproduced by the user on the current build, possibly user
interaction); residual opening-movie audio dropouts (not noticeable to the user).

## Current state (observed)

The table below describes the code before any of this work started.

| Area | What the code does now | Evidence |
| --- | --- | --- |
| Settings storage | Only environment variables (`PS4_*`, `PS4GPU_*`). Save data already lives under `~/Library/Application Support/PS4Recomp/saves`. | `modules/libSceSaveData/ps4_savedata.c:93-103`; `modules/libScePad/ps4_pad.m:80`; `modules/libSceVideoOut/ps4_macos_host.m:30` |
| Neo mode | Always base PS4. `sceKernelIsNeoMode` returns 0; `sceKernelIsAuthenticNeo` returns 0. | `modules/libkernel/ps4_kernel_sys.c:106-117` |
| Resolution | Window and VideoOut surface fixed at 1920x1080. The Metal drawable follows the guest scanout size. The presenter letterboxes and does not scale. | `modules/libSceVideoOut/ps4_metal_screen.m:173, 303`; `modules/libSceGnmDriver/ps4_gpu_shadps4.c:85, 100-101`; `runtime/gpu/ps4gpu/presenter.cpp:1-4` |
| Frame rate | Host vblank clock fixed at 60 Hz (drift-free, shared with the present thread). Guest `sceVideoOutSetFlipRate` accepts 0, 1, 2 (60, 30, 20 Hz); the GPU clamps higher values to 2. | `modules/libSceVideoOut/ps4_vblank_clock.h:30`; `modules/libSceVideoOut/ps4_videoout.c:267-281`; `runtime/gpu/ps4gpu/ps4gpu.h:108`; `runtime/gpu/ps4gpu/ps4gpu.cpp:1066-1068` |
| Overlay | Apple's Metal HUD is on by default (`MTL_HUD_ENABLED`, set before the Metal device exists). `PS4_METAL_HUD=0` opts out. It cannot change at runtime. The runtime logs flips per second once a second. | `modules/libSceVideoOut/ps4_macos_host.m:26-38`; `docs/boot-continuation.md` |
| ImGui | Vendored in shadPS4 (`references/shadPS4/externals/imgui`, not exported to our build). `runtime/gpu/shim/imgui/renderer/imgui_core.h` is a no-op stub. | `runtime/gpu/shim/imgui/renderer/imgui_core.h:1-11`; `runtime/gpu/README.md` |
| Controller | Keyboard map is a hard-coded `switch` on macOS key codes. Only the first `GCController` is read. GC button mapping is fixed. Dev-only `PS4_PAD_SCRIPT` injects presses. | `modules/libScePad/ps4_pad.m:202` (keyboard), `:425-427` (first controller), `:443-482` (GC buttons), `:47-128` (script) |
| DLC | AppContent scans `<app>/addcont` and `../addcont/<title>` for `param.sfo` folders, and mounts them at `/addcont<N>`. P3D DLC (53 packages) is metadata-only; nothing is extracted or mounted. | `modules/libSceAppContent/ps4_app_content.c:157-162, 364-377`; `archive/docs/intake-status.md:12` |
| Mouse / touch | `modules/libSceMouse` exists. `ORBIS_PAD_BUTTON_TOUCH_PAD` is bound to a key; no touch input path was found. Unverified whether P3D reads mouse or touch. | `modules/libSceMouse/`; `modules/libScePad/ps4_pad.m:312` |
| Input events | The Metal window pumps key events and forwards them to `ps4_pad_handle_key`. | `modules/libSceVideoOut/ps4_metal_screen.m:229-257` |

shadPS4 settings (reference): TOML keys `isPS4Pro` (`neo_mode`, default false),
`internalScreenWidth/Height`, `vblankFrequency` (default 60), `showFpsCounter`.
`references/shadPS4/src/core/emulator_settings.h:188-206, 416-425`;
`emulator_settings.cpp:527, 612, 621`. shadPS4 uses `internal_screen_width` only to
size its VideoOut window, not the game's render target (`core/libraries/videoout/video_out.cpp:468-469`).

## Reference projects (what to copy in shape, not in code)

- ZeldaWWHDRecomp (`references/ZeldaWWHDRecomp`, MPL-2.0; no AGENTS or CLAUDE file
  at its root): in-game Dear ImGui settings overlay (Graphics, Controls, Mods, Language
  tabs; F1, Cmd+, or hold Select). Settings in `settings.ini`. Frame rate modes 30 to 240
  with interpolation. Input bindings are plain data in `runtime/src/input_map.h`, unit
  tested without AppKit, JSON-backed. Its own Vulkan overlay renderer
  (`runtime/src/overlay/`) and vendored ImGui v1.92.9b (MIT, `runtime/third_party/imgui/VERSION.txt`).
  Lesson: keep input bindings as plain data, testable without the UI.
- bloodborne_pc (`references/bloodborne_pc`, GPL-2.0): GTK4 launcher with
  `~/.config/bbport-launcher/settings.json` and a game-side `bbport.ini` (key=value).
  Launcher UI in 13 languages plus "System" (`launcher/bbport_lang.py:1206`). In-game
  menu on Insert or L3+R3 (`gpu/shim/bbport_settings.cpp:188`), drawn by
  `gpu/shim/bbport_overlay.cpp` with Dear ImGui and the Vulkan backend (`:14-15`), input
  via SDL3. Lesson: one settings file, plus a pad chord to open the menu.
- shadPS4 (`references/shadPS4`, GPL-2.0-or-later; its AGENTS.md bans game-specific hacks):
  TOML settings, ImGui devtools (`src/core/devtools/`), controller mapping under `src/input/`.

Licenses: `runtime/gpu` is GPL-2.0-or-later already. ZeldaWWHD (MPL-2.0) and bloodborne_pc
(GPL-2.0) are inspiration only; record any copied code in `references/SOURCES-added.md`.

## Settings storage design

- Path: `~/Library/Application Support/PS4Recomp/config.toml` (host-wide: display,
  controllers, UI) and `~/Library/Application Support/PS4Recomp/<title-id>/config.toml`
  (per title: Neo, bindings, DLC folder). Title ID from `param.sfo` (e.g. `CUSA12636`
  for P3D). This matches the existing `PS4Recomp/saves` convention.
- Precedence: built-in defaults, then config file, then the existing `PS4_*` environment
  variables (kept for development and boot probes). `PS4_METAL_HUD` stays as a launch-only
  override for Apple's HUD.
- Key names follow shadPS4 where the meaning matches (`isPS4Pro`, `vblankFrequency`,
  `showFpsCounter`). Parser: a small TOML subset, or a permissively licensed parser
  pinned in `references/SOURCES-added.md` (needs user approval first).
- Display and overlay settings apply live; Neo mode and DLC mounts apply at next launch
  (unverified). Write atomically (temp file, then rename). A malformed file fails with a
  readable message, never a silent fallback.

## Feature 1: PS4 Pro / Neo mode toggle

- Design: config `isPS4Pro` (default false). `sceKernelIsNeoMode` and `sceKernelHasNeoMode`
  return it. `sceKernelIsAuthenticNeo` stays 0 (base hardware is still the truth).
  Menu toggle, applied at next launch.
- Effort: S (about half a day) for the flag. M to verify what P3D does with it.
- Risks: no evidence that P3D branches on Neo mode. A Neo result could send the game
  down untested paths (memory size, clock, resolution-dependent assets). Changing it
  does not improve correctness. Lowest priority of the list.
- Acceptance: with the flag on, a probe log shows the game calls `sceKernelIsNeoMode`
  and gets 1; the boot still reaches the title screen with no FATAL and the same
  first-flip timing within 10 percent. Negative: the default run is byte-identical in
  behavior to today (flip count and first-flip time unchanged).

## Feature 2: Resolution picker and output scaling

Status 2026-10-12: internal render resolution implemented for P3D as `[display] renderHeight`
(540..2160 in steps of 180, 16:9; 0 = the game's choice), independent of `isPS4Pro`. Unlike the
assumption below, P3D's render targets are not fixed by PM4 state alone: the game picks 1920x1080 or
3840x2160 once at boot (main init, guest `0x1d4050`, from `sceKernelIsNeoMode`) and its engine sizes
everything from that pair, so a translator instruction hook replaces it before it is stored
(`runtime/gpu/README.md`, "Render resolution"). Probes rendered gameplay at 2560x1440 with correct 2D
layout. A live change during play is not possible this way (render targets and screen layers are sized once;
a run-time rewrite of the size gave mixed frames), so the menu saves the setting and offers a restart that
re-executes the game. Window size and a better output filter (below) remain open.

Status 2026-10-14: output filters, anisotropic filtering and FXAA are implemented as live options
(`[display] scalingFilter` = FSR 1 with an area downscale, `sharpness`, `anisotropicFiltering`, `antiAliasing`);
MetalFX is dropped (user decision 2026-10-15: FSR 1 covers spatial upscaling; KosmicKrisp exports no Metal
objects, and temporal MetalFX needs motion vectors the game does not produce). See `docs/decisions/0007-upscaling-and-graphics-options.md`.

Two different things share the name "resolution". The design separates them.

- Window size and fullscreen: presets (1280x720, 1600x900, 1920x1080, 2560x1440,
  fullscreen). Change the Metal layer and the window only. Effort S to M (about 2 days).
- Output scaling filter: nearest, linear, then FSR. The presenter currently letterboxes
  without a filter (`runtime/gpu/ps4gpu/presenter.cpp`). FSR and the post-process passes
  were excluded from the headless build (`docs/decisions/0004-shadps4-gpu-spike.md`,
  section 4). Reference shaders exist in shadPS4 (`externals/fsr`) and bloodborne_pc
  (`gpu/third_party/fsr-vulkan`); their licenses need checking before reuse. Effort: linear
  M (2-3 days); FSR M to L (3-5 days).
- Render scale below native: not planned. P3D's render targets are set by the game's
  own PM4 state. Lowering them needs viewport and scissor rewriting in the GPU path, with
  no evidence it is safe. Do not label a window-size setting as "internal resolution".
- Risks: Retina backing scale (drawable size vs points); BGRA format on the drawable;
  scanout size changes mid-game (the layer must resize, as `screen_present_main` does now);
  letterboxing and aspect (the game is 16:9).
- Acceptance: at 1:1 with no filter, the scanout SHA-256 matches the unscaled frame
  (existing `PS4_SCANOUT_DUMP_DIR` tooling). A window-size change applies with no restart.
  Fullscreen toggle works with the menu open and closed.

## Feature 3: Frame-rate cap up to 240 Hz

Important: the game's frame production decides the result. Display frames above what the
game produces add nothing. Current gameplay runs at about 60 fps and song select at 45 to 60
(`docs/reviews/0007-p3d-audio-perf.md`, `0008-p3d-menu-perf.md`).

- Current: the vblank tick is fixed at 60 Hz (`ps4_vblank_clock.h:30`), shared by the
  VideoOut vblank thread (`ps4_videoout.c:85-110`) and the GPU present thread
  (`runtime/gpu/ps4gpu/ps4gpu.cpp:409-416`). The game sees vblank counts at that rate.
  Guest flip rate supports only 1/1, 1/2, 1/3 (`ps4gpu.cpp:463-466`).
- Design, two separate clocks:
  1. Guest-visible vblank stays at the PS4's rate (60 Hz; the runtime already runs 59.94
     and 60 with the same audio continuity, per `ps4_vblank_clock.h` comments). This keeps
     every timing assumption the game has.
  2. Host present cadence: options 30, 60 (default), 120, and "Unlimited" for
     experimental use. The present thread re-presents only new flips. Above 60 it changes
     nothing unless the game flips faster.
- Only if the game's own clock is decoupled from vblank count would 240 Hz make the game
  run faster. That is an experiment, not a setting. Requires research first: which clock
  P3D's logic and rhythm judgment use (vblank count, `sceKernelGetProcessTime`, the audio
  stream position).
- Risks: rhythm judgment and song timing (unverified; a fixed script comparing 60 Hz and
  unlimited would show drift); animation speed; the audio stream is paced by the CoreAudio
  device (PR 0007), so a faster vblank must not change audio pace; the CPU budget at 240 Hz is
  4.2 ms per frame, far above what the game sustains. Mac displays are typically 60 or 120 Hz
  (ProMotion); verify the target display before offering 240 Hz labels.
- Effort: caps 30/60/120 S to M (about 1 to 2 days). "Unlimited" plus timing research L
  (open-ended).
- Acceptance: at cap 60, the vblank count rises 60 per second within 0.1 percent over 60 s.
  Cap 30 halves the flip rate. The overlay's fps matches the flip count. For any faster
  mode: a fixed input script run at 60 and at the faster mode gives the same song
  position and judgment results, and audio continuity stays at 99.9 percent or better
  (the current movie benchmark in PR 0007).

## Feature 4: Performance overlay inside the game

- Current: Apple's Metal HUD, enabled at process start only (`ps4_macos_host.m:26-38`).
  PR 0008 found Metal render-encoder restarts dominate the GPU command thread, and the
  HUD itself adds per-encoder work, so overlay cost matters.
- Design: an in-app overlay (ImGui text, same pass as the menu): fps, frame time, flips per
  second, guest CPU and GPU-thread busy percent. Toggle with a key (for example F3) and
  `showFpsCounter` in config. Keep the Apple HUD as the launch-time opt-out. Draw nothing
  and do no GPU work when the overlay is off.
- Effort: S for the stats (about 1 day once the ImGui pass exists).
- Risks: an overlay pass adds a render encoder per frame if not merged into the presenter's
  command buffer; stats that count flips may not equal game frames.
- Acceptance: on the settings screen script (boot-continuation script), fps with the overlay
  on is within 1 fps of fps with it off, and the number of encoders per frame does not rise
  (measure with the existing menu-prof tooling).

## Feature 5: Controller picker and button remapping

- Current: keyboard map is a `switch` in `ps4_pad.m:202+`; GC pad read from the first
  controller only (`:425-427`); GC face and shoulder buttons are fixed (`:443-482`).
- Design: bindings as data (as ZeldaWWHD does in `runtime/src/input_map.h`): a table of
  `source -> ORBIS_PAD_BUTTON_*` in `[input.keyboard]` and `[input.pad]` sections of the
  per-title config. Controller picker: enumerate `GCController.controllers`, remember the
  choice by vendor and product category, fall back to the first connected pad. Remap UI:
  "press a button" capture in the ImGui menu, conflict warning, reset to defaults. Keep
  `PS4_PAD_SCRIPT` as the development input path.
- Effort: M (3 to 5 days): bindings and loader S; picker M; capture UI M.
- Risks: macOS key codes are layout dependent, so the stored key should be a documented
  code plus a display label; hot-plug changes controller order; the menu must take input
  while open so presses do not reach the game; one pad at a time (P3D is single player for
  this purpose; confirm).
- Acceptance: bindings round-trip through config; each of the 16 digital PS4 buttons
  (`ps4_pad.h:8-23`) can be bound from keyboard and from a GC pad, checked by a unit test
  of the binding table plus a manual pad test (hardware needed, user-run); `PS4_PAD_SCRIPT`
  still works; a binding conflict is reported.

## Feature 6: DLC support

- Current: AppContent scans `addcont` folders and mounts `/addcont<N>` via
  `ps4_vfs_mount` (`ps4_app_content.c:157-162, 364-377`). No P3D DLC is extracted or
  mounted; the 53 DLC packages are metadata-only (`archive/docs/intake-status.md:12`).
  `docs/strategy.md` puts DLC after the base game.
- Design: (1) extract the DLC PKGs with the existing intake tooling into an ignored
  `local/.../addcont/` tree (`docs/dump-intake.md`); (2) config key `dlc_dir` for a user
  folder outside the repo; (3) the menu lists detected entitlements and their scan status;
  (4) verify each entitlement label the game requests maps to a folder. No store or
  ownership logic is added.
- Effort: M to L (about 1 week): intake and extraction 1 to 2 days (if decryption works
  for all 53); mount and label verification 2 to 3 days; menu list 1 day.
- Risks: DLC content is game-derived and must stay local and out of commits, config
  committed to the repo, and logs (CLAUDE.md). Some packages may need entitlement or
  license files the runtime does not model (`sceNpCommerce` stubs). Sizes are not measured
  here.
- Acceptance: intake validates each DLC package (headers and `param.sfo`); a probe log
  shows the expected `sceAppContentGetAddcontInfoList` hit count and successful
  `sceAppContentAddcontMount` calls for the labels the game uses; a DLC-only file is read
  from `/addcont<N>` on the game side. Negative: with the folder removed, the runtime
  returns `ORBIS_APP_CONTENT_ERROR_NOT_FOUND` and the game does not crash.

## Feature 7 (later): mouse, then touch, for menus

- Mouse for our menus: done (ImGui settings menu).
- Mouse for the game's menus: done for P3D on branch `feat/p3d-game-mouse` (`[input] mouse`, default on). P3D
  imports `sceMouse*` but never calls it (the engine's reader has no caller), so the mouse drives the game's own
  menu cursors through instruction hooks instead: hover selects, click confirms, right click goes back, the wheel
  scrolls. Covered menus and the mechanism: `runtime/gpu/README.md` ("Mouse in the game's own menus"). On branch
  `feat/ios-port` the button legend the game draws (Back, Sort, Difficulty, Shuffle, Favorite, Default, ...) acts
  as buttons on every screen, and clicks on screens without a hook press Cross / Circle (logo and movie skip,
  notices), never during a song. On branch `feat/menus-and-cleanup` item hover/click also covers TUTORIAL, SOCIAL,
  COLLECTION, SYSTEM -> CROSS-SAVE, GAME MODE and the drawn difficulty arrows, and the settings menu's Controls page
  has the `[input] mouse` checkbox. Open: the rows of a "Select a character" list longer than 8 entries; P5D needs
  its own profile.
- Touch: on iOS a finger is the pointer of the same hooks (tap, drag-scroll, swipe; `ps4_ios_host.m`); Apple Pencil
  hover and a trackpad / mouse pointer move without pressing. During a song fingers on the game's six drawn targets
  are the note buttons and a swipe anywhere is a scratch (the game's own swipe rule); see `runtime/gpu/README.md`
  ("Touch during a song"). Real-finger checks: `docs/ios-device-checklist.md`.

## Recommended UI technology

Recommendation: Dear ImGui drawn by the ps4gpu presenter for the in-game menu and the
overlay. Native AppKit only for later out-of-game windows (for example a Cmd+, settings
window), if the user wants one.

Reasons:
- Both reference ports use this pattern (ZeldaWWHD and bloodborne_pc both have an in-game
  Dear ImGui settings overlay opened by a key or pad chord). It matches "like the
  other ports".
- ImGui has pad navigation (`ImGuiConfigFlags_NavEnableGamepad`) and works in fullscreen.
  AppKit windows do not take pad input or draw over the game in fullscreen.
- Our presenter already composes every frame, so one extra draw can sit after the blit in
  the same command buffer. This avoids the encoder restarts that PR 0008 measured as the
  main cost.
- Work needed: the ImGui sources must be pinned (shadPS4's externals or bloodborne's
  third_party), a Vulkan backend for the KosmicKrisp device, input capture that stops
  guest key delivery while the menu is open, and a font with the glyphs needed. Estimated
  M (about 1 week for the first working menu).
- Risks: an extra pass costs something when the menu is open; the ImGui Vulkan backend
  must match the KosmicKrisp feature set (spike section 3); the spike's ImGui stub
  (`runtime/gpu/shim/imgui`) must become real, not a silent no-op (CLAUDE.md: no
  success-returning stubs).

The AppKit option is cheaper for pre-launch settings, but it does not solve in-game
access or pad navigation. Use it only if the user wants settings outside the game.

## Implementation order

1. Config file and loader, with live display and overlay settings. Everything else
   depends on it. Effort S to M.
2. ImGui pass in the presenter, menu skeleton, overlay toggle (feature 4), frame caps 30,
   60, 120 (feature 3). These are cheap and testable on the settings-screen script.
3. Window size, fullscreen, and linear output filter (feature 2). FSR later.
4. Controller picker and remapping (feature 5), including the capture UI.
5. DLC (feature 6). Consider moving this earlier if the user needs song packs for playtest;
   it is more valuable to P3D than Neo mode.
6. Neo toggle (feature 1), after P3D's behavior with it is known.
7. Mouse for menus; then the game mouse path if logs show use. Touch deferred to iOS
   (feature 7).

Unresolved before step 2 starts: whether P3D's logic depends on vblank count or wall time
(needed for feature 3), and whether the user wants a Cmd+, window in addition to the
in-game menu.

## Cross-cutting acceptance

- Every feature needs a probe log or measurement, run through `tools/boot_probe.py` only
  (boot-continuation). A timeout or a live process is not success.
- With no config file, defaults must reproduce today's run.
- Highest risk: frame rate above 60 Hz (game timing). Second: DLC content must stay local
  (never in commits, logs, or config).
