# 0007: Upscaling, anisotropic filtering and anti-aliasing options

Status: accepted (2026-10-15, user): FSR 1 is the upscaler; MetalFX is dropped, not deferred.
Proposed 2026-10-14. Research and first implementation by one agent on
`feat/high-framerate`; not an independent review. macOS probes only; the iOS build compiles and links,
it was not installed or run on a device.

## 1. Question

The user asked for "resolution upscaling using Metal's version of DLSS (MetalFX) as well as changeable
graphics options like anisotropic filtering and anti-aliasing". The game's render size is already a
setting (`[display] renderHeight`, a translator hook; `runtime/gpu/README.md`, "Render resolution"). Until
now the presenter scaled the game frame into the window with a single linear `vkCmdBlitImage`
(`runtime/gpu/ps4gpu/presenter.cpp`).

## 2. Evidence

### 2.1 MetalFX

- SDK on the build Mac: macOS 27.0, iPhoneOS 27.1. `MetalFX.framework/Headers` has `MTLFXSpatialScaler`
  (macOS 13 / iOS 16) and `MTLFXTemporalScaler`; the project's deployment targets are macOS 26.0 and
  iOS 26.0 (`runtime/gpu/CMakeLists.txt`, `tools/build_ps4gpu.py`), so availability is not the problem.
- `MTLFXSpatialScalerDescriptor` has formats, input/output sizes and `colorProcessingMode` only: no
  sharpness control.
- `MTLFXTemporalScaler` needs a depth texture, a per-pixel motion texture and the jitter offset of every
  frame. P3D renders through its own PS4 engine: it produces no motion vectors and does not jitter its
  projection. Supplying them would mean finding the engine's matrices and depth targets per pass and
  rendering a motion-vector pass for animated characters - game changes, not a presenter option.
  **Temporal MetalFX is not feasible** for this game without such work.
- Our Vulkan driver is KosmicKrisp (Mesa `b628375`). It does **not** expose `VK_EXT_metal_objects`
  (the extension that exports a VkImage's `MTLTexture`, the `MTLCommandQueue` and an `MTLSharedEvent`).
  It exposes `VK_EXT_external_memory_metal` with the `MTLHEAP` handle type only
  (`src/kosmickrisp/vulkan/kk_device_memory.c`). Internally a timeline semaphore is an `MTLSharedEvent`
  (`kk_sync.c`: `mtl_new_shared_event`), an image plane holds its `mtl_texture`, a queue its
  `mtl_command_queue` - so the objects exist but are private.
- Consequence: **MetalFX spatial needs a KosmicKrisp patch** (a minimal `VK_EXT_metal_objects`: export
  the frame image's `MTLTexture`, the queue and a timeline semaphore's `MTLSharedEvent`), then a Metal
  command buffer that waits on the frame's semaphore value, encodes the scaler into an exported output
  texture and signals a second value that the present submission waits on. Without the patch the only
  route is two CPU waits per frame (Vulkan fence, then `waitUntilCompleted`) around a separate Metal
  command buffer, which adds latency to a rhythm game. The macOS KosmicKrisp build currently applies no
  patch at all (only iOS has `runtime/gpu/kosmickrisp/b628375-ios.patch`).

### 2.2 FSR 1 in the vendored shadPS4

- shadPS4 `c9018ee` ships `video_core/renderer_vulkan/host_passes/fsr_pass.{h,cpp}`: AMD FidelityFX
  Super Resolution 1 (EASU edge-adaptive upscale, then RCAS sharpening, compute shaders, rgba16f output,
  `Settings{enable, use_rcas, rcas_attenuation = 0.25}`). Its shaders (`fsr.comp` with AMD's
  `ffx_a.h`/`ffx_fsr1.h`, MIT) were already compiled into our build; only `fsr_pass.cpp` was excluded in
  `runtime/gpu/CMakeLists.txt`, and our shims already provide what it references
  (`DebugState.is_using_fsr`, `EmulatorSettings.IsVkHostMarkersEnabled`).
- It runs on Vulkan, so no interop and no extra synchronization. FSR 1 and MetalFX spatial are the same
  class of filter (single-frame, edge-adaptive spatial upscaler); FSR 1 additionally has the RCAS
  sharpness control. A measured quality comparison against MetalFX spatial was not possible without the
  KosmicKrisp patch.

### 2.3 Anisotropic filtering

- shadPS4 creates host samplers in `texture_cache/sampler.cpp` from the guest S# (sampler descriptor):
  anisotropy only when the guest asks for an `Aniso*` filter, clamped to the device limit. The cache key
  is `hash(S#, is_depth)` (`TextureCache::GetSampler`); samplers are pushed per draw, not baked into
  pipelines.
- KosmicKrisp: `samplerAnisotropy = true`, `maxSamplerAnisotropy = 16`; `kk_sampler.c` rounds to the next
  power of two for Metal.
- Safe scope: only samplers that are mipmapped (`mip_filter != None`), linear in both min and mag
  filters, and not used for depth compares. Point-sampled samplers (2D sprites, lookup tables),
  non-mipmapped ones and shadow-compare samplers keep the guest's state.
- Measured in probes: the title, song list, song settings, a song (2D movie background) and the result
  screen create only 5-7 samplers; with 16x, 3 of them qualify (`samplers created 7, anisotropy raised 3`,
  `local/p3d/boot/gfx-fxaa-af16/launch.log`).

### 2.4 Anti-aliasing

- MSAA on the game's render targets would change guest-visible render-target semantics (sample counts of
  images the game also reads, copies and resolves through PM4/compute); shadPS4's texture cache treats
  them as single-sample PS4 images. Not attempted: no evidence it is safe.
