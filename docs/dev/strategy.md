# Work strategy

## Current direction

Maintain playable P3D on Apple Silicon macOS and iOS using native ahead-of-time
CPU translation. Preserve the distinction between building, booting, playing
and verifying individual instructions or services. P5D needs an independent
profile. Read the [current review and next tasks](agent-handoff.md), then the
[architecture](architecture.md) and [testing guide](testing.md).

The [Linux proposal](linux-port.md) targets x86-64 with a developer CLI first.
Validate the memory model and Vulkan presentation separately before attempting
full boot. The Apple builds remain the gameplay baseline.

The original slice plan below is historical. [Decision 0002](../decisions/0002-full-macos-before-ios.md)
moved full macOS execution ahead of iOS. The [early boot trap](../../archive/docs/full-macos-status.md)
was superseded by [playable macOS](../reviews/0006-p3d-boot-runtime.md) and the
[iOS port](../reviews/0014-ios-port.md). Use the [build guide](building.md) for
current tools and the [GitHub workflow](git-workflow.md) for integration.

## Original target and success definition

Primary: PS4 Persona 3: Dancing in Moonlight (P3D). Secondary: PS4 Persona 5:
Dancing in Starlight (P5D). Target native Apple ARM64 with guest CPU code translated
ahead of time. macOS is a validation stopgap; iPhoneOS is the MVP build target.

The user selected **real P3D-translated code compiled and linked in an iPhoneOS
ARM64 app** as the first technical MVP. The app must reference that code through
a callable wrapper. Execution and correctness follow as explicit gates; full
game boot is not required for this first link milestone.

## Observed starting state (2026-10-10)

| Input | Title id (base package header) | Base package | DLC |
| --- | --- | --- | --- |
| P3D | `CUSA12636` (US) | about 9.4 GB | several dozen add-on packages |
| P5D | `CUSA12380` (US) | about 9.5 GB | several dozen add-on packages |

Both base headers had valid PKG magic. These observations establish package
identity, not encryption status or an executable's application version. At the
start only packages were present; no extracted `eboot.bin`, ELF, or PRX files.

Host: ARM64 macOS; Xcode 27.1 (27A9269); iPhoneOS and simulator SDK 27.1;
Apple Clang 21.0.0; CMake 4.4.2; Ninja 1.13.2; Python 3.14.7; Go 1.26.6.
These are inspected versions, not project minimum requirements.

## Architecture direction

```text
Local PKG -> offline extraction -> plaintext executable validation
          -> exact game/version profile -> bounded AMD64 slice -> generated C
          -> minimal explicit guest runtime + native wrapper
          -> macOS harness / iPhoneOS app / simulator app
```

Use PS4Recomp's loader/disassembler/lifter as the initial translation candidate,
not its whole-game CLI. It can decode selected functions and expose selected
emission, but the complete emitter can register unrelated imports, replace named
functions with host shims, and emit a full runtime. Verify the selected body is
genuine translated game code.

Use shadPS4 for Orbis/GCN semantic reference, bloodborne_pc for practical PS4
graphics integration, and ZeldaWWHDRecomp for Apple AOT patterns. See
`reference-assessment.md` for limitations and pinned revisions.

Keep a shared implementation with explicit P3D/P5D profiles. Do not assume matching
addresses, imports, binaries, shaders, or DLC identifiers because the games look
similar. No full graphics dependency is required for the first CPU slice.

## Milestones and acceptance

### M0 — Repository foundation

- Root/scoped work instructions, strategy, reference assessment, and Git workflow.
- Reviewed project-local binary-analysis skill and focused project skills.
- Ignore original inputs, generated game material, and local build artifacts.
- Validate documents/skills and complete a local PR record and serial merge.

### M1 — Trustworthy P3D input

- Inventory package metadata and work from a game folder that the user extracted
  and decrypted; the project provides no extraction or decryption tool.
