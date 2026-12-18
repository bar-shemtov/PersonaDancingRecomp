# Reference assessment

Source inspection on 2026-10-10; no reference builds or game execution were performed.
All four inspected checkouts were clean. Existing build artifacts are historical
evidence only. Paths below are relative to this repository.

## Pinned sources

| Checkout | Upstream | Inspected revision | License evidence |
| --- | --- | --- | --- |
| `references/PS4Recomp` | `wie-project/PS4Recomp` | `63510f6384ba362af89491900f631172483b5eea` | GPLv2 text; runtime GPL-2.0-or-later headers |
| `references/shadPS4` | `shadps4-emu/shadPS4` | `c9018ee9635ee631520c96188c98660c78c1ee53` | GPLv2 text; GPL-2.0-or-later headers |
| `references/bloodborne_pc` | `Supermedo/bloodborne_pc` | `e0761196535bac06e5d5beb1c43da5124a06dd4c` | GPLv2 text; GPL-2.0-or-later declarations |
| `references/ZeldaWWHDRecomp` | `ZeldaWWHDRecomp/ZeldaWWHDRecomp` | `5bd090b223ea105e575dea5639c629f1998f04f2` | MPL-2.0; separate third-party notices |

Reference checkouts stay ignored. Record actual revision again when incorporating
a component. Preserve component-specific licenses; this table is not a blanket
license grant or a chosen project license.

## PS4Recomp: CPU translation candidate

- Loader: `pkg/elfloader/{loader,self,modules}.go`; ELF64/Orbis metadata and
  plaintext SELF reconstruction, not encrypted PKG/SELF decryption.
- Function discovery/decoding: `pkg/disasm/{seed,cfg}.go`; single-function decoding
  is available and better bounded for the first slice than recursive discovery.
- Translation: `pkg/lifter/`; generated functions use explicit `GuestContext`
  rather than executing original AMD64 natively.
- Emission: `pkg/emitter/c_emitter.go`; selected function sets exist. Full
  `EmitAll()` brings a runner/module machinery; dispatch emission can register
  whole-image imports. Some named guest functions become host shims.
- Guest state: `pkg/runtime/core/recomp_context.h`. Full `recomp_runtime.c`
  couples to services and defaults to a 512 GiB virtual reservation.
- Graphics: `pkg/runtime/modules/libSceGnmDriver/ps4_gnm_metal.mm` expects SPIR-V
  at a shader address and can use built-in fallback shaders. This is not an
  established GCN machine-code frontend.
- Correctness concerns include incomplete PF/AF helpers, carry edge cases,
  LOCK handling, and module-index handling in TLS. Review these as the slice grows.
- `go.mod` declares Go 1.27.1; vendored x86 decoder declares 1.26.0. No specific
  1.27-only requirement was identified in inspected slice packages; compatibility
  with installed Go 1.26.6 remains untested.

**Use:** loader/disassembler/lifter with a strict bounded adapter. Avoid the full
runtime/graphics dependency graph for the CPU MVP.

## shadPS4: Orbis and GCN correctness reference

- Loader/linker: `src/core/loader/elf.cpp`, `src/core/module.cpp`,
  `src/core/linker.cpp`, `src/core/loader/symbols_resolver.cpp`.
- TLS/ABI: `src/core/tls.h`, `src/core/libraries/kernel/threads/tcb.cpp`,
  `src/common/{types.h,va_ctx.h}`. Use as guest semantic evidence, not a native
  ARM64 calling-convention bridge.
- GCN frontend/IR: `src/shader_recompiler/` with SPIR-V output. Its
  `ir/passes/flatten_extended_userdata_pass.cpp` uses Xbyak resource walkers;
  non-x86 behavior is unimplemented. `info.h` also assumes host-dereferenceable
  guest pointers.
- CPU entry executes original AMD64; current macOS documentation/workflows
  target x86_64 under Rosetta. Architecture-detection scaffolding is not an
  ARM64/iOS CPU execution implementation.
- No checked-in compatibility/patch evidence for CUSA12636 or CUSA12380 was found.
  A historical generic Persona depth-attachment note does not identify either game.

**Use:** semantic cross-checks and later desktop integration comparison. Its
missing-import zero-return behavior is not appropriate for this project's MVP.

## bloodborne_pc: practical PS4 integration

- `scripts/{prepare,link_modules}.py` prepare plaintext SELF/modules.
- `src/probe.c` maps and directly executes original AMD64 with generated import
  trampolines. This is not an AMD64-to-ARM64 CPU translator.
- `gpu/VENDOR.txt` records vendored shadPS4 provenance and shader backports.
- `gpu/shadps4/{shader_recompiler,video_core}` contains substantial GCN/PM4,
  Vulkan resource/tiling/synchronization implementations.
- The same Xbyak resource-walker and guest-pointer assumptions need replacement
  for native Apple ARM64/no-runtime-CPU-code-generation integration.
- Its HLE often receives host pointers directly; adapt nested pointer structures,
  callbacks, and guest addresses before considering reuse.

**Use:** later PS4 renderer/service implementation evidence. Avoid Bloodborne-only
patch/upscaling assumptions and its native x86 CPU execution foundation.

## ZeldaWWHDRecomp: Apple AOT patterns

- `tools/recomp/recomp.py`: PowerPC-to-C generation, executable hashes, explicit
  target maps. Wrong ISA/format for PS4, useful methodology.
- `runtime/src/platform/{ios_host,ios_input}.mm`, `ios/build.py`: native iOS
  packaging/host patterns; distinguish SDK/platform and signing stages.
- `runtime/src/guest_memory.cpp`: demand-zero memory pattern for 32-bit Wii U
  addresses; not a drop-in PS4 64-bit address implementation.
- `runtime/src/gfx/guest_snapshot_cache.h`: bounded immutable GPU snapshots.
- `tools/verify/README.md`: function-level differential verification approach.
- Its Latte/GX2 shader implementation is not PS4 GCN. Existing iOS artifacts do
  not establish on-device/full-game correctness for this project.

**Use:** thin Apple host, resource-budget and verification patterns. Do not inherit
its iOS minimum or full renderer for the CPU-only MVP.

## Mod Compendium: future game-data reference

Added by the user during M1. Initial targeted source inspection only; no builds
or data extraction performed.

- Checkout: `references/Mod-Compendium`, upstream `tge-was-taken/Mod-Compendium`.
- Inspected revision: `6b0dc2e04c187b3537bf7db9962d5d6f9f1dd584`; checkout clean.
- Root license: GPLv2 text. Assess dependency licenses independently before reuse.
- `Source/ModCompendiumLibrary/ModSystem/Builders/ModCpkModBuilder.cs` contains
  explicit P3D/P5D mod builders; `Configuration/GameConfigs/ModCpkGameConfig.cs`
  provides their separate configurations.
- `ModSystem/Builders/CpkModBuilder.cs` invokes a Windows `cpkmakec.exe`, so it
  is not a drop-in native Apple data tool.
- Compression-profile filenames exist for P3D, P3D JP, and P5D under
  `Source/ModCompendium/Dependencies/Compression/`. Do not assume profile contents
  are applicable to these exact PS4 executable/data versions or copy game-derived
  manifests into this repository.

**Use later:** CPK/mod-overlay conventions and separate game-data configuration.
It does not provide CPU translation or establish iOS runtime compatibility.
