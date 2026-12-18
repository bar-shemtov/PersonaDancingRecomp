# 0005: iOS port of the recompiled P3D (unsigned IPA for SideStore/AltStore)

Status: proposed (2026-10-13). Self research and first build experiments by the porting agent,
not an independent review. The gate of decision 0002 is met: the macOS game path runs
(`docs/boot-continuation.md`, now `archive/docs/boot-continuation.md`).

Status notes (2026-10-13, later the same day): the shadPS4 backend now compiles, links and packages for
iphoneos with the KosmicKrisp driver bundled (section 10: milestones I1 and I2 for the real backend).
The iOS binaries have not been executed as iOS code: there is no device run, and this Mac refuses ad-hoc
signed iOS code. A development experiment that retags the same binaries as Mac Catalyst renders at 60
flips/s on this Mac (section 10); it found and fixed one defect of the loader-less Vulkan setup and says
nothing about iOS limits. Milestones I0 and I3 onward are open and need the user's device.

Status notes (2026-10-13, first device runs): milestones I0, I3 and I4 are met on an iPad Pro 11-inch (M5)
and the menus of I5 render (section 11). One runtime change was needed for the device: the fiber module
no longer uses ucontext. Statements above and below that say "not executed" or "unverified on device"
describe the state before section 11.

## Goal

P3D (PS4 CUSA12636, the same translated code as the macOS build) as an iPhoneOS arm64 app,
delivered as an unsigned (ad-hoc signed) `.ipa` that the user sideloads with SideStore or
AltStore. Target devices: iPad Pro 11-inch (M5) and iPhone Air. Guest CPU code stays ahead of
time: no JIT, no writable-executable memory. Game data is never inside the IPA or the repository.

## Evidence base

Host: Xcode 27.1, iPhoneOS and iPhoneSimulator SDK 27.1, macOS 27.0. Build used: `generated/p3d/mouse-5`
(project `checkpoint-112`). Sources read: the runtime in `local/ps4recomp-full/pkg/runtime`, `runtime/gpu`,
Mesa `b628375` (`references/mesa-kosmickrisp/externals/mesa`), XNU `xnu-12377.121.6`
(`references/xnu-12377.121.6-excerpts`, recorded in `references/SOURCES-added.md`, a local note now summarized in THIRD_PARTY_NOTICES.md section 6), the iOS SDK headers and
`.tbd` files. Experiments of 2026-10-13 are marked "measured"; community sources are marked as such.
Nothing was run on a device; section 9 has the simulator runs of the Metal-compute backend.

## 1. Address space and memory

### Today (macOS)

- One anonymous mapping, host = `mem_base` + guest: `core/recomp_runtime.c:248-256`, default
  `0x8000000000` (512 GiB), overridable with `PS4_RECOMP_MEM`. No fixed host address, no `__PAGEZERO`
  change (decision 0004 measured that a small `-pagezero_size` is killed at exec on arm64 macOS).
- libps4gpu adds a write-through alias of the whole window (`ps4gpu_create_backing_view`,
  `mach_vm_remap`, `runtime/gpu/ps4gpu/ps4gpu.cpp:688`), so the process needs twice the window in
  virtual address space.
- The 4 GiB / 8 GiB windows in the docs belong to the Metal-compute backend (decision 0003,
  `newBufferWithBytesNoCopy`), not to the default shadPS4 backend.
- Guest layout is the runtime's choice. P3D asks for direct memory with `in=0, flags=0`: the runtime
  reports 32 GiB of direct memory (`kernel/memory/ps4_direct_mem.h:13`, `PS4_DIRECT_MEM_SIZE` overrides),
  so the game maps 30719 MiB at `0x1600000` and 2048 MiB at `0x1000000000`
  (`local/p3d/boot/mouse-s4/launch.log`). The main stack sits at the top of min(32 GiB, window).

### What iOS allows (XNU `xnu-12377.121.6`)

- Default user address space on a device with more than 3 GiB RAM: `ARM64_MAX_OFFSET_DEVICE_LARGE`,
  about 15.5 GiB (`osfmk/arm/pmap/pmap.c:504-511`, comment at `osfmk/vm/vm_map.c:22410`). The zero page
  takes about 4 GiB and the shared region 6-10 GiB, so the largest free run is about 5.5 GiB.
- "Jumbo" map, `MACH_VM_JUMBO_ADDRESS` = `0xFC0000000` (63 GiB): granted at exec to a process that has
  `com.apple.developer.kernel.extended-virtual-addressing`, **or**
  `com.apple.developer.kernel.increased-memory-limit`, or the increased-debugging-memory-limit
  entitlement, or the JIT entitlement (`bsd/kern/kern_exec.c:4172-4175`, `4212-4213`). The free run above
  the shared region is then about 53 GiB.
