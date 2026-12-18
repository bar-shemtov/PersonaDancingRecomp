# 0004: Run P3D GPU work through shadPS4's video core (feasibility spike)

Status: accepted (2026-10-11) by the coordinator, with the user's approval of this
path. The spike (steps 1-3) succeeded: one captured P3D submission rendered through
shadPS4's video core on arm64 KosmicKrisp, 99.8%+ pixel-identical to the 0003 path,
about 15x faster per steady frame, and correct where 0003 is not (dialog corner).
Step 4 (runtime integration behind a build option) is the next task. Decision 0003
remains the shipping path until the new path reaches parity on captured frames, then
becomes the development oracle and fallback. Self review, not an independent review.

Update 2026-10-12: `tools/full_boot_build.py` now builds the shadPS4 path by default
(`--gpu-backend shadps4`, `-O2`). The full game plays only on this path (local PRs
0006-0008: boot to gameplay, menus and gameplay at 60 fps); 0003 stays selectable with
`--gpu-backend metal-compute`. Frame-by-frame parity on captured frames is still not recorded.

## Question

Decision 0003 executes GCN work with a hand-written GCN-to-MSL translator and a
compute-shader rasterizer over guest memory. It renders the first P3D UI frames
but costs about 1.2-3 s per flip, and each GCN feature is added by hand. The spike
asks whether shadPS4's GPU stack (Liverpool PM4 processor, shader recompiler to
SPIR-V, Vulkan renderer, GnmDriver/VideoOut) can replace it in our arm64 macOS
runtime, the way `references/bloodborne_pc/gpu` (shadPS4 `b4e7ae7`, behind
`gpu/bbgpu.h`) runs it for native x86-64 code on Windows.

Sources inspected: shadPS4 `c9018ee` (`references/shadPS4`; extracted with
`git archive` into ignored `local/gpu-spike/shadps4-c9018ee`), bloodborne_pc
`e076119` (`gpu/`, vendored shadPS4 `b4e7ae7`), our runtime in
`local/ps4recomp-full/pkg/runtime` (read only). Spike programs and logs are in
`local/gpu-spike/{addr,vkprobe,build,logs}`. Host: Apple M1 Pro, 16 GiB,
macOS 27.0.1, Apple Clang 21.

## Findings

### 1. Address model: identity mapping is impossible; a translation layer is required

Measured on this host (`local/gpu-spike/logs/pagezero_probe.log`, `guard_probe.log`):

- An arm64 executable linked with `-pagezero_size 0x10000` or `0x4000` is killed
  by the kernel at exec (exit 137). The default `__PAGEZERO` is 4 GiB, so guest
  `[0, 4 GiB)` can never be mapped at identical host addresses. P3D needs that
  range: shadPS4 loads `eboot.bin` at `0x400000` (size `0xa40000`), our runtime
  places the image at guest 0, and descriptors live near `0x17a2000`.
- The dyld shared region occupies `0x1_8000_0000`-`0xF_C000_0000`
  (`SHARED_REGION_BASE/SIZE_ARM64`, observed mappings up to `0x1_fa37_c000`).
- A `VM_MEMORY_GUARD` reservation covers `0x10_0000_0000`-`0x70_0000_0000` in a
  plain process; `mmap(MAP_FIXED)` of direct memory at `0x10_0000_0000` fails.
- Only the top PS4 user range (`0xFC_0000_0000`) could be reserved at a fixed address.

So the shadPS4 assumption guest VA == host VA (true for bloodborne_pc on Windows
and for shadPS4 itself) does not hold. Our runtime's model (host = `mem_base` +
guest, one 512 GiB anonymous mapping) must stay, and the vendored GPU code must
translate every guest address it dereferences. iOS is stricter still.

Sites in shadPS4 `c9018ee` that turn a guest address into a host access
(enumerated by grep over `video_core`, `shader_recompiler`, `gnmdriver`,
`videoout`, then read):

