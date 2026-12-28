# ps4gpu: shadPS4's GPU stack behind a C interface

Decision 0004 runs P3D's GPU work through shadPS4's video core (Liverpool PM4 processor,
shader recompiler to SPIR-V, Vulkan rasterizer) on arm64 KosmicKrisp. This directory holds
everything needed to rebuild it; no shadPS4 sources and no game data are tracked here.

## Provenance and license

The complete list of third-party components, revisions and licenses is `THIRD_PARTY_NOTICES.md`;
`python3 tools/bootstrap.py` fetches the pinned sources.

- Base: shadPS4 `c9018ee9635ee631520c96188c98660c78c1ee53`
  (https://github.com/shadps4-emu/shadPS4), GPL-2.0-or-later, Copyright shadPS4 Emulator
  Project. Exported paths: `src/`, `externals/{gcn,stb,renderdoc}`, `LICENSES/`.
- `shadps4/c9018ee-ps4gpu.patch`: every local edit to those sources (each marked `ps4gpu:`):
  guest-address translation at every guest dereference, 16 KiB page tracking, the portable
  SRT walker (replaces the Xbyak x86-64 code generator; no runtime CPU code generation),
  bundled Vulkan loader/ICD loading, fail-closed diagnostics naming the PM4 packet.
- `ps4gpu/`, `shim/`, `tools/`, `CMakeLists.txt`: project code, GPL-2.0-or-later (it links
  and adapts shadPS4 code). `ps4gpu/presenter.cpp` and the submission/flip logic in
  `ps4gpu/ps4gpu.cpp` are adapted from shadPS4's `vk_presenter.cpp`, `gnmdriver.cpp` and
  `videoout/driver.cpp`. License texts: shadPS4 `LICENSES/` in the export.
- Settings menu: Dear ImGui from shadPS4's pinned `externals/imgui` fork (shadexternals/imgui
  `7e1b65d`, MIT; fetched as the `imgui` dependency), drawn by shadPS4's exported
  `src/imgui/renderer/imgui_impl_vulkan.cpp` with the exported `NotoSans-Regular.ttf` and the Barlow
  fonts in `ps4gpu/fonts/` (both OFL-1.1).
- Pinned dependencies, Homebrew versions and the KosmicKrisp (Mesa `b628375`, wrapper
  `af7dd0a`) build are listed in `tools/build_ps4gpu.py` and recorded per build in
  `build/ps4gpu/stage/ps4gpu-build.json`.
- The iPhoneOS library additionally links static fmt (MIT), xxHash (BSD-2-Clause) and Abseil
  (Apache-2.0) built from their pinned sources (license texts in the fetched checkouts under
  `build/ps4gpu/deps/`); the app bundles the KosmicKrisp driver (Mesa, MIT). Recorded per build in
  `build/ps4gpu-ios/stage/ps4gpu-build.json`.

## Layout

| Path | Content |
| --- | --- |
| `ps4gpu/ps4gpu.h` | C interface used by the runtime (guest addresses only) |
| `ps4gpu/ps4gpu.cpp` | init, submit, submit-and-flip, compute queues, VideoOut, fault hook |
| `ps4gpu/presenter.*` | VideoOut frames to a CAMetalLayer swapchain (VK_EXT_metal_surface; the layer comes from the AppKit or UIKit host) or headless |
| host pause | `ps4gpu_pause` / `ps4gpu_resume` in `ps4gpu.cpp`: the command processor finishes its work and parks inside a command, then the present thread parks between two frames; no Vulkan work runs until the resume (iOS allows none in the background). The resume passes the paused time, so the present ticks continue on the runtime's game clock |
| `ps4gpu/display_passes.*`, `ps4gpu/shaders/` | optional graphics passes of decision 0007: FXAA, FSR 1 (shadPS4's `FsrPass`) or an area downscale into the letterbox rectangle; unused at the default options (the presenter keeps its blit). Development: `PS4GPU_PRESENT_TIMING=1` (GPU time of the scaling step), `PS4GPU_PRESENT_DUMP_DIR` / `PS4GPU_PRESENT_DUMP_EVERY` (drawable dumps, plus the default blit of the same frame as `...-blit.bgra`; with `PS4GPU_PRESENT_DUMP_MENU=1` the settings menu is on them, which also works while the Mac's screen is locked) |
| `ps4gpu/perf_overlay.h` | performance panel (`ps4gpu_set_perf_overlay`): present rate, frame time mean/max (CPU-drawn, copied into the swapchain image) |
| `ps4gpu/menu.*`, `menu_font.cpp` | in-game settings menu (Dear ImGui over the blit, dynamic rendering, only while open) |
| `ps4gpu/guest_memory.*` | bounds-checked guest window, backing view, fatal context |
| `shim/` | replacements for emulator subsystems the GPU code references |
| `shim/video_core/pipeline_store.*`, `cache_id.cmake` | shaders and pipelines kept between runs and built while the game starts ([pipeline cache](../../docs/dev/pipeline-cache.md)) |
| `tools/` | `srt_walker_test`, `perf_overlay_test`, `pipeline_store_test`, `ps4gpu_seam_test`, `sr_harness`, `gpu_replay` (development) |

## Build

```sh
python3 tools/build_ps4gpu.py build          # export + patch + CMake + KosmicKrisp -> build/ps4gpu/stage
build/ps4gpu/cmake/srt_walker_test
build/ps4gpu/cmake/perf_overlay_test
build/ps4gpu/cmake/pipeline_store_test
python3 tools/with_game_lock.py -- build/ps4gpu/cmake/ps4gpu_seam_test
python3 tools/build_ps4gpu.py wire generated/p3d/boot-debug-N   # link a generated build against it
```

`build --kosmickrisp-from DIR` reuses an already built arm64 KosmicKrisp after verifying it.
To change shadPS4 sources, edit `build/ps4gpu/shadps4-c9018ee/src` and run
`python3 tools/build_ps4gpu.py refresh-patch`; `check-patch` verifies the tree.

### iPhoneOS (decision 0005)

```sh
python3 tools/build_ps4gpu.py build-ios      # -> build/ps4gpu-ios/stage (the macOS stage is not touched)
python3 tools/ios_build.py --output generated/ios/NAME --gpu-backend shadps4
```