- The 47-bit map is only for the private `com.apple.kernel.large-file-virtual-addressing`
  (`kern_exec.c:4230-4234`). A 512 GiB window is therefore impossible on iOS in every configuration.
- Low addresses: the zero page still covers the first 4 GiB; `MAP_FIXED` there is not available. The
  runtime does not need it (translation by `mem_base`).
- Jetsam limits are device-tree values (`kern.max_task_pmem`, `kern.entitled_max_task_pmem`,
  `bsd/kern/kern_memorystatus.c:430-467`); they are not in the source. They must be read on the device
  (`os_proc_available_memory()`, the sysctls). Not measured.
- `mprotect` between `PROT_NONE`/read/write and `vm_remap` of anonymous memory need no entitlement;
  only executable mappings are restricted, and the runtime has none (grep for `PROT_EXEC`, `MAP_JIT`,
  `pthread_jit` over the runtime and `runtime/gpu`: no hit).

### Measured: the game fits a compact window

`PS4_RECOMP_MEM=8G PS4_DIRECT_MEM_SIZE=5248M` (the PS4 base value, shadPS4
`ORBIS_KERNEL_TOTAL_MEM`, `references/shadPS4/src/core/libraries/kernel/memory.h:9`) on the unchanged
macOS build `mouse-5`: 200 s through the logos, the movie, the title and into the main menu, 60 flips/s,
no `FATAL`/`ERROR` line. Direct memory maps at `0x1600000` (3199 MiB) and `0xc9800000` (2048 MiB);
window 8 GiB plus 8 GiB backing view; guest allocations sum to 5252 MiB; `phys_footprint` 1.8-2.0 GB,
peak 2134 MB (`local/p3d/boot/ios-compact-8g`, local agent notes (not distributed)).
Not measured: gameplay footprint, and whether 8 GiB is enough for every scene.

### Entitlements through SideStore/AltStore

- The user's signing state (read only): one "Apple Development" identity of a free personal team; two
  expired Xcode-managed profiles for other app IDs.
- Community sources (MeloNX and LiveContainer guides, the GetMoreRam tool, AltStore 2.2 release notes;
  not Apple documentation): a free Apple ID can add **Increased Memory Limit** to an app ID (AltStore
  2.2+, SideStore 0.6+, GetMoreRam or the developer-portal method, then reinstall); **Extended Virtual
  Addressing** needs a paid account. Some users report that a 7-day refresh drops the entitlement.
- Consequence: Increased Memory Limit is the one entitlement the port depends on, because by the XNU
  source it also selects the 63 GiB map. This must be confirmed on the device before anything else.
- Without it: an 8 GiB window plus its alias does not fit 5.5 GiB. The app must detect this at launch
  (the `mmap` of the window or the alias fails), show a screen that names the missing entitlement and how
  to add it, and not start the game. No silent fallback.
  Superseded in part by decision 0008: when 2 x 8 GiB does not fit, the host now tries a compact layout
  that fits the default address space, and shows the message only when that does not fit either.

### Decision

iOS uses a 16 GiB guest window when it and its alias can be mapped, else 8 GiB, with
`PS4_DIRECT_MEM_SIZE=5248M`; both values are set by the iOS host before the guest starts (existing
environment switches; the default 512 GiB stays for macOS). The IPA is ad-hoc signed with an entitlements
file requesting `increased-memory-limit` and `extended-virtual-addressing`, so that a re-signer can keep
what the account allows.

## 2. GPU

- shadPS4's renderer needs (decision 0004, measured on macOS): Vulkan 1.3 features,
  `robustBufferAccess2`, `robustImageAccess2`, `nullDescriptor`, BC1-BC7, `VK_EXT_metal_surface`.
- **MoltenVK** 1.4.2 lacks `robustBufferAccess2` and `nullDescriptor` (decision 0004); using it means
  changing shadPS4's requirements. Not chosen.
- **KosmicKrisp** (Mesa `b628375`): `docs/drivers/kosmickrisp.rst:4-8` says "No iOS support is present as
  of now. However, iOS was taken into consideration during development to support A14 Bionic GPUs and
  upwards"; it needs Metal 4 (iOS 26+). Meson knows only the `macos` platform.
  Measured: with a cross file for `arm64-apple-ios26.0` and a two-file patch (`kk_bo.c`: `vm_remap`,
  `vm_map`, `vm_deallocate` instead of the unsupported `<mach/mach_vm.h>`; `wsi_common_metal_layer.m`:
  `displaySyncEnabled` is macOS only) the driver **compiles and links for iphoneos arm64**
  (`build/ios/kosmickrisp/build-iphoneos/.../libvulkan_kosmickrisp.dylib`, 14.4 MB, `LC_BUILD_VERSION`
  platform IOS, links only system libraries; 3038 dynamic-lookup symbols, the same count as the macOS
  dylib). It has not been executed. The pinned Mesa was exported to `build/ios/kosmickrisp/mesa-b628375`;
  the reference checkout is untouched.