| Area | Sites | Notes |
| --- | ---: | --- |
| `amdgpu/pm4_cmds.h` address helpers (`Address<T>()`, index base, `COND_EXEC` bool) | 3 | Fixing these covers ~20 PM4 uses in `liverpool.cpp` |
| `amdgpu/liverpool.cpp` direct uses (DCB/CCB/ACB spans, `INDIRECT_BUFFER`, `DUMP_CONST_RAM`, `WRITE_DATA`, EOP/EOS fences, `WAIT_REG_MEM`, ASC ring read pointer) | ~10 | Spans arrive from submit already translated |
| `gnmdriver.cpp` (submit arrays, ASC `map_addr`, tessellation ring, flip label written into PM4) | ~6 | Not needed if our existing PM4 builders stay (below) |
| Shader code/user data: `regs_shader.h` program code, `fetch_shader.cpp`, `info.h` `ReadUdReg`/`ReadTessConstantBuffer`, `vk_shader_hle.cpp`, `vk_rasterizer.cpp` (inline DMA, constant reads) | ~8 | |
| Buffer/texture upload/download (`MemoryManager::CopySparseMemory`, `TryWriteBacking`, `buffer.h`, `texture_cache.cpp` x4) | ~7 | Mostly behind the `MemoryManager` shim, like bloodborne_pc |
| Page tracking (`page_manager.cpp` protect + fault handler) | 2 | Host fault address -> guest by subtracting `mem_base` |
| SRT walker (`flatten_extended_userdata_pass.cpp`) | rewrite | See section 4 |

Estimated here at about 35-40 edited lines plus a `GuestPtr<T>(VAddr)` / `HostToGuest(void*)`
pair with a bounds check that fails closed (outside the 512 GiB window); the build
(section 4) needed about 160 changed lines in 14 files outside the SRT walker. No host-pointer
import (`VK_EXT_external_memory_host`) is used: buffers and images are uploaded
through staging copies, so Vulkan never sees guest pointers.

Two further host constraints, verified (`alias_probe.log`):

- Host pages are 16 KiB. `mprotect` of a 4 KiB sub-page fails with `EINVAL`, while
  shadPS4 tracks 4 KiB pages (`PM_PAGE_BITS = 12`, `BYTES_PER_PAGE = 4_KB`,
  `CACHING_PAGEBITS = 12`). Either set these to 14 (coarser invalidation) or make
  the protect shim aggregate four tracker pages per host page. Shipping shadPS4
  on macOS avoids this only because it runs under Rosetta with 4 KiB pages.
- GPU-side writes (EOP labels, buffer/image write-back) must not fault on pages
  the tracker protected. `mach_vm_remap(copy=FALSE)` of the whole 512 GiB
  anonymous window gives a shared "backing view": writes through it land on a
  read-only guest page without faulting, pages touched after the remap are shared
  both ways. This maps directly onto `MemoryManager::TryWriteBacking`.

### 2. Integration surface

Needed from shadPS4: `video_core` (Liverpool, rasterizer, buffer/texture/page
caches, presenter, swapchain), `shader_recompiler`, a subset of `common`,
`core/libraries/videoout`, and for EOP/flip events the equeue/IRQ glue. Not needed:
the CPU loader/linker, `core/memory.cpp`/`address_space.cpp`, kernel, fibers,
settings UI, imgui overlays (presenter references them; bloodborne_pc stubs them).

