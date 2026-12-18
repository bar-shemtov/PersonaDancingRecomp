# Linux port proposal

**Planning only, reviewed 2026-12-18 at `5b94d0b`.** Target P3D US CUSA12636
01.00 on Linux x86-64. Start with a developer CLI on Nobara 44, KDE Wayland
and AMD RADV. Keep macOS and iOS working. Choose a distribution format after
a complete song, results, save and reload work.

Keep the [AOT pipeline](architecture.md), [executable profile](../../runtime/boot/p3d-cusa12636-hooks.json)
and [translator overlay](translator-overlay.md). Even on an AMD64 host, model
guest registers, imports, stack, TLS and address conversion explicitly. Compile
generated C ahead of time, keep guest memory non-executable and retain the
portable GPU resource walker.

## Evidence and limits

- The read-only Nobara inventory found 4 KiB host pages, KDE Wayland and
  PipeWire. Vulkan enumerated AMD RADV, Intel integrated graphics and a
  software device. Presentation, audio output and controller input are untested.
- GCC/G++, CMake, Ninja, Python and FreeType development files were present.
  Clang, Go and `glslangValidator` were absent. Package checks did not find
  SDL3, Vulkan headers and loader development files, glslang, libunwind, fmt,
  xxHash, Abseil or Boost development packages. Check paths and versions
  before installing anything. Each experiment needs only a subset.
- On macOS, Go 1.27.2 cross-compiled and linked PS4Recomp (`63510f6384ba`
  with the overlay at `822765a`), recomp-builder and bundle-scan as Linux
  x86-64 ELF executables. None ran on Linux. The builder still targets Apple
  platforms. No translated game code was compiled or linked for Linux.

To reproduce the tool check on macOS, [prepare the overlay](translator-overlay.md)
at that revision and run from the project root with Go 1.27.2 installed.

```sh
(
  set -e
  export GOTOOLCHAIN=local GOWORK=off CGO_ENABLED=0 GOOS=linux GOARCH=amd64
  out="$PWD/build/linux-tools"
  mkdir -p "$out"
  (cd tools/recomp_builder && go build -o "$out/" ./cmd/...)
  (cd local/ps4recomp-full && go build -mod=vendor -o "$out/ps4-recomp" ./cmd/ps4-recomp)
  file "$out/bundle-scan" "$out/recomp-builder" "$out/ps4-recomp"
)
```

## First experiment

Start with the memory fixture from milestone 2. It needs only a C compiler
and Linux headers, so it can run before Go or a graphics SDK is available.
Keep the Apple runtime untouched.

1. Map the same synthetic data twice. Write through each view and check
   that the other reads the new bytes.
2. Make the CPU view read-only. In a child process, verify that a direct
   CPU write faults at the protected address. In the parent, write through
   the backing view and verify the CPU view sees the update.
3. Repeat with a write spanning a 16 KiB guest page boundary. Check both
   affected pages and unchanged neighbors. Repeat across a 4 KiB host
   boundary inside one guest page. Record the offsets and affected pages.

Resolve any divergence before connecting the GPU. This fixture tests mapping
and protection. GPU invalidation needs its own check with the tracker active.

## Milestones

### 1. Build and test without game files

Add a Linux dependency report and game-free CI job. Separate source preparation
in `tools/bootstrap.py` from Apple checks for Xcode, Homebrew, Mesa and signing.
Select Go explicitly, respecting the translator's 1.27.1 minimum. Keep the
existing Apple CI check required.

The patched translator's `pkg/cli/cli.go` has non-Darwin link flags, but the
runtime source walk still collects Objective-C and Objective-C++ files. Filter
by target before generating Ninja or compiling directly. In
`tools/full_boot_build.py` preserve `-fno-strict-aliasing -ffp-contract=off`
and select the Linux C++ runtime consistently instead of forcing `-lc++`.

**Pass** when a clean Linux checkout runs translator tests and generates,
compiles, links and executes a synthetic fixture. Compare registers, flags
and memory against independent expectations. Exercise a reached unsupported
import and check its diagnostic. Inspect the build graph for Apple-only
sources, frameworks and paths.