`build-ios` uses the same patched shadPS4 export and the same `CMakeLists.txt` with
`CMAKE_SYSTEM_NAME=iOS` (arm64, iOS 26.0); only the static libraries are built, the tools and tests
stay macOS programs. Differences from the macOS build:

| Part | macOS | iPhoneOS |
| --- | --- | --- |
| fmt, xxHash, Abseil | Homebrew dylibs | static libraries built from the same versions' sources (`IOS_GIT_DEPS` in the tool: fmt `208219d`, xxHash `c87183a`, abseil-cpp `2065f4d`), merged into `libps4gpu_bundle.a` |
| magic_enum | Pinned 0.9.8 headers from Git | Same headers. Version 0.10 rejects the shader recompiler’s bounded opcode name range. |
| boost, robin-map | Homebrew headers | the same header directories, linked into `build/ps4gpu-ios/deps-prefix/include`; Homebrew's include directory is not on the include path |
| Build-machine tools | built by CMake | `glslangValidator` from Homebrew, imgui's font converter built for the Mac by the tool |
| KosmicKrisp | Mesa `b628375` | the same Mesa exported to `build/ios/kosmickrisp/mesa-b628375` plus `kosmickrisp/b628375-ios.patch` (three files), the same meson options, a generated cross file for `arm64-apple-ios26.0`; Mesa's build-machine compilers (`mesa_clc`, `vtn_bindgen2`, `kk_clc`) come from `--kosmickrisp-tools DIR` or are built first |
| Vulkan loader | bundled `libvulkan.1.dylib` plus ICD manifest next to the executable | none: `vk_platform.cpp` opens `<App>.app/Frameworks/libvulkan_kosmickrisp.dylib` and takes `vk_icdGetInstanceProcAddr` from it. No layers (the driver has no `vkEnumerateInstanceLayerProperties`; requesting validation is an assertion), no other driver, no fallback |
| Backing view | `mach_vm_remap` from `<mach/mach_vm.h>` | the same call, declared in `ps4gpu.cpp` (the iOS SDK header is `#error`; libSystem exports the function) |

`tools/ios_build.py` checks every Mach-O in the app (platform IOS, arm64, dependencies only on system
libraries or code inside the bundle, valid ad-hoc signature) and records the result in
`build-provenance.json`. Status: compiles, links and packages; the iOS binaries have not been executed
as iOS code (no device run; macOS refuses ad-hoc signed iOS-platform code). A scratch copy retagged as
Mac Catalyst renders at 60 flips/s on the build Mac, which exercises the loader-less driver entry and the
UIKit host but no iOS limit. See `docs/decisions/0005-ios-port.md`, section 10.

`tools/full_boot_build.py` uses this backend by default (`--gpu-backend metal-compute` selects
decision 0003). Run the newest build with `python3 tools/run_p3d.py` (see
`archive/docs/boot-continuation.md`).

## Image area

The presenter fits the 16:9 game frame into the drawable's image area, the whole drawable unless the host
sets a part of it with `ps4gpu_set_image_area` (fractions of the drawable, any thread, also before
`ps4gpu_init`). The iOS host uses it to keep the image out of a camera and out of iPhone Duo's fold
(`docs/user/ios-app.md`); it passes the same fractions to the runtime's touch mapping
(`ps4_game_mouse_set_image_area`), and the pause button and the performance overlay are placed in the fitted
image. The macOS host does not set it.

## Render passes on Apple GPUs

Ending a render pass costs a tile store, a tile load and an idle gap, so a frame of many short passes
keeps the GPU "busy" without much work in it. Four local changes in the patch keep passes whole:

- **Fans, 16-bit strips and quad lists** become 32-bit index lists written by the CPU
  (`Rasterizer::IndexRewrite`). KosmicKrisp would unroll or tessellate them in compute.
  `PS4GPU_NO_INDEX_REWRITE=1` disables all rewrites, including the next one.
- **Rectangle lists** become two triangles in the vertex shader itself (`SPIRV::EmitsRectAsList`,
  `DefineRectListMain`), which runs the guest shader for the three guest vertices and derives the fourth.
  Shaders with vertex inputs or special outputs keep shadPS4's tessellation.
- **Early commands** (`Runtime::BeginEarly`): the game uploads and dispatches before almost every
  character mesh. An upload of guest memory, or a dispatch that uses only buffers, runs in a command
  buffer ahead of the primary one if the primary one has not used the same bytes in a conflicting way
  since the last submit. `PS4GPU_NO_EARLY=1` disables this.
- **Depth that is only tested** keeps the writable layout and view (`Rasterizer::BeginRendering`). shadPS4 changed both
  for each draw with depth writes off, which ended the pass twice; only a draw that also samples the image needs that.

Measured on an M1 Pro at 1440p with a 60 fps cap (2026-12-26), in the scenes with all dancers: P3D's
song 118 35 to 60 fps, P5D's song 218 45 to 60 fps; about 180 passes a frame became 80. The rule for depth
(2026-12-28, P4D's song 22 at 1080p): about 98 passes became 48, the GPU's load in FEVER 82% became 65%.

## Performance displays

- Apple's Metal HUD is off by default (`[display] metalHud`; when on, the macOS host
  sets `MTL_HUD_ENABLED=1` before any Metal device exists; `PS4_METAL_HUD=0|1` overrides the file). A
  saved `metalHud = true` keeps it on. It works on this KosmicKrisp path: window
  screenshots show FPS, GPU time and frame interval (2026-10-12, local agent notes (not distributed)).
  Builds linked before local PR 0007 do not have it; `run_p3d.py` reports that.
- The project's own panel (top-left corner): presents per second and present-to-present time (mean
  and max over 0.5 s). It does not measure GPU time. Toggled live by the settings menu or
  `[display] showFpsCounter`; `PS4_PERF_OVERLAY=0|1` overrides the file at launch.
- Apple's HUD is shown and hidden at run time with `CAMetalLayer.developerHUDProperties`
  (`mode` = `default` / `disabled`; an empty dictionary does not hide it) when it was enabled at launch.

## Settings menu and config file