bloodborne_pc shows the shim scale for the identity-mapped x86 case: 2,366 lines
in `gpu/shim/*.cpp|h` top level plus small replacement headers (3,393 total),
and 263 `bbport:` edits across 79 vendored files (many are its own features:
FSR, TAA, co-op). Its shims we would reuse in shape: `core/memory.h` +
`address_space.h` (MemoryManager over the runtime's VMA table), `core/signals.h`
(fault dispatch called first by the runtime's SIGSEGV handler), `libs.h`
(`LIB_FUNCTION` fills an NID table), `sdl_window.h` (a 50-line window shim), and
logging/settings stubs.

Our differences:

- Guest code is AOT C, not native x86, so imports are `shim_*(GuestContext*)`
  functions selected by `pkg/emitter/shims.go`. The runtime already has 125
  `shim_sceGnm*` wrappers that convert arguments with `recomp_guest_to_host`
  and build genuine PM4 packets. shadPS4's Liverpool consumes PM4 including the
  Sony NOP payload markers (`0x6875xxxx`), so the cheapest seam is to keep our PM4
  builders and replace only the consumer: submit, submit-and-flip, compute queue
  (`MapComputeQueue`/`DingDong`), EOP/flip events, VideoOut buffer registration,
  flip and vblank. shadPS4's `gnmdriver.cpp` builders (254 `LIB_FUNCTION`
  registrations) become an optional reference, not a dependency.
- Equeue: our `kernel/equeue` already has `ps4_equeue_post_event`; Liverpool's
  `Platform::IrqC` EOP/compute interrupts and VideoOut flip/vblank events post
  through it. `sceGnmAddEqEvent` is currently a success stub in our runtime and
  becomes real.
- Window: replace `Frontend::WindowSDL` with a shim exposing our Cocoa view's
  `CAMetalLayer` for `VK_EXT_metal_surface` (shadPS4 already defines
  `VK_USE_PLATFORM_METAL_EXT` on Apple).
- Memory events: our libkernel direct/flexible mapping calls notify
  `Rasterizer::MapMemory/UnmapMemory`, as bloodborne_pc's
  `runtime_memory_set_gpu_hooks` does.

Proposed C interface (`ps4gpu.h`, analogous to `bbgpu.h`):

```c
typedef struct {
    uint8_t *guest_base;       /* host address of guest 0 */
    uint8_t *backing_base;     /* write-through alias of the same window */
    uint64_t guest_size;       /* 0x80_0000_0000 */
    void *metal_layer;         /* CAMetalLayer* of the game view */
    const char *serial, *cache_dir;
    uint32_t sdk_version;
    /* runtime callbacks */
    int (*post_event)(uint64_t eq, uint64_t ident, int16_t filter, int64_t data, uint64_t udata);
    uint64_t (*clamp_range)(uint64_t guest_addr, uint64_t size); /* mapped length */
} Ps4GpuConfig;
int  ps4gpu_init(const Ps4GpuConfig *cfg);
int  ps4gpu_submit(uint32_t count, const uint64_t *dcb_addrs, const uint32_t *dcb_bytes,
                   const uint64_t *ccb_addrs, const uint32_t *ccb_bytes);   /* guest addresses */
int  ps4gpu_submit_flip(..., int32_t vo_handle, uint32_t buf_idx, uint32_t flip_mode, int64_t flip_arg);
int  ps4gpu_map_compute_queue(uint32_t pipe, uint32_t queue, uint64_t ring_addr, uint32_t ring_dw,
                              uint64_t read_ptr_addr);
void ps4gpu_ding_dong(uint32_t vqid, uint32_t next_offs_dw);
int  ps4gpu_add_eq_event(uint64_t eq, uint32_t id, uint64_t udata);       /* EOP / compute */
int  ps4gpu_videoout_register_buffers(...); int ps4gpu_videoout_flip(...);
void ps4gpu_memory_mapped(uint64_t guest_addr, uint64_t size);            /* direct/flexible */
void ps4gpu_memory_unmapped(uint64_t guest_addr, uint64_t size);
int  ps4gpu_handle_fault(void *ucontext, void *host_addr);                /* 1 = handled */
```

Every unsupported reached packet/format keeps failing closed through shadPS4's
`UNREACHABLE`/`ASSERT`, which must abort with the guest address instead of
being compiled out.

### 3. Vulkan on arm64 macOS (step 1, measured)

The earlier dependency block was lifted; drivers were built/installed and probed with
`local/gpu-spike/vkprobe/vkprobe2.c` (arm64, loads one ICD directly, Vulkan-Headers 1.4.363,
exits non-zero when a shadPS4 hard requirement is missing). Logs:
`local/gpu-spike/logs/vkprobe2_arm64_{kosmickrisp_af7dd0a,moltenvk_brew142}.log`.

- KosmicKrisp arm64: built from `shadexternals/mesa-kosmickrisp` `af7dd0a` (its Mesa
  submodule `b628375`, the revision the bundled x86_64 driver reports) with the wrapper's meson
  options (tools build, then `--cross-file mesa-aarch64.ini --prefer-static
  -Dmesa-clc=system -Dprecomp-compiler=system -Dspirv-tools=disabled -Dplatforms=macos
  -Dvulkan-drivers=kosmickrisp -Dgallium-drivers= -Dopengl=false -Dzstd=disabled`,
  `MACOSX_DEPLOYMENT_TARGET=26.0`), Homebrew LLVM 23.1.2 and SPIRV-LLVM-Translator 23.1.2, at
  `-j 6` (`local/gpu-spike/build/build_kosmickrisp.sh`; about 2 minutes on the M1 Pro). Result:
  arm64 `libvulkan_kosmickrisp.dylib` (14.6 MB, links only system frameworks).
- Probe, KosmicKrisp arm64: "Mesa 26.3.0-devel (git-b628375fb1)", driver id 28, device API
  1.4.363, conformance 1.4.3.2, 145 device extensions (the same count as the x86_64 build).
  All four required extensions, robustBufferAccess2/robustImageAccess2/nullDescriptor and the
  Vulkan 1.3 features shadPS4 enables are present: hard requirements met. Optional gaps:
  depth_range_unrestricted, custom_border_color, vertex_input_dynamic_state,
  fragment_shader_barycentric, AMD gcn_shader/trinary_minmax; `fillModeNonSolid`,
  `depthBounds`, `shaderFloat64`, 64-bit buffer/shared atomics and
  `extendedDynamicState3ColorWriteMask` are 0. `maxPushConstantsSize` 256,
  `maxUniformBufferRange` 64 KiB.
- Probe, Homebrew MoltenVK 1.4.2 (arm64): API 1.3.357, but `robustBufferAccess2 = 0` and
  `nullDescriptor = 0`, so shadPS4 c9018ee would abort at device creation (its asserts in
  `vk_instance.cpp`). Not usable without changing shadPS4's requirements.
- Formats P3D uses (optimal tiling, both drivers alike): BC1-BC7 (UNORM and SRGB) sampled with
  linear filtering; R8G8B8A8/B8G8R8A8 UNORM/SRGB, A2B10G10R10/A2R10G10B10 UNORM and
  B10G11R11 UFLOAT sampled, color attachment, blend and storage; D32_SFLOAT and
  D32_SFLOAT_S8_UINT depth attachments. Not supported: A2B10G10R10 SNORM/SINT, R32G32B32
  sampling, D16_UNORM_S8 and D24_UNORM_S8 (shadPS4 logs these at device creation).

Choice: KosmicKrisp arm64 (`af7dd0a`), as shadPS4 itself bundles. It is the only measured
arm64 driver that meets shadPS4's hard requirements.

### 4. Build on arm64 (steps 2-3, done)

Everything builds natively for arm64 (`local/gpu-spike/build/ps4gpu/CMakeLists.txt`, Apple
Clang 21, C++23): sirit, `shader_recompiler` (71 TUs + the walker), `video_core` (headless:
no presenter, swapchain, FSR/post-process passes, ImGui, pipeline-cache archive),
the `ps4gpu` C interface and the harnesses. Sources are an edited copy of shadPS4 `c9018ee`
in `local/gpu-spike/port/src`; the complete local diff against the pristine export is
`local/gpu-spike/results/shadps4-c9018ee-ps4gpu.patch` (18 files, +537/-590, of which the SRT
walker rewrite is about 400 lines net; every edit is marked `ps4gpu:`).

Edits by purpose:

- Portable SRT walker (no runtime CPU code generation, project rule). The analysis part of
  `FlattenExtendedUserdataPass` is upstream verbatim; the Xbyak x86-64 generator and the
  SIGSEGV/Zydis patcher are replaced by a bytecode program (`ir/passes/srt.h`) interpreted by
  `ir/passes/srt_walker.cpp` (PushRoot/PushPtr/Copy/Pop with postfix 32-bit expressions;
  shift and bitfield counts use bits [4:0] as GCN does). Guest reads go through the
  translation layer; unreadable or null pointers read as zero and are counted and logged
  (the speculative-read semantics the x86 fault patching implemented); offset shapes the x86
  generator silently skipped now fail with `UNREACHABLE`; malformed programs are rejected.
  Pipeline serialization stores the bytecode instead of x86 code.
- Guest address translation (`local/gpu-spike/port/ps4gpu/guest_memory.h`): `GuestHostPtr`,
  `GuestBackingPtr`, `GuestAddrAs<T>` (integer T keeps the guest address, pointer T returns a
  bounds-checked pointer in the backing view), `HostToGuest`; out-of-window accesses abort
  with the guest address. Applied to: the 19 address helpers in `amdgpu/pm4_cmds.h` (EOP/EOS,
  WRITE_DATA, WAIT_REG_MEM, DMA, MEM_SEMAPHORE, COND_EXEC, indirect buffers with a whole-range
  `Span()`), sized writes in `liverpool.cpp`, shader program/binary-info lookup
  (`regs_shader.h`, `ShaderParams::guest_base` instead of the code pointer), fetch shader
  words, `Info::ReadUdReg`/tessellation constants, `vk_shader_hle.cpp`, clear values and the
  CPU-side Fill/CopyBuffer paths in `vk_rasterizer.cpp`, texture hashing, border colors.
  `MemoryManager` (`CopySparseMemory`, `TryWriteBacking`, `ClampRangeSize`) is a shim over the
  window and the backing view.
- 16 KiB host pages: `PageManager::PM_PAGE_BITS` 12 -> 14; `AddressSpace::Protect` is
  `mprotect` on the guest view (16 KiB aligned, fails closed). A fault unprotects a whole
  16 KiB page while the buffer cache tracks 4 KiB regions, so the fault handler invalidates
  the whole host page instead of 8 bytes (otherwise writes to the page's other 4 KiB regions
  would go unseen). `IsExecuteError` gained an Apple arm64 branch (ESR class).
- Shims (`local/gpu-spike/port/shim`, 730 lines): emulator settings, logging, assert (abort,
  fail closed), Tracy, devtools, ImGui, window description, VideoOut port (labels only),
  kernel clocks, address space/memory/signals, cache storage (disabled), thread naming.

Dependencies (all recorded in `references/SOURCES-added.md`, a local note now summarized in THIRD_PARTY_NOTICES.md section 6): pinned shallow clones of sirit
`fc2b42d`, SPIRV-Headers `2acb319`, Vulkan-Headers `ee3b5ca`, VulkanMemoryAllocator
`f378e7b`, half `1ddada2`; Homebrew boost 1.92, abseil 20260817, robin-map 1.4.1,
magic_enum 0.9.8, fmt 12.2, xxhash 0.8.4, glslang 16.6 (host shaders only),
vulkan-loader 1.4.363. Deviations from shadPS4's pins (Homebrew boost/fmt/magic_enum/glslang/
abseil instead of its submodules) compiled cleanly but are not behavior-verified.