- Post-process AA on the presented frame needs nothing from the game: FXAA (one pass, no lookup
  textures) or SMAA (three passes and two precomputed lookup textures). FXAA was chosen for the first
  step.
- Supersampling already exists: `renderHeight` above the window's size. The blit sampled 2x2 texels per
  output pixel, which aliases at ratios above 2; a proper downscale filter (area average in linear light)
  makes supersampling useful.

## 3. Decision

1. Scaling filter `[display] scalingFilter`: 0 = Linear (today's blit, default), 1 = FSR 1. With FSR 1 the
   presenter runs EASU + RCAS when the game frame is smaller than its letterbox rectangle, and an area
   filter in linear light when it is larger (supersampling). `[display] sharpness` 0..10 (default 8) maps to
   RCAS attenuation `(10 - sharpness) * 0.2` stops; 0 skips RCAS. MetalFX spatial is deferred until
   KosmicKrisp exports Metal objects (section 5).
2. Anisotropic filtering `[display] anisotropicFiltering`: 0 (the game's own, default), 2, 4, 8, 16, applied
   at sampler creation to the qualifying samplers of 2.3. The level is part of the sampler cache key, so a
   change applies **live**: every texture picks up a new sampler at its next draw; old samplers age out
   through the existing sampler garbage collection.
3. Anti-aliasing `[display] antiAliasing`: 0 = off (default), 1 = FXAA at the render size, before scaling.
4. All four apply live from the menu and are saved; none has an environment override (probes give each run
   its own `PS4_CONFIG_PATH`).
5. Defaults unchanged. At the defaults the presenter records exactly the previous blit (`DisplayOptions::
   IsDefault()` branch); the new passes are not recorded at all.

Recommended settings per device class (not defaults):

| Device | renderHeight | scalingFilter | sharpness | AF | AA |
| --- | --- | --- | --- | --- | --- |
| M1 Pro Mac, 1440p/4K display | 1080 or 1440 | FSR 1 | 6-8 | 16 | FXAA when renderHeight <= drawable |
| iPad Pro M5 (2420x1668) | 1080 | FSR 1 | 8 | 16 | FXAA |
| iPhone Air (2736x1260) | 720 | FSR 1 | 8 | 8 | FXAA |
| Supersampling (spare GPU) | above the window | FSR 1 (area downscale) | - | 16 | off |

## 4. Implementation and measurements

Files: `runtime/gpu/ps4gpu/display_passes.{h,cpp}` (new: FXAA, resample/downscale and `FsrPass`),
`runtime/gpu/ps4gpu/shaders/{fxaa,resample}.frag` (new, project-written; FXAA after the published FXAA 3.11
quality algorithm), `presenter.{h,cpp}` (branch at the blit, setters, development timing and dumps),
`ps4gpu.h` (`ps4gpu_set_scaling`, `ps4gpu_set_post_aa`, `ps4gpu_set_anisotropy`, four menu fields),
`menu.cpp` (Display page section "Scaling filter / Anisotropic filtering / Anti-aliasing"),
`runtime/gpu/CMakeLists.txt` (FSR pass built, shaders compiled), shadPS4 patch (`sampler.{h,cpp}`,
`texture_cache.cpp`), boot overlay `core/ps4_config.{h,c}` and `ps4_settings_menu.m`, tests
`tools/boot_tests/config_{fixture.c,test.py}`.

Pass order on the present command buffer: frame image -> [FXAA into a per-slot image at render size] ->
[FSR 1 EASU/RCAS to the rectangle size | area downscale | bilinear] drawn into the drawable's letterbox
rectangle. The area downscale samples `ceil(scale)`^2 bilinear taps (2..8 per axis) through an sRGB view of
the (mutable-format) frame image, so filtering happens in linear light.

Development tools (presenter): `PS4GPU_PRESENT_TIMING=1` logs the GPU time between two timestamps around the
scaling step (mean/max over 300 frames, plus sampler counts); `PS4GPU_PRESENT_DUMP_DIR` (+ `_EVERY`) writes the
drawable before overlay and menu as raw BGRA, and with a non-default option also the default blit of the
**same frame** (`...-blit.bgra`), for exact A/B crops.

Measurements, M1 Pro, macOS 27.0, build `generated/p3d/gfx-1`, window clamped to a 1792x1008 drawable
(Metal HUD off). Timestamps bracket the scaling step only; Apple GPUs sample timestamps at encoder
boundaries, so these include encoder switches and are upper bounds of the pass cost.

| Run | Render -> drawable | Path | GPU time mean (max) |
| --- | --- | --- | --- |
| gfx-default | 1920x1080 -> 1792x1008 | blit (default) | 0.14-0.18 ms (0.4-1.0) |
| gfx-fxaa-af16 | 1920x1080 -> 1792x1008 | FXAA + bilinear | 0.42-0.46 ms (0.6-0.9) |
| gfx-fsr720 | 1280x720 -> 1792x1008 | FSR 1 (EASU + RCAS 8) | 0.15-0.18 ms (0.3-0.4) |
| gfx-fsr2160 | 3840x2160 -> 1792x1008 | area downscale, 3x3 taps | 0.64-0.70 ms (1.0-1.5) |
| gfx-fsr2160-tent (first version) | same | 16-tap-per-axis tent, shader decode | 1.6 ms (rejected) |
| gfx-fsr-1 (1x window) | 1920x1080 -> 1280x720 | first tent version | 0.7 ms |

A/B at the same frame (evidence PNGs in `local/p3d/gfx-evidence/`, raw dumps in `local/p3d/gfx-dumps/`):

- `ab-fsr720.png` (song list text, 720p rendered): FSR 1 edges visibly crisper; mean luma gradient of the crop
  5.54 (blit) -> 5.99 (FSR 1).
- `ab-down2160.png` (2160p rendered): diagonal edges of the background art smoother than the bilinear blit;
  10.8 % of pixels differ, max channel difference 70.
- `ab-fxaa.png` (result screen): FXAA changes 4.0 % of pixels (edges only, max difference 111); the game's 2D
  art is already anti-aliased, so the visible effect there is small; 3D geometry edges are where it matters.
- Anisotropic filtering: no 3D stage was reached by the scripted probes (the scripted songs were "OP ver." and
  "MUSIC FES" versions with movie backgrounds), so there is **no visual A/B for AF yet**; evidence is the
  sampler statistics above and an error-free run with 16x.

Not estimated: GPU cost on the M5 iPad and the iPhone Air (no device runs in this task). The passes scale with
drawable pixels; the iPhone at 720p render with FSR 1 to 2736x1260 is about 1.9x the M1 Pro probe's output
pixels.

## 5. Open items

- MetalFX spatial behind a KosmicKrisp `VK_EXT_metal_objects` patch (texture, command queue, shared-event
  export) for macOS and iOS; then a measured comparison with FSR 1. Temporal MetalFX stays out of scope.
- A 3D-stage A/B for anisotropic filtering and FXAA (a probe script that starts a song with a 3D stage).
- SMAA as a second AA mode if FXAA's softening of 2D text is judged too strong.
- Device measurements (iPad Pro M5, iPhone Air) and per-device default recommendations confirmed by play.

## 6. Quality levels for weaker hardware (2026-12-29)

The owner asked for settings that let weak hardware run the games, as Persona 3's PS Vita version does. The levels are in the
[user guide](../user/settings-and-controls.md#picture-quality).

What the Vita version leaves out, from the names in its executable: it has the bright pass, bloom, colour balance, blur,
distortion and a simple depth of field, drawn in a smaller internal buffer. The PS4 version adds a second geometry pass
for lighting buffers, linear depth, tone mapping by luminance, star glare, outlines, SMAA, ghost and motion blur.

What each costs in the PS4 version, by leaving it out (song 16 of Persona 4, 1080p, M1 Pro):

| Part | Share of the GPU time | Setting |
| --- | --- | --- |
| SMAA | about 15% | `gameAntiAliasing` |
| Depth of field, in scenes that use it | about 2.5 ms | `depthOfField` |
| Shadow maps, three of 2048x2048 | about 7% | `fullShadows` (off: 1024x1024) |
| Bloom | - | none: its pass also does the tone mapping, and without it bright floors are blown out |

- The effects are left out where the engine queues them (P3D 0x290570, tests at 0x2905c0, 0x290616, 0x2906b1 and
  0x290716). Clearing SMAA's bit in the engine's word of switches (0x983d50+0x10) instead shows wrong pictures: other shaders go by it.
- Fewer render passes help every level. A pass that ends early stores and loads the whole picture on a tile GPU. The renderer no longer
  splits one at a target that was only cleared, at masks that write depth or stencil only, at skinning, or at draws that write nothing. On the M1 Pro the
  same song went from 10.4-13.8 ms to 8.2-8.4 ms of GPU time.
- iPhone Air, song 16 of Persona 4, two runs of 38 s each (2026-12-29): Low, Medium and High at 60 lost 0 or 1 of about 2,290 frames in every run.
- iPhone Air at High, one run of 38 s per song (2026-12-29), frames lost of about 2,295: P3D songs 101, 110 and 118: 1, 1, 3; P5D songs 201, 210 and 218: 1, 2, 1; P4D songs 1 and 9: 3, 2. The phone reported no heat pressure. Long sessions were not measured.
- Not done: leaving out the second geometry pass, and anything on the CPU's side.