- **iOS Simulator**: the simulator SDK's `Metal.framework/Headers/MTL4*.h` are empty; the KosmicKrisp
  build for `arm64-apple-ios26.0-simulator` stops at `MTL4ArgumentTableDescriptor`. Metal 4 does not
  exist in the simulator, so the shadPS4 path cannot run there.
- **Metal-compute backend** (decision 0003): plain Metal, so it should build for iOS and the simulator,
  but it measured 466 ms per flip and wires whole no-copy buffers. Usable as a boot diagnostic only.

Decision: KosmicKrisp built for iphoneos from the pinned Mesa with a small tracked patch, bundled in
`<App>.app/Frameworks` and loaded directly through `vk_icdGetInstanceProcAddr` (exported by the dylib),
without a Vulkan loader. Reasons: the only driver that meets shadPS4's hard requirements, the same code
path as the playable macOS build, and the build already succeeds. The run-time result on A-series and
M-series iOS GPUs is the largest open risk.

## 3. Faults and page tracking

- Today: `sigaction(SIGSEGV/SIGBUS)` in `recomp_runtime.c:225-229`; the handler first offers the fault
  to `ps4gpu_handle_fault` (16 KiB page tracker, `mprotect` in `runtime/gpu/shim/core/memory_shim.cpp`).
  No Mach exception ports are used.
- iOS without a debugger: BSD signal handlers for own faults work the same way. Unverified on device.
- With a debugger attached, `EXC_BAD_ACCESS` reaches LLDB first. Needed in the debug session:
  `settings set platform.plugin.darwin.ignored-exceptions EXC_BAD_ACCESS` and
  `process handle SIGSEGV SIGBUS -s false -p true`. Without them every tracked write stops the app.
- Fibers used `makecontext`/`swapcontext` (`modules/libSceFiber/ps4_fiber.c`); both are exported by the
  iOS SDK's `libSystem.B.tbd` and the file compiled for iOS, but `getcontext` fails at run time on the
  device. Replaced by a statically assembled AArch64 switch (section 11).

## 4. Platform services

| Area | macOS today | iOS plan |
| --- | --- | --- |
| Host loop | `ps4_macos_host.m`: AppKit on main, guest on a worker | `ps4_ios_host.m`: `UIApplicationMain`, same worker and `main_sync` contract |
| Screen | `ps4_metal_screen.m`: `NSWindow`, `CAMetalLayer` | a `UIView` with a `CAMetalLayer` layer class, full screen, landscape; no window sizes or full-screen toggle |
| Pads | `ps4_pad.m`: GameController plus Cocoa key events | GameController is the same API; keyboard through `GCKeyboard`; the binding table (`core/ps4_input_map`) is unchanged |
| Touch in menus | mouse events to `ps4_game_mouse_host_event` | a tap is a move plus a click at the same view fraction; the hooks in `ps4_p3d_menu_mouse.c` are reused as they are |
| Touch in gameplay | none | on-screen buttons (the six note buttons, scratch, Options) as UIKit views that set logical PS4 buttons, the way `PS4_PAD_SCRIPT` does |
| Settings menu | ImGui, keyboard/mouse/pad | `ps4gpu_menu_mouse` from touches; an on-screen button opens it; window pages hidden; "Restart now" becomes "close and reopen the app" (no re-exec on iOS) |
| Audio | AudioUnit `DefaultOutput`, device clock | AudioUnit `RemoteIO` with `AVAudioSession` (playback category, short IO buffer), interruption and route-change handling, output latency added to the audio clock |
| Video decode | VideoToolbox | same API; compiles unchanged |
| Dialogs | Cocoa alerts (`ps4_dialog.m`, error, IME, save-data dialogs) | `UIAlertController` equivalents, same fail-closed behavior |
| Files | `PS4_APP_DIR`, `~/Library/Application Support/PS4Recomp/...` | the host sets `PS4_APP_DIR`, `PS4_SAVEDATA_DIR`, `PS4_ADDCONT_DIR`, `PS4_CONFIG_PATH` to folders under the app's `Documents`; `UIFileSharingEnabled` and `LSSupportsOpeningDocumentsInPlace` show them in the Files app |
| Lifecycle | none | host pause while the scene is not active: GPU threads parked with their work finished, audio unit stopped, game clock stopped; resume on return (section 12) |

The user copies the extracted `CUSA12636` folder, `guest_image.bin` (the 21 MB guest memory image, game
derived, produced by the build next to the IPA), DLC folders and optionally saves into the app's folder in
Files. A first-launch screen checks for them and names what is missing.

## 5. Build and packaging