### 4a. Shader recompiler on the captured P3D programs (step 2)

Harness: `local/gpu-spike/port/ps4gpu/sr_harness.cpp`. It walks a captured DCB for
SET_*_REG state, builds `RuntimeInfo` per draw with a copy of shadPS4's `BuildRuntimeInfo`
logic and a KosmicKrisp profile, and compiles each distinct (stage, program, runtime info)
in a forked child (an ASSERT is reported per program). Inputs are read at run time from
ignored captures: attempt 26 no longer exists; `local/p3d/boot/attempt-103/graphics` is the
same first-frame capture (16 `shader-*.bin`, first DCB, user-data dumps; memory = only the
dumped ranges, other reads fail closed), and `local/p3d/replay/dialog-86c` event 0 (full
memory, 73 draws, 4 dispatches).

Results (`local/gpu-spike/results/sr-boot-103`, `sr-replay-86c-e0`):

- Boot capture: all 16 captured VS/PS programs (5 VS, 11 PS; 18 permutations) recompile and
  every SPIR-V module passes `spirv-val --target-env vulkan1.3`. The frame's compute
  shader (`0x1050095600`) is not in that capture's dumps; the harness rejects it with the
  guest address (expected fail-closed result, not a recompiler failure).
- Replay capture: 26 permutations of 22 programs (6 VS, 15 PS, 1 CS) recompile and validate;
  SPIRV-Cross 1.4.363 converts all 26 to MSL, and the runtime Metal compiler accepts all 26
  (`local/gpu-spike/tools/mslcheck`; the offline Metal toolchain is not installed).