Per-title settings live in `~/Library/Application Support/PS4Recomp/<TITLE_ID>/config.toml`
(`PS4_CONFIG_PATH` overrides the path; `tools/boot_probe.py` points it into the evidence directory so
probes never use the player's file). The runtime module is `core/ps4_config.{h,c}` in the boot overlay;
precedence is defaults, then the file, then `PS4_NEO_MODE`, `PS4_PERF_OVERLAY`, `PS4_METAL_HUD` (or an
explicit `MTL_HUD_ENABLED`), `PS4_FRAME_RATE_CAP`, `PS4_RENDER_HEIGHT`, `PS4_FULLSCREEN`, `PS4_WINDOW_HEIGHT`, `PS4_ADDCONT_DIR` and `PS4_SAVEDATA_DIR`. A malformed file is reported, the defaults are used
and the menu does not overwrite it. Tests: `python3 tests/runtime/config_test.py` and `python3 tests/runtime/savedata_test.py`
(the save root from the file, from the environment, and a configured root that cannot be created).

| Key | Default | Applies |
| --- | --- | --- |
| `[system] isPS4Pro` | false | next launch (`sceKernelIsNeoMode`/`HasNeoMode`). P3D then renders 3840x2160 unless `renderHeight` is set, and takes its other Neo paths (GPU clock constant, memory budget, Neo tiling) |
| `[display] renderHeight` | 0 | when the game restarts (menu: "Restart now to apply"); the game's internal render size, 16:9 (width = height * 16 / 9): 0 = the game's choice (1920x1080, or 3840x2160 with `isPS4Pro`), else 540..2160 in steps of 180. Independent of `isPS4Pro`. Needs a build with the render-size instruction hook (below) |
| `[display] fullscreen` | false | live (Display page "Fullscreen", `PS4_FULLSCREEN=0\|1`). Native macOS full screen; the green window button and Ctrl-Cmd-F (Enter Full Screen, in the app menu) change it too, and the file follows. Leaving full screen restores the configured window size |
| `[display] windowHeight` | 0 | live (Display page "Window size", `PS4_WINDOW_HEIGHT=0\|360..4320`, multiples of 9). The window's content height at 16:9 (540p, 720p, 900p, 1080p, 1440p on the page): 0 = the default size (the launch render size / 1.5). Sizes larger than the screen's visible area are off on the page and clamped by the host. Manual resizes by the user are not saved. The Metal drawable follows the window size: the presenter recreates the swapchain at the new size and letterboxes the game frame into it |
| `[display] showFpsCounter` | false | live |
| `[display] scalingFilter` | 0 | live (Display page "Scaling filter"); 0 = linear blit, 1 = FSR 1: EASU + RCAS when the render size is below the window's letterbox rectangle, an area filter in linear light when above (supersampling). Decision 0007 |
| `[display] sharpness` | 8 | live; 0..10, FSR 1 RCAS strength (attenuation `(10 - sharpness) * 0.2` stops), 0 = no RCAS |
| `[display] anisotropicFiltering` | 0 | live; 0 = the game's own samplers, 2/4/8/16 = at least that anisotropy for mipmapped linear-filtered non-compare samplers (shadPS4 sampler cache keyed by the level; textures pick it up at their next draw) |
| `[display] antiAliasing` | 0 | live; 0 = off, 1 = FXAA on the game frame at its render size, before scaling |
| `[display] pauseButton` | `"auto"` | live (Display page "Pause button during songs"); `"auto"` = on for touch screens (iOS), off on macOS; `"on"`, `"off"`. The pause button of the song screen (below) |
| `[display] touchControls` | `"auto"` | live, iOS (Display page "Touch Controls"); `"auto"` = on-screen DualShock 4 style controls under the picture when the device is upright or in tabletop posture and no controller is connected, `"on"` = also with a controller, `"off"` |
| `[display] buttonIcons` | `"auto"` | live (Display page "Button icons"); `"auto"` = the controller's own labels (PlayStation for a DualSense or DualShock 4, else Xbox) in the menu prompts, the Controls page and the iOS screens, `"ds4"` = always PlayStation, `"xbox"` = always Xbox (on iOS the touch controls then keep the controller's own pictures) |
| `[display] metalHud` | false | live when on at launch; turning it on after an off launch needs a restart |
| `[display] frameRateCap` | 60 | live; 30 = at most one flip per two vblanks, the guest vblank stays 60 Hz, and the frame-locked game then runs at half speed (the menu label says so: "30 (game runs at half speed)"). 120 and 240 run the present clock at that rate only while a song is played (`ps4gpu_high_rate_frame` from the note-input hook, 250 ms hold), 60 Hz elsewhere; decision 0006 |
| `[saves] folder` | `""` (`~/Library/Application Support/PS4Recomp/saves`) | next launch. The save-data root: the game's saves are kept under `<root>/<Title> [TITLE_ID]/user_*/savedata/`. Relative paths resolve against config.toml's folder, `~` is the home folder, `PS4_SAVEDATA_DIR` replaces it for one run. Existing saves are never moved, copied or deleted: a new root starts empty. If the folder cannot be created or written, the save mount fails with one `[ps4-recomp] WARNING` line naming the folder and its source; there is no fallback to another folder. The System page shows the root this run uses, its source, and a field to change it (Save or Enter) |
| `[dlc] folder` | `""` (addcont next to config.toml, created at launch) | next launch. The DLC folder: one sub-folder per add-on (`sce_sys/param.sfo`, CATEGORY `ac`). Every valid add-on in it is listed to the game at launch; each invalid entry gets one `[ps4-appcontent] WARNING` line. Relative paths resolve against config.toml's folder, `~` is the home folder. `PS4_ADDCONT_DIR` replaces it for one run. The DLC page shows the folder, the add-ons found and their content IDs, and saves a typed folder (Save or Enter) |
| `[input] controller` | `"auto"` | live; `"auto"` = first connected controller, `"keyboard"` = ignore controllers, `"device"` = the controller in `controllerName` / `controllerCategory` (GameController `vendorName` and `productCategory`; the public API has no persistent per-device identifier), falling back to the first connected one while it is absent |
| `[input] mouse` | true | live; mouse and touch in the game's own menus and songs (below): hover selects, click confirms, right click goes back, the wheel scrolls; fingers tap, drag and play. `false`: no hook changes anything. Also a checkbox at the top of the settings menu's Controls page (applies at once, saved) |
| `[input.keyboard] <input>` | the former hard-coded map | live; list of macOS key names (US-layout key positions, `core/ps4_input_map.c`), at most 4; `[]` = unbound |
| `[input.pad] <input>` | A=Cross, B=Circle, ... | live; list of controller inputs (`A B X Y DpadUp ... LeftShoulder RightTrigger LeftStickButton Menu Options Touchpad LeftStickUp ... RightStickRight`) |

