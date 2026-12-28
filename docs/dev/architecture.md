# Architecture overview

A short map of how the pieces fit. Rationale lives in the numbered records under
[docs/decisions](../decisions/); the work strategy is [strategy.md](strategy.md).

## Pipeline

```
your decrypted dump (eboot.bin, modules, sce_sys)      never tracked, never shipped
        |  tools/ps4_intake.py            validate an extracted folder; encrypted input is refused
        v
PS4Recomp translator (pinned revision + runtime/boot/p3d-boot.patch overlay)
        |  AMD64 -> C, ahead of time; hooks from runtime/boot/<game>-<title>-hooks.json
        v
generated C + host runtime (PS4Recomp runtime + overlay, runtime/modules)
        |  tools/full_boot_build.py       Apple clang, native arm64; no emulator, no JIT
        v
game app  <-- GPU work --> libps4gpu (runtime/gpu) --> shadPS4 video core --> Vulkan (KosmicKrisp) --> Metal
```

Guest AMD64 state and ABI are separate from the host C/ARM64 ABI; guest addresses are never native
pointers without an explicit conversion. Unsupported instructions, imports and dispatch targets stop
the game with a diagnostic.

## Where each part lives

| Part | Path | Notes |
| --- | --- | --- |
| Intake and validation | `tools/ps4_intake.py`, `tools/check_prepared_input.py`, `tools/ps4_game_assets.py` | [game intake](game-intake.md) |
| Translator overlay | `runtime/boot/` | [translator overlay](translator-overlay.md); decision [0002](../decisions/0002-full-macos-before-ios.md) |
| GPU stack | `runtime/gpu/` | shadPS4 video core behind a C interface, patches, shims, settings menu, presenter; see its [README](../../runtime/gpu/README.md) and decisions [0003](../decisions/0003-gcn-compute-renderer.md), [0004](../decisions/0004-shadps4-gpu-spike.md) |
| Runtime modules we own | `runtime/modules/` | libSceFiber |
| Build drivers | `tools/full_boot_build.py`, `tools/build_ps4gpu.py`, `tools/ios_build.py`, `tools/recomp_builder/` (Go) | the Go driver builds the game inside the shipped app |
| Apps | `apps/macos-launcher/`, `apps/ios/` | the game-free Mac app and the iOS bundle metadata; decisions [0005](../decisions/0005-ios-port.md), [0010](../decisions/0010-distribution-without-game-code.md) |
| Packaging | `tools/package_macos_app.py` | [release process](release-process.md) |
| Development-only oracles | `tools/oracle/` | independent execution oracles; never part of a shipped target |
| Cross-save | `server/cross-save/` | [cross-save](cross-save.md) |
| Tests | `tests/runtime/`, `tests/tools/` | [testing](testing.md) |

## Other design records

High frame rate ([0006](../decisions/0006-high-frame-rate.md)), upscaling and graphics options
([0007](../decisions/0007-upscaling-and-graphics-options.md)), iOS memory
([0008](../decisions/0008-ios-without-memory-entitlement.md)) and GPU lockup
([0009](../decisions/0009-iphone-gpu-lockup.md)).