- The portable walker runs on 8 programs with nested SRT pointers (44-184 bytecode words).
  `srt_walker_test` (hand-computed expectations: pointer chase with the 48-bit mask, all
  operators, null/unreadable pointers read as zero and counted, seven malformed programs
  rejected) passes.
- Independent descriptor check: `sharp_oracle.cpp` decodes each program itself (GFX7
  encodings; no shadPS4 decoder or IR), evaluates the straight-line scalar prologue (SMRD
  loads from guest memory, SALU) and records the T#/S#/V# every MIMG/MUBUF/MTBUF/S_BUFFER_LOAD
  uses. Against the sharps shadPS4 derived (walker + resource tracking): 149 of 149 checkable
  uses match on the replay capture and 108 of 108 on the boot capture, 0 mismatches,
  2 unverifiable (depend on vector results). Sensitivity check: corrupting the walker's
  output makes the oracle report mismatches in 7 of the 8 walker programs (the eighth,
  `0x1050091000`, reaches a branch before its walker-derived sharps, so the oracle cannot
  see them).
- Semantics versus our MSL translator (0003): not comparable shader-by-shader (0003
  generates compute kernels with its own rasterizer). Compared at the output instead
  (section 5).

### 5. Proof frame (step 3): achieved

`local/gpu-spike/port/ps4gpu/gpu_replay_main.cpp` replays the other agent's capture format
(`ps4-gpu-replay-v1`, read only; their tools were run but not modified) through the
`ps4gpu.h` interface: 512 GiB guest window plus a `mach_vm_remap` backing view, captured
pages placed at their guest addresses, captured register state seeded, the captured DCB
submitted to shadPS4's Liverpool, then the flipped VideoOut buffer read back as the presenter
would display it (A8R8G8B8 buffers are stored as RGBA images and shown through a BGRA view)
and written as PNG. GPU work ran under `tools/with_game_lock.py`.