Render resolution: P3D chooses its render size once, in its main init function (guest `0x1d4050`), from
`sceKernelIsNeoMode`: 1920x1080 or 3840x2160, plus a 2D layout scale (0.5 or 0.25; the game lays out 2D in a
960x540 space). No system call reports or chooses another size, so `tools/full_boot_build.py` passes the
translator an executable-profile hook file (`runtime/boot/p3d-cusa12636-hooks.json`, `-hooks`; the translator
checks the ELF SHA-256 and the hooked instruction text, and fails if a hook is not emitted). The hook
(`ps4_hook_p3d_render_size`, runtime `modules/libSceVideoOut/ps4_render_size.{h,c}`) replaces the size and the
layout scale (960 / width) before the game stores them; it aborts if the guest state is not one of the two
expected choices. The game then registers VideoOut buffers and renders at that size (log `[render-size] ...`
and `[ps4-gpu] VideoOut buffers ... WxH`); the presenter scales the frame to the window with a linear blit. The
Display page has a "Render resolution" slider (d-pad/arrows left and right step it while it is focused).

The size cannot change while the game runs: the engine creates its render targets and per-screen layers from
the size once (main init never returns), so rewriting the size values at run time gave mixed frames in a probe
(2D layers in a sub-rectangle, 3D scene and other layers still at the boot size). A changed `renderHeight` or
`isPS4Pro` is saved at once, and the menu offers "Restart now to apply": the host re-executes the same binary
with the same arguments and environment (`ps4gpu_menu_set_restart_handler`), so the game boots again at the new
setting; progress since the last in-game save is lost. Neo mode changes the game's default size (3840x2160) and
other hardware paths (GPU clock constant, memory budget, Neo tiling); no Neo-only texture or asset set was found
(the only resolution-dependent asset, `data/overlay_4k.png`, is chosen by width >= 3840, not by Neo).

`<input>` is one of the 24 PS4 pad inputs: `cross circle square triangle up down left right l1 r1 l2 r2 l3 r3
options touchpad leftStickUp leftStickDown leftStickLeft leftStickRight rightStickUp rightStickDown
rightStickLeft rightStickRight`. Inputs missing from the file keep their defaults. Escape, F1 and the Command
keys cannot be bound. A key or controller input may drive one button and one stick direction at the same time
(the default arrows and W A S D move the d-pad and the left stick); two buttons (or two stick directions) on one
source are a conflict: allowed, shown in yellow on the Controls page. Modifier keys (Shift, Control, Option) are
now real key sources (they arrive as `NSEventTypeFlagsChanged`; before phase 2 the Shift/Control entries of the
keyboard map never fired). Bindings live in `core/ps4_input_map.{h,c}` (plain data, unit tested) and are applied
by `libScePad/ps4_pad.m` at every `scePadReadState`; the controller list is re-read at every pad read, so
controllers connected or disconnected while the game runs are picked up (logged as `[pad] game input: ...`).

The menu opens and closes with F1 or by holding L3+R3 for a second (Esc and Circle also close it); on a touch
screen it opens by a long press on the song screen's pause button or by two fingers held still (below). With the
menu closed, Esc asks "Quit the game?" (Quit or Cancel, a dialog in the same layer): Enter, Cross or a click on
Quit quits (exit 130 as for a window close), Escape or Cancel returns to the game. Cmd-Q and the window close
button still quit at once. The game's own QUIT item on the main menu asks in the game's style instead and quits
through the same host handler (`ps4gpu_menu_quit_now`). While the menu or the prompt is open the game receives neutral
pad input and no key events, and F1 and L3+R3 do nothing while the prompt is up. (The metal-compute backend has
no menu: Esc quits at once there.) The menu updates only while the game presents frames.

The menu is one implementation for macOS, Linux, iPhone and iPad (`ps4gpu/menu.cpp`, shapes in
`ps4gpu/menu_draw.h`; design in `docs/dev/ui-design.md`, "In-game settings menu"), drawn in the game's style with
ImGui draw lists (ImGui gives the font, the input state and the renderer; no ImGui widgets). Pages: Games, Display,
System, Progress, Controls, DLC, in a list at the side (L1 / R1, Q / E, or a click or tap). Rows: ON/OFF switches, "< value >" choices
(left / right, or Cross to step), a slider, folder fields (desktop), actions and information. Square or
Backspace returns the focused setting to its default. The prompt bar at the bottom right shows what works now in
the last input's terms: PlayStation or Xbox buttons for a controller (`[display] buttonIcons`), key caps for the
keyboard and mouse, tappable labels for touch; the help line at the bottom left shows only needed notes (next
launch, set by an environment variable, a status). Menu navigation and the L3+R3 chord use the *mapped* PS4
buttons, so they follow the remapping; keyboard and mouse always work. A finger drags the list (with momentum),
the mouse wheel scrolls it. Settings fixed by an environment variable show a lock and "Set by ...".

Controls page: the switch "Mouse and touch in game menus" (`[input] mouse`; the game's menu hooks read the setting
at every poll, so it applies at once), a controller choice (Automatic, Keyboard only, each connected controller;
a saved controller that is absent is listed as not connected), a table of every PS4 input with one cell per
device, and reset actions (keyboard / controller / all). Cross / Enter / click on a cell waits up to 5 s for the
next key or controller input and replaces the cell's binding ("SET AN INPUT", with a countdown); Square /
right-click adds instead; Triangle / Backspace unbinds. Escape (or Cancel, or the timeout) cancels a capture. A
controller capture first waits until every controller input is released (the press that started it), and the
menu gets no pad input until the captured input is released. A captured input that already drives another input
of the same kind asks ("ALREADY IN USE"): Move it here (unbind it elsewhere), Keep both, or Cancel. Every change
applies immediately and is saved; conflicting cells show a warning mark.