- Compile (measured, iphoneos arm64, `-target arm64-apple-ios26.0`): all 98 generated `code_*.c`, `main.c`,
  `dispatch.c`, `guest_modules.c` compile at `-O2` (about 90 s at `-j 3`); 62 of 75 runtime sources compile.
  The 13 blockers: `libproc.h` (`core/ps4_game_mouse.c`, `libSceVideoOut/ps4_videoout.c`), `Cocoa.h`
  (`ps4_error_dialog.m`, `ps4_ime_dialog.m`, `ps4_dialog.m`, `ps4_savedata_dialog.m`, `ps4_pad.m`,
  `ps4_macos_host.m`, `ps4_settings_menu.m`, `ps4_metal_screen.m`), `kAudioUnitSubType_DefaultOutput`
  (`ps4_audioout.c`), `<mach/mach_vm.h>` (`ps4_gnm_metal.mm`, `ps4_gpu_replay.cpp`).
- Link dependencies that exist only for macOS today: `libatrac9.a` (C sources in `3rdparty`), FreeType
  (Homebrew), fmt, xxHash and Abseil hash libraries (Homebrew dylibs used by libps4gpu), the Vulkan loader
  (dropped on iOS). Boost, robin-map and magic_enum are header only. Each needs an iphoneos static build
  from the same pinned version.
- `tools/ios_build.py`, shaped like `tools/full_boot_build.py`: translate, rewrite the generated
  `build.ninja` for the iOS SDK and sources, build, assemble `<App>.app` (Info.plist, launch storyboard not
  required when `UILaunchScreen` is in the plist), ad-hoc sign with the entitlements file, zip
  `Payload/<App>.app` to `generated/ios/<name>/<App>.ipa`.
- Size estimate: executable about 33 MB (the macOS one is 32.8 MB), KosmicKrisp 14.4 MB; an IPA of
  25-30 MB compressed. Game folder about 9.4 GB on the device, outside the IPA.

## 6. Test strategy

| Where | Can prove | Cannot prove |
| --- | --- | --- |
| macOS build with iOS-like settings (`PS4_RECOMP_MEM`, `PS4_DIRECT_MEM_SIZE`) | compact layout, footprint, shared code changes | anything about iOS limits |
| iOS Simulator (arm64) | UIKit host, app launch, file layout, CPU boot up to GPU start, touch UI layout | KosmicKrisp (no Metal 4), address-space and jetsam limits (it is a macOS process), performance |
| iphoneos binary as "Designed for iPad" on this Mac | the real iOS binary with real Metal 4: KosmicKrisp-iOS, rendering, UIKit host | iOS address-space, jetsam, thermal behavior; needs a development-signed build (user action in Xcode). Measured: the ad-hoc signed binary is killed at exec on macOS 27.0, with and without the entitlements (section 10) |
| Scratch copy of the iphoneos app retagged as Mac Catalyst (`vtool -set-build-version maccatalyst`, ad-hoc, no entitlements), started from a shell with `PS4_APP_DIR` and `PS4_GUEST_IMAGE_DIR` | the iOS-compiled code on real Metal 4 without any signing identity: the UIKit host, libps4gpu for iOS, the KosmicKrisp-iOS dylib entered without a loader, RemoteIO audio setup | everything iOS-specific: address-space and jetsam limits, entitlements, sandbox, signals on iOS, touch, device GPUs. The process is an unsandboxed macOS process; the platform tag differs from the shipped binary |
| Device through SideStore, or `xcrun devicectl device install app` after the user signs | everything | - |

## 7. Risks (highest first)

1. KosmicKrisp has no upstream iOS support; our iOS build is unexecuted. A missing Metal 4 feature on
   the device GPU has no quick fallback.
2. The address space depends on Increased Memory Limit reaching the installed app through a free-account
   re-sign, and on that entitlement selecting the 63 GiB map on the installed iOS version.
3. No GPU testing in the simulator: rendering work needs the device or a signed "Designed for iPad" run.
4. Jetsam: 2.0 GB at the menus leaves room on 12 GB devices, but gameplay and Metal memory are unmeasured.
5. Signal-based page tracking under iOS (and under LLDB) is unverified.
6. Audio latency and frame pacing for a rhythm game on a touch screen.
7. Free-account limits: 7-day refresh, three apps, entitlement loss on refresh.
8. Lifecycle: memory warnings (backgrounding during play: section 12).
9. The IPA links GPL-2.0-or-later code (libps4gpu); it is for the user's own devices.

## 8. Milestones

Compilation, linking, execution and gameplay are separate results.