- Capture `local/p3d/replay/dialog-86c`, events 0-2 (flips 86-88, the "Checking
  downloadable content..." dialog), replayed in one process on KosmicKrisp arm64. PNGs:
  `local/gpu-spike/results/replay/dialog-86c-e{0,1,2}.png`.
- Same-capture comparison with our 0003 runtime path (its replay tool, scanout SHA-256
  matching the capture for all three flips; PNGs in
  `local/gpu-spike/results/replay/runtime0003-png`): 99.82 / 99.82 / 99.91 % of pixels
  identical, MAD 0.15 / 0.15 / 0.04, all differing pixels inside one 100x100 area at the
  dialog's top-left corner. There the 0003 compute rasterizer shows a speckled
  magenta/yellow pattern; shadPS4's path renders clean triangles
  (`results/replay/corner-shadps4-vs-0003.png`). This looks like a 0003 defect, not a shadPS4
  one; it was not investigated further here.
- Comparison with `local/p3d/oracle/shadps4-run-2/frames` (x86 shadPS4 window captures of a
  different run): the best match is `frame-0002-t0008s.png`, the same dialog and text
  (MAD 19). The box there is smaller (dialog open animation) and its blue is less saturated;
  the window capture includes the reference presenter and macOS color management, so this
  is a visual match, not a pixel proof.
- CPU-write tracking: after event 0 the tracker had made the scanout pages read-only; a
  probe write through the guest view faulted once, `ps4gpu_handle_fault` translated it and
  the page manager invalidated the 16 KiB page; later events still matched. The 48-page
  deltas between events did not touch tracked pages, so tracking of real game writes is
  exercised only by the probe.
- Vulkan validation (Homebrew validation layers 1.4.363) on the same replay: 6 shader
  modules declare `UniformAndStorageBuffer16BitAccess` without the feature enabled (shadPS4
  enables only `storageBuffer16BitAccess`; upstream behavior), plus two spike artifacts
  (headless instance without VK_KHR_surface while enabling VK_KHR_swapchain; device
  destroyed with live objects at shutdown). No other errors.

### 6. Performance evidence

Same capture, same machine, one run each (observations, not a benchmark):

| Path | Flip 86 (cold) | Flips 87/88 |
| --- | ---: | ---: |
| 0003 replay (`gpu_ms`, empty pipeline cache) | 6250 ms | 449 / 433 ms |
| shadPS4 path (submit to GPU idle, no pipeline cache) | about 370 ms | 23-30 ms |

The shadPS4 numbers include Liverpool processing, shader recompilation (cold), pipeline
creation and Vulkan execution on KosmicKrisp; the scanout readback for the PNG (about 90 ms)
is excluded. The reference emulator observations from the spike remain (opening movie
about 25 s after launch, 3D scene about 198 s, under Rosetta).

## Recommendation

Go. Steps 1-3 of the earlier plan are done on arm64 with real P3D data:

1. Driver: KosmicKrisp arm64 from the pinned `mesa-kosmickrisp` (MoltenVK 1.4.2 fails
   shadPS4's robustness2 requirements).
2. Shader recompiler: builds on arm64 with the portable SRT walker; all captured programs
   recompile to valid SPIR-V; descriptors independently verified.
3. GPU library with guest translation, 16 KiB tracking and backing view behind `ps4gpu.h`:
   replays a captured submission to a correct frame, about 15 times faster per steady flip
   than 0003 on this capture.

Next (step 4, not started): switch the runtime's submit/flip path to `ps4gpu.h` behind a
build option, keeping 0003 until parity: CAMetalLayer presentation (the spike only reads
back), equeue posting from `on_irq` (EOP, flip, compute), compute queues
(`MapComputeQueue`/`DingDong`), VideoOut flip-label semantics, memory map/unmap hooks, the
runtime's SIGSEGV handler calling `ps4gpu_handle_fault`, and replay of many more captures
(menus, movie, 3D scenes). Estimated effort: 3-5 days as before; the remaining unknowns are
synchronization with our equeue and presentation, not the build.

## Risks

- Driver gaps reached later by P3D (section 3 list; no fillModeNonSolid/depthBounds/
  shaderFloat64/D24S8) and KosmicKrisp maturity (Mesa development snapshot). MoltenVK is not
  a fallback without changing shadPS4's requirements.
- The `UniformAndStorageBuffer16BitAccess` validation error is upstream behavior that
  KosmicKrisp tolerates today.
- 16 KiB tracking: coarser invalidation (more re-uploads) and whole-page invalidation on
  fault; exercised only by one probe so far.
- Liverpool runs asynchronously on its own thread; guest-visible labels are written through
  the backing view and must be ordered with our equeue events, or the game waits forever.
- Dependency versions: Homebrew boost/fmt/magic_enum/abseil/glslang replace shadPS4's
  submodule pins; pin or vendor them before integration.
- Vendored GPL-2.0-or-later subsystem (~69k lines) with local edits (marked `ps4gpu:`);
  rebasing on newer shadPS4 needs the patch re-applied, the SRT walker in particular.
- Shader recompilation to SPIR-V/Metal at run time is GPU code generation (same category as
  0003); no CPU code is generated at run time (the Xbyak walker is gone).
- iOS: KosmicKrisp iOS support and the 512 GiB guest window both still need validation.

## What remains of decision 0003

The MSL translator, tiling/BC decoders and their tests become development
oracles for the shader recompiler and texture paths; the compute rasterizer
remains the fallback until the Vulkan path reaches parity on captured frames.