**Mouse in the game's own menus.** P3D reads no mouse (its engine has a pointing device, `gfd_app_pointing_device.c`, but main init switches it off
and no menu uses it), and every menu is hand-written game code. Mouse support therefore drives the game's own
menu state through executable-profile instruction hooks (`runtime/boot/p3d-cusa12636-hooks.json`; runtime
`modules/libScePad/ps4_p3d_menu_mouse.{h,c}`), fed by `core/ps4_game_mouse.{h,c}`: window mouse events are mapped
to the game's 960x540 layout space (the 16:9 frame letterboxed in the view, as the presenter draws it). With
`[input] mouse = false` the hooks change nothing. While the settings menu or the quit prompt is open the mouse
belongs to it and the game sees the pointer leave.

| Mechanism | Hook | What the mouse does |
| --- | --- | --- |
| Shared list widget (`appList` container update `0x2005e0`; one hook, a layout per caller) | `0x2005f3` | hovering a row puts the game's list cursor on it (the cursor row field; the list does not scroll) and returns the widget's own "moved" code, so the menu plays its move sound and refreshes; the wheel steps the cursor like the d-pad (the list scrolls at its margins, no wrap) |
| Pad layer (`appPad` update `0x1f1720`, where the game ORs injected buttons into pad 0) | `0x1f17e6` | a click on a row queues a one-frame Cross, a right click a one-frame Circle: the menu's unchanged code confirms or goes back |
| Menus with their own cursor (music select state machine `0x1aabb0`) | two per menu, at its Up and Down repeat tests (one more, `0x1b125b`, for a costume/partner menu with a single row, where the game skips those tests) | while the game's cursor is past the row under the pointer the test is answered true, so the game's own code steps to it; the cursor is only read; a click presses Cross once the cursor is there |
| Yes/No choice (`script_command.c` `0x504e0`) | `0x50c80`, `0x50d39` | hovering Yes / No answers the game's Up / Down test; click confirms; right click cancels |
| Title, message window, notice window, result screen | `0x218cd4`, `0x3c53f`, `0x160f91`, `0x71bc0` | a click anywhere on the game image is "press any button" / next page / close the notice (for example "Favorite 04 has been registered.") / continue (not while a menu is open over the screen) |
| Config and CUSTOM option lists with OK focused | `0x137066`, `0x1841aa` | a click on OK confirms; the pointer on the rows returns the focus to the list |
| Things a list screen draws beside its rows (`ListButton` rectangles of a list layout) | `0x2005f3` | a click or tap presses the pad button the thing stands for: the two arrows of the difficulty selector above the song list (centres (435, 60) and (931, 60)) and above COLLECTION's score list ((222, 91), (811, 91)) press d-pad Left / Right; the tabs "Tutorial" / "Game Help" above the tutorial list press L1 / R1 |
| SYSTEM -> CROSS-SAVE, Save / Load (`mainMenu_P3.c` `0x153be0`: cursor byte `[r12+0x150]`, flipped by Up or Down pressed) | `0x154eb0` | hovering the other row answers the game's Up test (the game flips its cursor with its sound); a click also queues Cross |
| COLLECTION -> CREDIT staff roll (`staff/ed_sr.c`; it reacts to OPTIONS only and draws nothing for it) | `0x217196` | a click, tap or right click answers the OPTIONS test: the roll's pause menu (Config, End, Back: a choice window) opens |
| Button legend at the bottom right (`mainmenu/keyHelp/keyHelp.c`: draw routine `0x13f9a0`, one call of `0x13fb80` per visible entry) | `0x13fb80` (entry: button id, label id, right edge), `0x13fb54` (tail: left edge of the last entry, legend y) | the entries the game draws are buttons: a click or touch on one holds that entry's pad button while the pointer stays down (one pad update at least), through the same injected-button path; an entry with two directions (d-pad left/right, d-pad up/down, L1/R1) presses the first on its left half and the second on its right half. No per-screen table: entries and their x extents are read from the game's own draw walk every frame |

Menus covered: title, main menu and its SYSTEM submenu, song list, "Select costumes and partners" (rows and a
dancer's entries), "Select costume" slots, costume and accessory lists, "Select a character", "Change game
settings", CUSTOM, the config menu (rows; a click on the left / right half of a value control presses Left /
Right; a click on OK), "LET'S DANCE" Start / Return, the pause menu and the menu after a song (choice window), the
result screen, Yes/No prompts and message windows; TUTORIAL (list and tabs), SOCIAL (character list, a character's
event list, "View this Social event?"), COLLECTION (menu, character list, a character's viewer menu with its outfit,
voice and pose lists, score list with its difficulty arrows and the score's detail view, the staff roll and its pause
menu), SYSTEM -> DLC (message) and CROSS-SAVE (Save / Load and the message that follows), the difficulty arrows above
the song list. One list layout serves one caller of the shared widget, so a screen costs one table line
(`g_list_sites`); a list that the game keeps updating while another list has the screen (SOCIAL's character list is
the hidden L1 / R1 switcher of the event screen) yields the pointer to that list (`yield_to`). Row rectangles were measured from frames and window captures
at 1920x1080 (local agent notes (not distributed)); they are layout coordinates, so they hold for every
render size and window size. A hook that finds unexpected guest state logs one `[mouse] ERROR ...` line and
leaves that menu to the pad; nothing is written then.

| Fallback for every screen no hook above owns (in the pad hook `0x1f17e6`) and the gameplay marker `0x194424` (note input of a running song, `mnsProcess.c` `0x1942e0`) | `0x1f17e6`, `0x194424`, `0x5c020`, `0x1945dc` | a left click presses Cross for one pad update (skips the logos and the opening movie, confirms, advances), a right click Circle (back). Off while a menu or screen hook polled in the last 150 ms (that hook alone has the pointer, so no click acts twice), off for a press on a drawn legend entry, and off while the game judged note input in the last 300 ms: during a song clicks do nothing (`[mouse] other screens: click ignored (a song is being played)`); the pause menu is a menu again. Also off from the moment a song is started: the dance scene's task (`danceMain.c` update `0x5c020`, hook on its first instruction) marks every frame from the loading screen on, so a click or tap in the seconds a song loads, or between its end and the result screen, presses nothing (`... ignored (the dance scene is loading or running)`); a replay (`mnsProcess.c`'s replay branch `0x1945dc`) keeps the fallback, because any button ends a replay |

