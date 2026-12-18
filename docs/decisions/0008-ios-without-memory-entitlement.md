# 0008: iOS without the Increased Memory Limit entitlement

Status: proposed (2026-10-14). Research and implementation by one agent on `feat/ios-no-entitlement`;
not an independent review. Evidence is from macOS probes (Apple Silicon Mac, `tools/boot_probe.py`), the
XNU excerpts and the iOS SDK. The iOS build compiles and links; it was **not** installed or run on a device.

## 1. Question

Can the iOS app run P3D without `com.apple.developer.kernel.increased-memory-limit` (which a free Apple ID
can only add through re-signing tools, and which some users report losing on refresh)? Decision 0005
measured on the iPad Pro (M5): with the entitlement the app gets 12.0 GiB and the 63 GiB "jumbo" address
space, so 2 x 16 GiB fits; without it the app gets 5.0 GiB of memory and neither 2 x 16 GiB nor 2 x 8 GiB of
address space fits, and the app stops with a message. In a 20-minute iPad session the user saw at most
2.7 GB footprint, so memory was not the problem; address space was.

## 2. Evidence

### 2.1 Address space without the entitlement

- `ARM64_MAX_OFFSET_DEVICE_LARGE = SHARED_REGION_BASE_ARM64 + SHARED_REGION_SIZE_ARM64 + 0x20000000 +
  0x138000000` (`references/xnu-12377.121.6-excerpts/osfmk/arm64/sptm/pmap/pmap.c:577-582`), about
  15.5 GiB (`osfmk/vm/vm_map.c:22410`). The shared region starts at 6 GiB (`SHARED_REGION_BASE_ARM64`,
  SDK `mach/shared_region.h`), so it ends near 10.1 GiB on iOS.
- Free address space is therefore two holes: about 4-6 GiB (minus the app binary, dyld and early
  allocations) and about 10.1-15.5 GiB (5.375 GiB, one contiguous run). Total usable is about 7.3 GiB.
  The window and the GPU alias are each one contiguous range.
- Not measured on a device: the actual free runs after UIKit, Metal and KosmicKrisp start, and the
  iPhone Air's numbers without the entitlement (no log has them).

### 2.2 How the game sizes its memory

`fn_0x282490` (generated `code_034.c`, guest `0x2824xx`) computes `total = sceKernelGetDirectMemorySize()`,
reads the GPU pool size from guest data `[0x650dd8]` (2048 MiB; on PS4 Pro it first copies `[0x650de0]` =
2560 MiB into it), allocates the **main pool = total - GPU pool - 1 MiB** (type 0) and maps it at
`0x1600000`. `fn_0x297230` then allocates the **GPU pool** (type 3, `[0x650dd8]` bytes). The four
RIP-relative `lea` instructions at `0x2824cc`, `0x2824d3`, `0x2824e2` and `0x297242` are the only
references to the two values. The executable is CUSA12636 `eboot.elf` SHA-256
`b3946a655dee4f8584c7621e038f667d85545bede4b1a825923ab4e5e4a684b4`.

So `PS4_DIRECT_MEM_SIZE` shrinks only the main pool; the GPU pool stays 2048 MiB unless `[0x650dd8]` is
changed.

### 2.3 What the game touches (vmmap dirty regions, 16 KiB pages)

Build `generated/p3d/gfx-fps-1` (`ps4_app` `0cb59ed5...`), `PS4_RECOMP_MEM=8G PS4_DIRECT_MEM_SIZE=5248M`
(main pool 3199 MiB, GPU pool 2048 MiB), song 53 (DLC "Maze of Life (OP ver.)", addcont35) with scripted
input (`local/p3d/boot/noent-c`, samples in `noent-c-samples/`):

| | at 40 s (menus) | mid-song (90 s) | after the song (380 s) |
| --- | --- | --- | --- |
| main pool: regions with dirty pages | 0-234 MiB, top 0.4 MiB | 0-234 MiB, top 0.4 MiB | same |
| GPU pool: regions with dirty pages | 0-1384 MiB (sparse), top | same | same |
| dirty+swapped in the window | 186 MiB | 205 MiB | 209 MiB |
| `phys_footprint` | 2.0 GB | 2.05-2.09 GB | peak 2348 MB |