### 2. Verify memory and CPU services

The current runtime uses private anonymous memory and
`ps4gpu_create_backing_view` in [ps4gpu.cpp](../../runtime/gpu/ps4gpu/ps4gpu.cpp)
uses Mach remapping. Evaluate sizing an [anonymous file](https://man7.org/linux/man-pages/man2/memfd_create.2.html)
and creating two [shared mappings](https://man7.org/linux/man-pages/man2/mmap.2.html)
from the outset. Protect the CPU view independently of the writable backing
view. Track 16 KiB guest pages independently of the host page size. Measure
resident memory as the virtual window grows with a fixed set of touched pages.

Audit the overlay's Mach VM helpers, signals, clocks and threading calls.
Exercise the x86-64 `ucontext` path in [ps4_fiber.c](../../runtime/modules/libSceFiber/ps4_fiber.c).

**Pass** when the first experiment succeeds, CPU writes invalidate exactly
the affected guest pages and out-of-window accesses fail. Test unmap/remap,
alias teardown, stack guards and fiber switching. Reject designs that commit
physical memory proportional to the full virtual window.

### 3. Verify graphics independently of boot

Keep shadPS4's PM4 processor, SPIR-V recompiler and Vulkan rasterizer. The
[GPU patch](../../runtime/gpu/shadps4/c9018ee-ps4gpu.patch) has a non-Apple
loader path. Separate Mach services and Metal build requirements from Linux.
Start headless and compare pixel readback from synthetic commands with a
known image.

For presentation, evaluate SDL3 with the system Vulkan loader.
[The window shim](../../runtime/gpu/shim/sdl_window.h) lists Wayland and X11,
but [the host interface](../../runtime/gpu/ps4gpu/ps4gpu.h) currently accepts
a Metal layer or headless operation. Give the host a typed surface interface.
Create a Vulkan-capable SDL window, query [required extensions](https://wiki.libsdl.org/SDL3/SDL_Vulkan_GetInstanceExtensions)
before instance creation and [create the surface](https://wiki.libsdl.org/SDL3/SDL_Vulkan_CreateSurface)
with that instance. Assign one owner to destroy the surface.

**Pass** when readback matches and a Wayland window presents the expected
image across resize, minimize and restore. Log the selected GPU, driver and
unsupported features. Check AMD first and Intel separately. Record software
rendering as a diagnostic. Verify X11 separately before claiming support.

### 4. Link and boot P3D locally

Validate the player's [extracted, decrypted files](game-intake.md), prepared
executable SHA-256, hook instructions and module inventory. Keep generated
sources, logs and builds ignored. Implement reached host services including
case-sensitive path handling, user settings, saves, dialogs and input. Use
isolated test saves and the [single-instance lock](testing.md#isolated-game-probes).

**Pass** when the game reaches the title and interactive menu. Record generation,
compilation, native ELF linkage, entry, first real draw, title and menu separately.
Stop on unsupported operations with the guest address and offending instruction,
import or dispatch target.

### 5. Establish playability

Connect the 48 kHz AudioOut mixer to a device callback, initially through SDL3
on PipeWire. Share a monotonic time origin across vblank and presentation and
account for pauses. Map physical inputs to logical PS4 controls. Exercise
hot-plug, remapping, focus loss and simultaneous holds.

**Pass** after a full song with audible output and physical input, results,
save, relaunch and reload. Compare underruns, frame times and audio-to-judgment
drift over the song and after pause/resume with the same chart at 60 Hz on a
working Apple build. Recheck macOS and iOS after shared changes. Resolve the
[decoder safety issue](agent-handoff.md#recommended-work-in-order) before
shipping a Linux package.

## Later platforms

Use these experiments to identify shared interfaces for memory, timing,
graphics surfaces, input and audio. Linux ARM64 would exercise host ABI and
page-size assumptions. Windows x86-64 needs its own assessment of memory,
threads, paths and tooling. Revisit both after Linux results. Keep P5D
profile work independent.