The button legend makes every action a screen offers reachable without a controller, also on screens whose
items have no pointer layout: Back (Circle) everywhere, Sort (Square) and Difficulty (d-pad left / right) on the
song list, the Triangle / touch pad / OPTIONS / L1 / R1 actions of the costume, config, SOCIAL and COLLECTION
screens. Legend button ids map to pad bits by the pad masks the screens showing them test (`kLegendButtons` in
`ps4_p3d_menu_mouse.c`); ids without a known button (the stick icons) are not pressable. A press on a legend
entry belongs to the legend alone (the list or "click anywhere" hook under it does not see it). The SORT menu
that Square opens has its own step hooks (`0x1af029`, `0x1b0743`; Cross applies a sort and leaves the menu
open, Back closes it). Not covered by item hover/click (legend buttons and the fallback only: a tap confirms the
item the game's cursor is on, d-pad legend entries move it): the rows of "Select a character" when it has more than
8 entries (its first visible entry is not known; a finger's drag moves the cursor; the lists seen in probes had 6),
the accessory lists of COLLECTION's character viewer if they use another caller than its outfit list (not probed),
the pages of a tutorial and the SOCIAL events themselves (message windows and the fallback: a click advances). The
mouse has no input during a song (fingers do, below). On iOS an
Apple Pencil or pointer hovering moves the pointer without pressing, a trackpad or mouse scrolls the wheel and its
secondary button is the right button (`ps4_ios_host.m`); a finger is a finger (next paragraph); a two-finger tap
is not a right click.

**Touch in the game's own menus.** A finger has no hover and its tap is decided when it lifts
(`ps4_game_mouse_host_touch`, the gesture state machine in `core/ps4_game_mouse.c`; the mouse path is unchanged:
hover selects, a press acts on the button-down edge):

- it lifts within 10 layout units of where it went down: a **tap** (the hooks' `pressed`, at the touch point);
- it moves further: a **drag**, never a tap, locked to the axis it started on. Its movement since the point where it
  left the 10-unit circle is reported to the hooks (`drag_dx`, `drag_dy`), so nothing jumps;
- a vertical drag that lifts while moving (speed over its last 100 ms of at least 150 units/s) **coasts**: the
  movement goes on with `v(t) = v0 * 0.998^ms` (UIScrollView's deceleration: about `v0 * 0.5 s` in all) until it is
  slower than 20 units/s, a finger touches again, or the list reaches its end;
- a horizontal drag of 60 units or more that lifts is a **swipe**.

| What | Where | Behaviour under a finger |
| --- | --- | --- |
| Lists of the shared widget with uniform rows (song list, costume and accessory lists, config, CUSTOM) | list hook `0x2005f3` | a vertical drag that started on the rows scrolls the list with the finger: the first visible item changes by `round(finger distance / row pitch)` rows (`p3d_list_scroll`), also while it coasts. The cursor stays on its item (its row moves with the content) until a window edge pushes it; it never selects the row under the finger and never confirms. While the list moves nothing is reported to the menu (the game would play its move sound and restart the song panel's animation on every row; rows, jacket and info follow the list state by themselves); when the scroll ends, or the finger rests for 20 polls, and the cursor is on another item, the widget's own "moved" code is returned once: move sound, preview, and the config menu's stepping over headers, as after a d-pad move |
| Song list rows between two rows | `0x1b2b88` (a row's y in `xmm1`, draw routine `0x1b2720`), `0x1b2906` (the selection band's y `[rbp-0xbc]` after the game's easing) | the list widget only has whole rows (no fractional scroll position exists in the game); while a finger scrolls, the part of a row it is ahead of the list (at most half a row) is added to the y of the five rows and of the white band, so the content follows the finger pixel by pixel and eases back onto whole rows afterwards (factor 0.6 per frame). Without a scroll both hooks return at once; an unexpected value disables the offset with one `[mouse] ERROR` line |
| Taps on lists | list hook | lists whose selected row shows a preview (song list: jacket, info and preview music; costume and accessory lists: the costume on the dancer): a tap on a row that is not selected only selects it, a tap on the selected row confirms. Reason: a touch list must let the player pick a row to look at / listen to without committing, as the d-pad does; the mouse has hover for that. All other menus: a tap selects and confirms (they are buttons) |
| Song list difficulty | list hook | a swipe to the left presses Right (next difficulty, like turning a page), a swipe to the right Left |
| Menus with their own cursor | step hooks | a tap steps the game's cursor to the row and confirms; a finger going down or dragging moves nothing. "Select a character" with more than 8 entries (its first visible entry is not known): a vertical drag over the list moves the game's cursor one entry per 40 units through the game's own steps |
| Button legend | `0x13fb54` | pressed when the finger goes down (held while it stays down); the finger is then consumed: its lift is no tap for the screen the button opened |
| Every other screen | fallback in `0x1f17e6` | a tap presses Cross when the finger lifts; a drag presses nothing |

**Touch during a song.** Nothing is drawn for touch: the six targets the game draws at the screen's edges are the
buttons, as on the PS Vita (web sources in [THIRD_PARTY_NOTICES.md](../../THIRD_PARTY_NOTICES.md) section 6). The game's note input (`mnsProcess.c`
`0x1942e0`) reads pad 0 through the pad layer: `pressed()` for Down, Cross, Left, Circle, Up and Triangle, `held()` for
the same six (hold notes). While the gameplay marker (`0x194424`) fired in the last 300 ms the pad hook `0x1f17e6`
adds buttons for the fingers (`play_frame` in `ps4_p3d_menu_mouse.c`; the host reports every finger through
`ps4_game_touch_event`, a table of up to 10):

| Finger | Effect |
| --- | --- |
| goes down in the left band (`x < 330`) or the right band (`x >= 630`) | presses the **nearest target** of that band at the next pad update and holds it while it is down (a tap shorter than a frame still presses for one update). Ring centres measured from a capture of a running song (radius 36): Up (107, 87), Left (64, 270), Down (107, 453); Triangle (853, 87), Circle (896, 270), Cross (853, 453). The border between two targets is the line of equal distance (slanted, because Left and Circle sit further out), not a third of the height |
| slides while it holds a note | the button **follows the finger**: when another target is nearer by more than 24 units the old button is released and the new one pressed in the same pad update; inside that margin nothing changes, so a hold note survives a finger that moves a little |
| swipes, anywhere, either thumb (also on a note target, whose note was pressed when the finger went down) | **scratch**, by the game's own swipe rule (next paragraph) |
| goes down between the bands | **scratch** at once; its own movement afterwards is the same scratch |
| goes down on the pause button (top centre, below) | tap: OPTIONS, the game's pause menu (a menu again); long press: the settings menu. Never a note or a scratch |

Scratch. The game takes a scratch from three inputs (`0x1944b9..0x194a5c`): L1 / R1 pressed, but only with its
config option for that on (game flag `0x1620` read through `0x1fa1d0`; off by default, `0xd144a`); a flick of
either stick (`0x199610`); and a swipe on its touch device (`appTouch`, `0x1f7dc0`: the PS Vita's screen, on the
PS4 the controller's touch pad mapped to the 960x540 layout). For a touch it keeps a smoothed position that moves
half way to the touch every frame (`0x4473b0` = 0.5) and takes a swipe when the touch is 10 layout units ahead of it
(`0x4473b4`; that is 20 units within one frame, or 600 units/s kept up), again within the same touch only after the
direction turned by 60 degrees (`0x4473b8`), with 5 frames between two swipes. `play_swipe` applies exactly that rule
to every finger at every pad update. The game's own touch path is not fed, for two reasons found in its code: it
has two touches (the controller's pad), and it indexes its swipe state by a touch's place in the list of active
touches, which closes up when a touch lifts (`0x1f9640`, `0x1f9690`) - with fingers tapping notes, every lift of one
of two fingers would be a swipe of the other. A finger's scratch is delivered as L1 (finger left of the middle) or
R1 pressed for one pad update, and one more hook (`0x1944cd`, the `test al, al` after the option is read) answers the
game's option test true in a frame that carries a finger's scratch, so it does not depend on that option. Notes and
scratch share the game's input word, so a swipe that starts on a target gives both; telling a tap from a swipe
before pressing the note would delay every note and is not done. A fast slide from one target to another is also a
swipe (the same movement); scratches without a ring are not mistakes. With `PS4_MOUSE_DEBUG=1` the gameplay marker
logs every scratch the game itself counted (`[touch] debug: the game counted a scratch (N ...)`, the word at
`+0x42e` of its sequencer object).

Fingers that were already down when the song started, fingers in a letterbox bar and everything with
`[input] mouse = false` press nothing; the pointer fallback is off from the loading screen until the scene is left
(the dance scene marker above). Latency: a touch-down is stamped when the host reports it and the first pad update
that carries its button logs the difference (`[touch] note input (...): N presses, touch to pad update avg X ms,
max Y ms; M scratch(es)`, every 50 presses and when the song pauses or ends; per press with `PS4_MOUSE_DEBUG=1`): it
is at most one pad update period (16.7 ms at 60 updates per second), i.e. the same or the next frame, and a
scratch is in the same pad update as the swipe that made it. Not done: a setting for the bands or the slide
margin, and a scratch direction (the game's swipe also tells up from down for its animation; L1 / R1 only carry
left and right).

**Pause button and the settings-menu gestures.** The game draws no pause control for touch (on the PS4 the
controller's OPTIONS button pauses). While a song is played (the gameplay marker fired in the last 100 ms) and
`[display] pauseButton` is on for the platform (and `[input] mouse` is on), the presenter draws a small
semi-transparent pause button at the top centre of the game image, over the game frame after it is scaled into
the drawable (an ImGui foreground draw list in the settings-menu layer, at the drawable's own pixels, so every
scaling option and window size gets it; ImGui runs while the menu is closed only when something is drawn). It
is hidden in the game's pause menu, the loading and result screens and in menus, and for 400 ms after a tap.
Geometry and hold times are shared constants in `ps4gpu/menu_gesture.h`: drawn 46x30 layout units centred at
(480, 19); hit rectangle `430..530 x 0..50` (the former invisible pause zone), inside the image, clear of the mood
gauge (top left), the Up / Triangle targets and the notes' paths, and never in the side bars of a wide phone (the
scratch areas), so no carve-out is needed. A finger or the mouse's left button on it:

| Gesture | Effect |
| --- | --- |
| lifts on it within 0.8 s | OPTIONS for one pad update: the game opens its own pause menu (`[touch] pause button: tap by ... -> OPTIONS`) |
| stays on it for 0.8 s (`PS4GPU_MENU_HOLD_PAUSE_BUTTON_MS`) | the settings menu opens, no OPTIONS; the label fills with the targets' cyan from 150 ms on |
| leaves the hit rectangle | nothing (cancelled) |

The emblem is a drawn replica of the OPTIONS icon of the game's own button legend (black rounded label with
"OPTIONS" in white, a small white upright button below it with a black outline, a light edge), not the game's
sprite. Evidence for that choice (checkpoint local agent notes (not distributed)): the legend's icons are
sprites of `mainmenu/keyhelp/P3/help_key.spr6` (OPTIONS = sprite 8); in `data.cpk` that file is a CRILAYLA-packed
SPR6 with palettized TGA pages whose sprite 8 is the PS Vita "START" icon; the PS4 set in `ps4.cpk` stores
the page as a GNF texture (BC7, 512x256, tile mode 13, micro-tiled). Loading it at run time would need a CPK
reader for a 7.8 GB archive, CRILAYLA, SPR6, GCN micro-tile detiling and BC7 decoding (or a compressed upload)
plus an ImGui texture path on two platforms; that was not bounded enough, so nothing of the game is loaded.

The settings menu used to open on a three-finger touch, which happened during songs (notes plus scratches), and
on an instant L3+R3 chord. Now: no three-finger gesture; L3+R3 must be held for 1 s
(`PS4GPU_MENU_HOLD_CHORD_MS`; an instant chord does nothing and the game sees L3 / R3 meanwhile; a "Settings"
bar fills at the top from 150 ms); during songs the pause button's long press; outside songs two fingers held
still for 1 s anywhere (`PS4GPU_MENU_HOLD_TWO_FINGER_MS`, each finger's path at most `PS4GPU_MENU_HOLD_SLOP` = 12
layout units; a third finger or a lift cancels; not while note input is judged, where two fingers hold notes; the
same bar shows the progress). The game's menus never use two fingers: the iOS host cancels the menu pointer's
gesture when a second finger lands, so the hold ends in no tap. F1 and the keyboard are unchanged. Gestures only
open the menu (Close, Esc, Circle, F1 or held L3+R3 close it). The two-finger detector and the pause button live in
`ps4_p3d_menu_mouse.c` (they need the song state); without the shadPS4 backend there is no button. Tests: the
fixture's `hold_checks` and `pause_button_checks` (`game_mouse_test.py`).

Mouse click-drag does not scroll (a mouse press acts on the down edge; the wheel scrolls). Not done: a tick sound
per scrolled row, sub-row drawing for lists other than the song list (they step a row at a time under the finger),
horizontal drags on config value controls (tap the left / right half of the control or the legend's d-pad entry),
two-finger tap = back.

Development: `PS4_MOUSE_SCRIPT` replays mouse input at process-uptime milliseconds in layout coordinates through
the same path as window events: `move@T:X,Y`, `click@T:X,Y`, `rclick@T:X,Y`, `down@T`, `up@T`, `wheel@T:N` (positive
= down a list), `leave@T`, and for a finger `tap@T:X,Y`, `tdown@T:X,Y`, `tmove@T:X,Y`, `tup@T` and
`drag@T:X0,Y0:X1,Y1:MS` (down at the first point, a move every 16 ms along the line, lifts at the second point after
MS milliseconds, at full speed: a short MS is a flick); a malformed script exits 2. `PS4_MOUSE_DEBUG=1` logs every list the game updates
(`[mouse] debug list caller=...`) and the legend whenever it changes (`[mouse] debug legend y=520.0: [Square (8)
label 12 x 830.5..889.5] ...`: button, id, label id and layout x extent, the coordinates a script taps); with a development hook file that also hooks the pad query entries
(`0x1f1f00`, `0x1f1fc0`, `0x1f2080` -> `ps4_hook_p3d_debug_pad_{pressed,held,repeat}`) it logs the pad tests of
the current screen, which is how a new menu's input code is found. Test: `python3 tests/runtime/game_mouse_test.py`
(mapping, script, hooks on synthetic guest memory).

`PS4_MENU_FAKE_DEVICE=phone|tablet|portrait` (development only) makes the settings menu on macOS or Linux use the iOS phone or tablet touch layout (a 390 or 820 point tall screen filling the drawable) with touch prompts. `portrait` is a phone held upright (467 x 680 points) in the left part of the window, and `787x1092` a screen of that many points. Unset, the menu is unchanged.

`PS4_MENU_SCRIPT` (development only) replays menu input through the host entry points (`ps4gpu_menu_mouse`, `_wheel`,
`_key`, `_escape`), for probes on a window system that takes no synthetic input. Steps are separated by `;`, times
are milliseconds after the menu or the quit prompt first took input, points are in a 1280x720 frame scaled to the
drawable: `move@T:X,Y`, `click@T:X,Y`, `rclick@T:X,Y`, `tap@T:X,Y` (a finger), `drag@T:X0,Y0:X1,Y1:MS` (a finger),
`wheel@T:N`, `leave@T`, `key@T:NAME` (`up`, `down`, `left`, `right`, `enter`, `space`, `escape`, `tab`, `backspace`,
`q`, `e`). The log shows each step (`[ps4gpu] menu script t=...`); a malformed script exits 2.

iOS uses the same menu (`ps4_settings_menu.m`; it replaced the UIKit settings screen). It lays out in points
(`ps4gpu_menu_set_pixels_per_point`) clear of the side insets, with rows at least 44 pt tall, and takes touches
from the iOS host (a finger drags the list). The on-screen controls are hidden while the menu or the quit prompt
is up (`Ps4GpuMenuHost.input_changed`). What needs UIKit comes as host action rows (`Ps4GpuMenuHost.actions_view`,
`ps4_ios_settings.m`): System page "Import saves" (the folder picker; saves are copied into the save folder) and
"Licenses and credits" (with the app version), DLC page "Choose DLC folder" (a bookmark, next launch) and "Use the
default DLC folder"; the typed folder fields are left out (`no_typed_folders`). While a picker or the licenses page
is shown over the menu, the menu and the game get no input; after it closes the pad stays neutral until every
button is released. The game keeps running behind the menu, as on macOS and Linux (the UIKit screen host-paused
it with `PS4_HOST_PAUSE_MENU`; a pause parks the present thread that draws this menu). iOS has no restart
handler: instead of "Restart now to apply" the note asks the player to close and reopen the app. The iOS simulator preview
(`python3 tools/dev/ios_settings_preview.py --output generated/ios/settings-preview`, `apps/ios/settings_preview/`)
shows the pickers and the licenses page with a stubbed host; the menu's phone and tablet layout is checked with
`PS4_MENU_FAKE_DEVICE` above.

`PS4_PAD_SCRIPT` (development input for probes) takes logical PS4 buttons (`cross ... r3 touchpad`; they bypass
the binding table, so menu navigation scripts keep working whatever the bindings) and raw host inputs
`key.<KeyName>` / `pad.<ControllerInput>` (e.g. `key.Space`, `pad.B`), which go through the binding table exactly
like a physical key or controller (also without a controller connected, and also into a Controls-page capture).
Raw steps log the mapped result: `[pad] mapped buttons 0x0 -> 0x4000 (raw script input held)`. Tests:
`python3 tests/runtime/pad_mapping_test.py` (binding table, capture, saving) and `pad_script_test.py`.