The rest of the footprint is GPU memory: one 1.2-1.3 GiB `IOAccelerator (graphics)` area, of which a
512 MiB region is shadPS4's BDA page table (section 2.6) and 128 MiB its stream buffer.

### 2.4 Minimum-memory runs (macOS, `boot_probe.py`)

Build `generated/p3d/noent-1`: `gfx-fps-1` plus this change, rebuilt as the change grew (runs up to
`noent-j`: `ps4_app` `69c3a219...`; `noent-k`/`noent-l`: `a13e5a29...`; final `noent-m`..`noent-p`:
`afe19bba...` and its predecessor `867da9f2...`; project revision `checkpoint-134` plus uncommitted work). Song runs: title, main menu, song 53, costume and partner menu, settings, start, then
all note buttons pressed every 50 ms (`PS4_PAD_SCRIPT`); without input the song is failed after 7 s
(`noent-b`). Costume runs: song 0, main dancer, costume settings, slot 0, the costume list (18 entries
with DLC), eight selections that each mount a DLC costume pack.

| Run | Window / direct memory / GPU pool (main pool) | Budget | Result |
| --- | --- | --- | --- |
| `noent-e` | 1792M / 1537M / 1280M (256M) | - | fails at boot, fail-closed: `[ps4gpu] FATAL guest access rejected: page protect addr=0x6562690000 ... (window 0x70000000 bytes)` |
| `noent-f` | 2048M / 1793M / 1536M (256M) | - | full song cleared (result screen: Good 375, Miss 0), footprint peak 2344 MB |
| `noent-g` | 2048M / 1793M / 1536M (256M) | - | costume screen with DLC: 7 DLC packs mounted, no `FATAL`/`ERROR`, peak 2427 MB |
| `noent-d` | 2304M / 2049M / 1536M (512M), before 2.6 | 7.25 GiB | `FATAL development address-space budget exceeded ... 7.73 GiB in use` during GPU init (exit 3) |
| `noent-h` | 2112M / 1857M / 1536M (320M), chosen by the layout code | 7.25 GiB, run 5.375 | full song cleared, address space peak 6.91 GiB, footprint peak 1869 MB |
| `noent-i` | same, chosen | same | costume screen with DLC: 8 selections, 8 DLC packs mounted, peak 6.91 GiB, footprint 1873 MB |
| `noent-j` | macOS default (512 GiB / 30719M + 2048M) | - | full song cleared, no layout lines, footprint peak 2208 MB |
| `noent-k` | compact, chosen | 7.25 GiB, run 5.375 | full song cleared, peak 6.90 GiB, footprint 1842 MB |
| `noent-l` | compact, chosen | same | costume screen with DLC: 8 selections, 7 DLC packs mounted, peak 7.03 GiB, footprint 2132 MB |
| `noent-m` | compact, chosen (final binary) | same | boots to the main menu |
| `noent-n` | - | 4 GiB | `address-space layout: none fits`, `FATAL no guest address-space layout fits the development budget`, exit 1 |
| `noent-o`/`-p` | default window, `PS4_GPU_POOL_SIZE=1000M` | - | accepted then: guest crash in the allocator (`Signal 11`, RIP `0x262180`); now refused: `FATAL PS4_GPU_POOL_SIZE='1000M'`, exit 2 |

In every run the main pool use stayed at 0-234 MiB plus a little at its top, independent of the pool size,
and the GPU pool use reached about 1350 MiB from the bottom plus its top 24 MiB. 1280 MiB and 1000 MiB are
too small for the GPU pool; 1536 MiB worked everywhere tested, so the override refuses values below it. The main pool was tested at 256 MiB (song and costume
screen) and 320 MiB (the chosen layout, song and costume screen).

### 2.5 The GPU alias

`ps4gpu_create_backing_view` (`runtime/gpu/ps4gpu/ps4gpu.cpp`) remaps the whole window a second time
(`mach_vm_remap`, `VM_FLAGS_ANYWHERE`). It exists because shadPS4's page tracker `mprotect`s pages of the
primary view to catch CPU writes; GPU-side reads and writes must not fault there. The alias is used only
through `Ps4Gpu::GuestBackingPtr` and `GuestAddrAs` (`runtime/gpu/ps4gpu/guest_memory.*`): the page-protect
bounds check, `CopySparseMemory`, `TryWriteBacking` (`runtime/gpu/shim/core/memory_shim.cpp`), and image
hashing/upload in the shadPS4 patch.