- Keep derived P3D material under `local/p3d/` without modifying the originals.
- Validate SFO identity/application version, executable format/architecture,
  segment ranges/plaintext status, module inventory, and SHA-256 hashes.
- Persist a local preparation manifest and explicit failure reasons. Stop the
  translation stage if plaintext executable bytes cannot be established.
- Inventory P5D; defer its full preparation and DLC integration until P3D works.

**Pass:** a coherent, provenance-checked plaintext P3D executable is available.

### M2 — Genuine bounded CPU slice on macOS

- Choose a nontrivial, understood integer leaf function, initially without imports,
  TLS, constructors, exceptions, nonlocal returns, or GPU use.
- Establish exact CFG/function bounds, instruction budget, inputs/live-outs, and
  required data ranges. Reject incomplete decoding and unresolved control flow.
- Emit real translated C and a local provenance manifest. Use a small runtime
  with explicit guest registers, stack/return slot, memory arena, and fail paths.
- Execute the native wrapper on macOS ARM64 with multiple deterministic fixtures;
  inspect outputs, stack balance, memory effects, and unexpected dispatch.
- Compare with defensible independent expectations. A separate Unicorn/QEMU-derived
  AMD64 oracle is a candidate, not an installed or validated dependency.

**Pass:** the genuine slice executes on macOS with documented results. Do not call
the translator generally correct on the strength of a single function.

### M3 — iPhoneOS-linked MVP

- Compile the same generated C/runtime/wrapper into a minimal native iOS app.
- Reference the slice from app code and inspect linked symbols/load commands.
- Confirm iPhoneOS ARM64 platform, not merely ARM64 simulator architecture.
- Show/record executable identity, selected function bounds, and translation count.
- Document reproducible build commands and separate unsigned/signed stages.

**Link pass (user MVP):** genuine P3D code survives linking in an iPhoneOS ARM64 app.

**Execution gate:** run deterministic fixtures in the simulator and then on hardware
when signing/device access is available. Record each result separately.

### M4+ — From slice to game

1. Expand validated translation and required module/import coverage.
2. Reach startup using real Orbis services, explicit TLS/callbacks/memory semantics.
3. Translate actual GCN shaders and reproduce a real draw on Metal.
4. Reach menus, song loading, and one playable song.
5. Add the independently prepared P5D profile and then DLC mounting/content support.

Before broad iOS integration validate sparse 64-bit guest addressing, working-set
budgets, GPU aliases/synchronization, and lifecycle. The playable-song gate includes
audio-clock fidelity, input-to-judgment latency, frame pacing, and audiovisual drift.

## Initial risks and responses

| Risk | Response |
| --- | --- |
| PKG extraction does not expose plaintext code | Separate extraction and executable validation; explicit input gate |
| PS4Recomp declares Go 1.27.1, installed Go is 1.26.6 | Audit required APIs; select declared toolchain or validated project-owned integration; no silent downloads/downgrades |
| Nominal opcode coverage hides incorrect flags/atomics/FP | Validate real execution effects and independent edge fixtures as semantics expand |
| Static target discovery misses indirect paths | Bound first slice; record closure; unknown targets fail explicitly |
| Large contiguous VM assumptions fail on iOS | Small arena for first slice; separate sparse-memory feasibility later |
| PS4 Metal prototype lacks real GCN frontend | Use real GCN translation as a later independent graphics gate |
| GPU references contain x86-only CPU code generation | Replace resource walkers with portable processing before Apple integration |
| Reference code has distinct licenses | Retain provenance/notices; choose reuse and licensing deliberately |

## Early evidence

[Input validation](../../archive/docs/intake-status.md) covered the main executable
and bundled modules. One encrypted auxiliary module remained blocked.
[The bounded leaf](../../archive/docs/m2-status.md) passed 412 comparisons across
ARM64, original AMD64 and mathematical expectations. These results apply to those
specific inputs and paths.