| # | Milestone | Acceptance | Estimate |
| --- | --- | --- | --- |
| I0 | Device probe | a 100-line app on the iPad logs max mappable window, alias, `os_proc_available_memory`, with and without the entitlement | 0.5 day plus one sideload by the user |
| I1 | Compile | every source in the iOS build compiles for iphoneos (today: generated code 100%, runtime 62/75) | 1-2 days |
| I2 | Link | `ps4_app` links for iphoneos with real translated symbols, libps4gpu and its dependencies; `.app` and unsigned IPA exist | 2-3 days |
| I3 | Launch | the app starts on the device, passes the address-space check, finds the game folder | 1 day |
| I4 | Boot to title | logos, movie and title rendered through KosmicKrisp on the device | 2-5 days, dominated by risk 1 |
| I5 | Menus | menus with a controller and with taps | 1-2 days |
| I6 | Gameplay | one song with a controller: audio clock, 60 fps, judgment timing checked | 2-4 days |
| I7 | Touch controls | on-screen buttons, settings menu by touch | 2-3 days |
| I8 | IPA | reproducible IPA, install notes, entitlement instructions | 0.5 day |

## 9. First build results (2026-10-13)

Built with `tools/ios_build.py` (new; it shares the translator and `build.ninja` steps with
`tools/full_boot_build.py`). Runtime changes are platform conditionals in the boot overlay sources
(`core/ps4_mach_vm.h`, `core/ps4_process_start.h`, `core/ps4_ios_alert.h`, the UIKit host
`modules/libSceVideoOut/ps4_ios_host.m`, RemoteIO in `ps4_audioout.c`, iOS branches in the four dialog
modules, whole-file macOS guards on `ps4_macos_host.m` and `ps4_metal_screen.m`).

| Target | Compile | Link | App / IPA | Execution |
| --- | --- | --- | --- | --- |
| iphoneos arm64, metal-compute backend (`generated/ios/dev-1`) | all sources, 0 errors | `ps4_app`: platform IOS, minos 26.0, 19,169 translated `fn_0x...` functions, system libraries only | `P3DRecomp.app`; ad-hoc signed `P3DRecomp.ipa`, 9.7 MB, both kernel entitlements embedded (latest: `generated/ios/dev-2`) | not attempted (no device run) |
| iOS simulator arm64, metal-compute backend (`generated/ios/sim-1`) | all sources | links, platform IOSSIMULATOR | `P3DRecomp.app` | launches on the iPad Pro 11-inch (M5) simulator; the UIKit host starts the guest, the translated entry point runs, FIOS and job threads start, direct memory maps; stops fail-closed at the first GPU submission |
| iphoneos arm64, shadPS4 backend | not attempted at that time; done later, see section 10 | - | - | - |
| KosmicKrisp for iphoneos (`runtime/gpu/kosmickrisp/b628375-ios.patch`) | yes | yes (dylib) | not bundled at that time; see section 10 | not executed |

The simulator stop is in the Metal-compute backend, in two forms (`local/p3d/boot/ios-sim-1`, `ios-sim-2`):
with the compact 16 GiB layout the game's 2 GiB GPU arena crosses 4 GiB and leaves that backend's first
window (`shader address 0x119895600 is outside the guest windows`); with the macOS layout
(`PS4_RECOMP_MEM=0x8000000000`, 32 GiB direct memory) the first GCN compute kernel runs on the simulator's
Metal but reports 65,536 accesses outside the windows for an address that lies inside window B. So the
simulator proves the host, the launch preparation and CPU boot, and no rendering on either backend.