- **Sparse alias** (alias only the guest's mapped ranges, per allocation): the GPU reads both pools. The
  command buffers are in the main pool (the failing packet above was at guest `0x17a44c4`), textures and
  vertex data in either. Aliasing every mapped range saves only the unmapped part of the window (about
  250 MiB in the compact layout) and needs a range table in `GuestBackingPtr`. Not worth it now.
- **GPU-pool-only alias**: would save the main pool (320 MiB), but there is no evidence that every
  backing-view access stays in the GPU pool; it would turn into fail-closed aborts on device. Not done.
- **Prefix alias** (alias `[0, extent)`): equals the window once the window is sized tightly.
- Conclusion: the alias stays a full second mapping; the saving comes from a tight window (2 x 2112 MiB).

### 2.6 GPU backend address space

shadPS4's `BufferCache` sizes its BDA page table and fault buffer for a 40-bit guest space
(`ADDRESS_SPACE_BITS = 40`, 4 GiB arena pages, 16 KiB blocks: 2^26 entries x 8 bytes = 512 MiB, zero-filled
at start, so 512 MiB of address space **and** memory). Every guest address the GPU sees is inside the
guest window (fail-closed translation), so the table now covers the window's arena pages only
(`buffer_cache.cpp` in `runtime/gpu/shadps4/c9018ee-ps4gpu.patch`): 1 page (2 MiB) for the compact layout,
4 pages (8 MiB) for 16 GiB, 128 pages (256 MiB) for macOS's 512 GiB window. Shader lookups past the table
read 0 (robust buffer access) and report a fault into a discarded write; resident ranges past the table
stop with an `ASSERT`. Measured: footprint peak 2344-2427 MB before, 1869-1873 MB after.

### 2.7 Development budget

`PS4_ADDRESS_BUDGET_GIB="total[,largest_run]"` (macOS and iOS, development only): the address space in use
is the sum of the task's VM regions except submaps (the shared region) and ranges whose maximum protection
is none (page zero, kernel guards such as macOS's 385 GiB `Guard` area). The layout choice counts the
budget, the guest window and the GPU alias are refused before they are mapped when they would exceed it,
and a monitor thread logs each new peak and stops the process with a `FATAL` line (exit 3) when the
budget is exceeded. `7.25,5.375` models the iOS holes of section 2.1. macOS uses more address space than
iOS for the same work (AppKit, 183 MiB `Apple Color Emoji.ttc`, 0.95 GiB in use before the guest), so a
pass on macOS is conservative for the process total; the device's real free runs are checked at launch.

## 3. Decision

Feasible, with bounded work, as an automatic fallback:

- iOS `prepare_launch` (`modules/libSceVideoOut/ps4_ios_host.m`) tries, in order, 16 GiB, 8 GiB (both with
  5248 MiB direct memory, unchanged; they need the entitlement's large address space) and the **compact**
  layout: window 2112 MiB, direct memory 1857 MiB, GPU pool 1536 MiB (main pool 320 MiB), and 1536 MiB
  of headroom that must be reservable beside the window and the alias. The first layout whose ranges can
  all be reserved at that moment is used and logged (`[ps4-mem] address-space layout '...'`). When none
  fits, the app shows the existing kind of message (no silent fallback). `PS4_RECOMP_MEM` set at launch
  still bypasses the choice.
- The compact layout lowers P3D's GPU pool through `PS4_GPU_POOL_SIZE`, applied by the runtime right after
  the guest image is loaded. It checks the four `lea` instructions and both original values and stops with
  a `FATAL` line for any other executable; it accepts 1536-2048 MiB in 2 MiB steps (it sets both the base
  and the PS4 Pro value).
- The shadPS4 BDA table is sized by the window (all layouts, macOS included).
- macOS without `PS4_ADDRESS_BUDGET_GIB` keeps its 512 GiB window and 32 GiB of direct memory.

Risks: the compact layout's margins are small (GPU pool 1536 MiB vs a measured failure at 1280 MiB;
about 170 MiB of window above the pools for thread stacks and later allocations); songs, scenes and DLC
not covered by the runs above may need more. Failures are fail-closed (a guest allocation or GPU access
`FATAL`), not silent. A PS4 Pro (Neo) setting with the compact layout gets the same 1536 MiB GPU pool
instead of 2560 MiB; untested.

## 4. Implementation (files)

Runtime overlay (`local/ps4recomp-full/pkg/runtime`, reproduced by `runtime/boot/p3d-boot.patch` once
refreshed): `core/ps4_address_layout.{h,c}` (new: layout table, choice, address-space measurement,
budget, monitor), `core/recomp_runtime.c` (budget check before the window mmap, GPU-pool override after
the image load), `kernel/memory/ps4_direct_mem.{h,c}` (`ps4_p3d_gpu_pool_override`),
`modules/libSceGnmDriver/ps4_gpu_shadps4.c` (budget check before the alias),
`modules/libSceVideoOut/ps4_macos_host.m` (layout choice when a budget is set),
`modules/libSceVideoOut/ps4_ios_host.m` (layout choice replaces `window_fits`). The address-space walk
uses `vm_region_recurse_64` because `<mach/mach_vm.h>` is unavailable in the iOS SDK.
Tracked: `runtime/gpu/shadps4/c9018ee-ps4gpu.patch` (BDA table), `tools/boot_tests/address_layout_*`, this
document, `docs/features-roadmap.md`, a pointer in decision 0005.

## 5. Verification

- Game runs: section 2.4 (evidence under the ignored `local/p3d/boot/noent-*`, frames in `noent-*-frames`).
- `tools/boot_tests/address_layout_test.py` (new): the real `ps4_address_layout.c` and `ps4_direct_mem.c`
  with UBSan at -O0/-O2: address space in use grows by a reserved 1 GiB; no budget: the 16 GiB layout is
  chosen and exported; budgets: fits/does not fit, largest run, exceeding exits 3, malformed values exit 2;
  an iOS-like budget chooses compact; a too-small one chooses none; preset values are kept; the GPU pool
  override on a synthesized image (instruction form built by the test, no game bytes): applied, unset,
  ten rejected values, four other-executable cases.
- The other `tools/boot_tests/*_test.py` (2026-10-14): all pass except the overlay check inside
  `integer_flags_test` and `macos_host_test` (the runtime overlay patch was not refreshed on this branch);
  with `--skip-overlay-check` both pass, `macos_host_test` after adding `core/ps4_address_layout.c` to its
  dependency list.
- iOS: `python3 tools/build_ps4gpu.py build-ios`, then `python3 tools/ios_build.py --output
  generated/ios/noent-3 --sdk iphoneos --gpu-backend shadps4 --jobs 6` reached stage `ipa` (`ps4_app`
  `1635fb76...`, platform iOS). Not installed.
- `tools/build_ps4gpu.py check-patch` after `refresh-patch`.

## 6. Device checks (for the user)

1. Build with the entitlement: the log shows `address-space layout '16G'` (unchanged behaviour); play a
   song and open the costume screen; Metal HUD memory should be about 0.5 GB lower than before.
2. The same build re-signed **without** the entitlement: the log shows the facts line (memory, layouts
   tried) and `address-space layout 'compact'`, or the no-fit message. If compact is chosen: boot, menus,
   a full song, the costume screen with DLC, a save, suspend/resume.
3. The `[ps4-mem] address space in use` lines appear only with `PS4_ADDRESS_BUDGET_GIB`; for a device
   measurement, launch once with `PS4_ADDRESS_BUDGET_GIB=15` through `tools/ios_device_run.py --env` to
   log the real peaks (the budget itself then never triggers).
4. iPhone Air with and without the entitlement: the chosen layout and the facts line.

## 7. Open issues

- No device run yet; the free runs after app start on iOS are not known.
- Headroom 1536 MiB is an estimate from macOS (GPU backend and system after the alias: about 0.8-1.0 GiB
  more on macOS, plus 0.95 GiB in use before the guest). On macOS the costume run peaked at 7.03 GiB of a
  7.25 GiB budget; the iOS process should use less, but this is the thinnest margin measured.
- Neo mode with the compact layout, long sessions, every song/stage and every DLC costume are untested.