The app's first screen doubles as the milestone I0 probe: without a game folder it shows, and writes to
`Documents/logs/ps4-recomp.log`, the device memory, the memory available to the app and whether two
ranges of 16 GiB or 8 GiB can be reserved (checked in the simulator, `local/p3d/boot/ios-sim-3`; the
simulator's answers say nothing about a device).

macOS after these changes: `tools/full_boot_build.py` builds and a 70 s probe of the new build runs at
60 flips/s without a `FATAL` line (`local/p3d/boot/ios-port-check-1`); generated C, dispatch table, guest image and
`main.c` are identical to `generated/p3d/mouse-5`; the config, save-data, game-mouse, pad, audio-out,
app-content, vblank, AJM and video-decoder suites pass; `build_ps4gpu.py check-patch` passes.

## 10. shadPS4 backend for iphoneos: compile, link and packaging results (2026-10-13)

Commands (both from a clean state of their own outputs; the macOS stage `build/ps4gpu/stage` is not
touched and was byte-identical before and after):

```sh
python3 tools/build_ps4gpu.py build-ios [--kosmickrisp-tools DIR]   # -> build/ps4gpu-ios/stage
python3 tools/ios_build.py --output generated/ios/dev-4 --sdk iphoneos --gpu-backend shadps4
```

| Stage | Result |
| --- | --- |
| Compile, libps4gpu | all 180 CMake steps for `arm64-apple-ios26.0`, 0 errors: the patched shadPS4 c9018ee video core and shader recompiler, sirit, Dear ImGui, `runtime/gpu/ps4gpu` and `shim`. Source changes: `ps4gpu.cpp` declares `mach_vm_remap` on iOS; `vk_platform.cpp` (tracked patch) opens the bundled driver. The presenter and the window shim needed no change: they take a `CAMetalLayer` pointer, which the UIKit host already provides |
| Compile, dependencies | fmt 12.2.0 (`1be298e`), xxHash 0.8.4 (`c87183a`), Abseil 20260817.0 (`2065f4d`) as static iphoneos libraries from the tagged sources (the versions Homebrew provides on macOS); boost, robin-map and magic_enum are header only |
| Compile, KosmicKrisp | Mesa `b628375` export plus `runtime/gpu/kosmickrisp/b628375-ios.patch`, scripted in `build_ps4gpu.py` (`build_kosmickrisp_ios`): the export is checked against pinned Mesa plus the patch, the cross file is generated, the meson options are the macOS ones. Mesa's build-machine compilers were reused from an existing macOS build of the same Mesa (`--kosmickrisp-tools`; the step that builds them when absent was not exercised). A second build from an empty build directory (fresh `meson setup`, 561 steps) gave a byte-identical dylib |
| Compile, runtime | every runtime source compiles with `PS4_GPU_BACKEND_SHADPS4=1` for iphoneos; no further source change was needed |
| Link | `ps4_app`, 33.3 MB, arm64, `LC_BUILD_VERSION` platform IOS, minos 26.0, SDK 27.1; the translated functions plus libps4gpu (102 `ps4gpu_*` symbols); dependencies: 14 system frameworks, libc++, libobjc, libSystem; `LC_RPATH @executable_path/Frameworks` |
| Package | `generated/ios/dev-4/P3DRecomp.app`: `ps4_app`, `Frameworks/libvulkan_kosmickrisp.dylib` (14.4 MB, platform IOS, minos 26.0, system dependencies only), `Info.plist`, `PkgInfo`. Both Mach-O files are ad-hoc signed (the dylib first, then the app with the two kernel entitlements); `codesign --verify --deep --strict` passes. `P3DRecomp.ipa`: 13.6 MB, five files, no game data (`guest_image.bin` is next to it in `sideload-data/`). `ios_build.py` repeats these checks for every Mach-O in the bundle and stores them in `build-provenance.json` (`bundle_mach_o`) |
| Execution as iOS code | none. Direct exec of an ad-hoc signed iphoneos `ps4_app` on this Mac (macOS 27.0) is killed at exec (exit 137), also when signed without entitlements: macOS does not run ad-hoc signed iOS-platform code, so the "Designed for iPad" route needs the user's development signature. No device install was attempted |
| Execution, Mac Catalyst retag (development experiment, not an iOS run) | a scratch copy of the app (the same sources as `dev-4`, linked in `generated/ios/dev-3`) with both Mach-O files retagged to platform MACCATALYST and re-signed ad-hoc without entitlements starts from a shell on this Mac. Without a game folder: the UIKit host shows its first screen (`scene active`). With `PS4_APP_DIR` and `PS4_GUEST_IMAGE_DIR`: 16 GiB guest window, direct memory at `0xc9800000`, `shadPS4 GPU backend ready in 3426 ms (... CAMetalLayer)`, VideoOut buffers 1920x1080, then 60-61 flips/s until the run was stopped at 45 s (2050 flips), no `FATAL` or `ERROR` line (`local/p3d/boot/ios-catalyst-1/launch-2.log`). The picture itself was not inspected. The first run crashed in GPU init with a call through a null pointer (`launch.log`): see below |

Vulkan arrangement as decided in section 2: no loader and no ICD manifest on iOS. `CreateInstance`
opens `<App>.app/Frameworks/libvulkan_kosmickrisp.dylib` by path and initializes the Vulkan-Hpp dispatcher
from the driver's exported `vk_icdGetInstanceProcAddr`; a missing driver or entry point is an assertion,
not a fallback. Consequences:

- There are no layers. `vkEnumerateInstanceLayerProperties` is implemented by the loader, not by the
  driver (`kk_EnumerateInstanceLayerProperties` is an undefined weak entry point, so
  `vk_icdGetInstanceProcAddr` returns null for it), and shadPS4's `GetInstanceLayers` calls it
  unconditionally. Measured in the Catalyst experiment: signal 11 at host address 0, host PC 0, right
  after the GPU label allocation. Fixed in the tracked patch: without that entry point there are no
  layers, and asking for a layer (`PS4GPU_VK_VALIDATION`) is an assertion instead of a silent skip. The
  second run passed instance, device, surface and swapchain creation and rendered.
- `vk_icdNegotiateLoaderICDInterfaceVersion` is not called (Mesa `b628375` does not read the negotiated
  version in the KosmicKrisp or WSI code).
- The driver resolves its Core Graphics symbols by dynamic lookup, which relies on the app having
  loaded CoreGraphics (it links it).

Known gaps that the build does not show: the settings menu's "Restart now" calls `execv`, which an iOS
app may not do (section 4 plans "close and reopen"); a re-signer must sign the nested dylib as well
(not verified with SideStore or AltStore).

The staged iOS library archive is written with `libtool -D`, so an unchanged build restages to the same
hash (checked with two consecutive runs).

macOS after these changes: the macOS CMake tree of libps4gpu rebuilds without errors;
`srt_walker_test`, `perf_overlay_test` and `ps4gpu_seam_test` (which creates the Vulkan instance through the
changed `vk_platform.cpp`) pass; the config, pad-mapping, game-mouse, save-data and app-content suites
pass; `build_ps4gpu.py check-patch` passes. The macOS stage was deliberately not rebuilt, so macOS game
builds keep linking the previous library until `tools/build_ps4gpu.py build` is run again.

## 11. First device runs (2026-10-13, iPad Pro 11-inch (M5))

Signing: the user's free personal team through Xcode, a development profile for the app's bundle id with
Increased Memory Limit (Extended Virtual Addressing is not available to that team and is not needed).
`tools/ios_device_run.py` signs a copy of the built app (nested driver first), installs it with
`devicectl`, launches it, stops it after a set time and fetches `Documents/logs/ps4-recomp.log`; identity,
profile and device come from the command line or an ignored local file. Logs and frame dumps are under the
ignored `local/ios-signing/device-logs/`.

| Run | Build | Result |
| --- | --- | --- |
| I0 | `dev-4` | with the entitlement: 12.0 GiB available to the app, 2 x 16 GiB and 2 x 8 GiB fit. Without it (a copy re-signed without the entitlement): 5.0 GiB, neither fits |
| 1 | `dev-4` | guest bootstrap, job threads start, then `FATAL: libSceFiber: getcontext failed` (`run-1.log`) |
| 2 | `dev-5` (fiber switch) | `shadPS4 GPU backend ready in 1711 ms` (KosmicKrisp on the device GPU, loader-less), VideoOut buffers 1920x1080, 60-61 flips/s from 7.7 s until the run was stopped at 42 s (one second at 51), no `FATAL` (`run-2.log`) |
| 3 | `dev-6` | 100 s, 60-61 flips/s (one second at 59), no `FATAL`; dumped frames show the first screen and the opening movie, so video decoding works on the device (`run-3.log`, 43 frames) |
| 4 | `dev-6` | 190 s, 176 of 186 one-second samples at 59-61 flips/s, ten lower (15-58, between 57 s and 121 s, while screens were being entered; cause not examined), no `FATAL`; dumped frames at 160 s and 185 s show the song list and the costume screen, reached with a DualSense connected to the iPad (`run-4.log`) |

The fix between run 1 and run 2 (`runtime/modules/libSceFiber/ps4_fiber.c`): on AArch64 the host
continuation is switched by file-scope assembly in that C file, `ps4_fiber_host_switch` (x19-x28, x29, x30,
sp, d8-d15; x18 untouched; no pointer authentication, arm64e is a compile error), on the same 2 MiB
guard-paged host stacks as before. It is ahead-of-time code; nothing is generated at run time. macOS uses
the same path; ucontext remains only for non-AArch64 hosts. `tools/boot_tests/fiber_test.py` runs the
fixture on macOS and in the iOS simulator (50 checks, `tools/boot_tests/fiber_README.md`); a 70 s macOS
probe of the same sources runs at 60-61 flips/s without `FATAL` (`local/p3d/boot/ios-fiber-1`).

Also measured by these runs: BSD signal handlers serve the GPU page tracker on iOS without a debugger
(4096 tracked-page faults in run 2, section 3); the RemoteIO session reports 48 kHz, a 5 ms buffer and 11 ms
output latency; the data container's path changes at each install while its contents stay.

Defect found in runs 2-4 and fixed afterwards in `ps4_ios_host.m`: `main()` read the settings before the
host had set `PS4_APP_DIR`, `PS4_CONFIG_PATH`, `PS4_SAVEDATA_DIR` and `PS4_ADDCONT_DIR`, so the settings,
saves and DLC were looked up under `Library/Application Support/PS4Recomp` instead of `Documents`
(section 4). The paths and the log redirection now happen first. Checked in the simulator
(`local/p3d/boot/ios-sim-sim-3`: settings and save root under `Documents`); the build with this change,
`generated/ios/dev-7`, has not run on the device.

Not yet observed on the device: the title screen itself (the dumps go from the opening movie to the song
list), gameplay, audio output by ear, touch input, memory footprint, thermal behavior (backgrounding: section 12).

## 12. Life cycle: the game is paused while the app is not active

Defect (user report, `bg-ps4-recomp.previous.log`): leaving the app ended the game with `Device lost during
submit`, because the GPU command-processor and present threads kept submitting Metal work after the scene
left the foreground, which iOS does not allow.

Decision: the host pauses as soon as the scene resigns active (app switcher, Control Centre, Notification
Centre, home gesture), not only in the background. The game is a frame-locked rhythm game and must not
advance where the player cannot play it, and a pause completed in `sceneWillResignActive` is always
complete before the scene can reach the background. An audio session interruption pauses the same way.

| Part | While paused | Where |
| --- | --- | --- |
| State | reasons (scene, audio interruption, development script) as a bit mask; the first pauses, clearing the last resumes; `ps4_host_pause_set` returns after every part has stopped | overlay `core/ps4_host_pause.{h,c}` |
| Game clock | `CLOCK_UPTIME_RAW` minus all paused time; constant during a pause. The vblank schedule, `sceKernelGetProcessTime(Counter)`, `sceKernelReadTsc` and the guest's monotonic clock read it. Tick n is at `n * period + paused time`: after a pause the next tick is the tick that was due next, nothing is skipped or replayed | `ps4_vblank_clock.h` (arithmetic), `ps4_videoout.c`, `ps4_kernel_sys.c`, `ps4_syscalls.c` |
| GPU | `ps4gpu_pause`: the command processor runs a command that finishes the scheduler (submit and wait for the GPU) and parks; then the present thread waits for its last frame and parks. Queued submissions and flips are kept, callers block as behind a busy GPU. `ps4gpu_resume(offset)` continues the present thread's ticks on the same game clock | `runtime/gpu/ps4gpu/ps4gpu.cpp`, `presenter.cpp` |
| Audio | `AudioOutputUnitStop`; the mixer consumes nothing, `sceAudioOutOutput` blocks without the stall drop, the rings keep their content. In the background the `AVAudioSession` is deactivated; on return it is activated before the unit starts (retry every second while that fails, e.g. during a call) | `ps4_audioout.c`, `ps4_ios_host.m` |
| Guest | not suspended: its threads stop at the next vblank, flip, submit or audio wait. For 150 ms of game time after a pause `sceSystemServiceGetStatus` reports `isSystemUiOverlaid`, which P3D polls every frame (guest `0x295d00`): the PS4 sets it while the system UI covers the game. During a song the game then opens its own pause menu | `ps4_system_service.c` |

macOS sets no reason, so nothing changes there; `PS4_HOST_PAUSE_SCRIPT="<ms>+<ms>[,...]"` pauses for probes.
"Restart now" in the settings menu is not offered on iOS (an app cannot re-execute itself); the menu says
"Close and reopen the app to apply."

Checks (2026-10-13): `tools/boot_tests/vblank_clock_test.py` (pause arithmetic; the vblank loop across a
300 ms pause: no tick during the pause, next tick +1) and `audioout_test.py` (nothing consumed, producer
blocked past the stall bound, stream continuous). macOS probes of `generated/p3d/life-1`: 8 s pause in the
menus, 60-61 flips/s before and after, flip counter continuous (`local/p3d/boot/life-1-a`); 6 s and 3 s
pauses during a song, the game opens its pause menu, first flip 35 ms after the resume
(`life-song-1`, `life-song-2`). iPad Pro (M5), `generated/ios/life-1`, `tools/ios_device_run.py
--background AT+FOR` (launches Settings, then the game again without terminating it):

| Run | State | Result |
| --- | --- | --- |
| `life-1` | main menu, 18.2 s away | same process id, paused in 16.0 ms (GPU 9.0, audio 6.8), 60-61 flips/s after, flip counter 1831, 1884, 1944 on consecutive seconds, no `FATAL` |
| `life-2` | during a song, 11.6 s away | same process id, paused in 11.9 ms, the game's pause menu is open after the return, 60-61 flips/s, flip counter 3328, 3382, 3442, no `FATAL` |

Not exercised on the device: scene inactive without background (app switcher, Control Centre), locking the
device, an audio interruption, a media-services reset, memory warnings. The metal-compute backend
(simulator) has no GPU pause client. The second in which a pause falls shows fewer flips (53-55): the
game needs a few frames to continue; during a song the game's pause menu takes about 0.1 s to open.

## Recommendation

Port the existing shadPS4/KosmicKrisp path, not a new renderer: build KosmicKrisp for iphoneos from the
pinned Mesa, shrink the guest window to 8-16 GiB with PS4-sized direct memory, require the Increased
Memory Limit entitlement and fail visibly without it, replace the AppKit host by a UIKit host with the
same contract, and keep data in the app's Documents folder. Run milestone I0 on the iPad first: it
decides risk 2 in an hour, before the larger build work.
