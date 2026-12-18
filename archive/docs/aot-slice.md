# Bounded P3D AOT integration

Follow [M2 acceptance](m2-acceptance.md). This increment targets one real P3D
function on macOS ARM64; iPhoneOS linkage is the separate M3 milestone.

## Translator/toolchain audit

Pinned PS4Recomp revision: `63510f6384ba362af89491900f631172483b5eea`.
`tools/prepare_aot_workspace.py` copies only loader/disassembler/lifter sources,
vendored x86 decoder, notices, and the project-owned driver into an ignored fresh
workspace. Original source files are unchanged. The full emitter/CLI/runtime,
graphics/audio dependencies, and shim-forwarding machinery are not included.

The reference declares Go 1.27.1. The **new integration module** declares installed
Go 1.26.6; its vendored `golang.org/x/arch v0.31.0` declares Go 1.26.0. Build and
`go vet` passed for these packages using local toolchain/offline vendoring, as did
focused synthetic unwind/bounds checks and driver rejection checks. This establishes
compatibility for the selected subset, not the complete upstream project.

The workspace records per-file SHA-256 hashes and retains upstream GPL license and
vendored decoder notices. New driver/runtime/oracle files declare GPL-2.0-or-later
for this integration; no blanket license has been imposed on all project material.
Generated game source remains local. Original reference repositories stay intact.

## Selected function

- Source: prepared P3D CUSA12636 1.00 ELF identified in `intake-status.md`.
- Guest bounds: `[0x7790, 0x77bd)`, exactly one recovered unwind extent.
- 45 bytes, 11 instructions, three conditional branches, two return instructions.
- Observed behavior: return whether any of four 64-bit object fields is nonzero,
  in AL; preserve upper RAX bits. No original symbol/gameplay role is established.
- Reads at RDI-relative offsets `0xa0`, `0xb0`, `0xc0`, `0xd0`; no globals, TLS,
  imports, nested pointers, external control targets, or instruction-side writes.
- Do not generalize this behavior or bounds to P5D/other executable versions.

Discovery used 18,262 recovered unwind extents and identified 313 candidates under
a deliberately narrow integer policy. Candidate discovery is not semantic coverage.
Selected emission requires exact unwind bounds, complete independent linear/CFG
instruction correspondence, approved scalar operations, and an explicit fixture
contract. Reached unsupported opcodes/control targets fail before emission.

## Runtime and oracle contracts

The project-owned minimal runtime models explicit AMD64 GPRs/defined flags and a
4 KiB guest arena. RDI is guest offset `0x100`; a correctly aligned guest stack,
return slot, red zone, and sentinel return target are initialized separately from
the host C ABI. Bounds/alignment, return target, and instruction budgets produce
diagnostics with guest RIP. No original guest code is mapped executable.

The public PS4Recomp lifter emits the actual statements. Flag liveness is disabled
so fixture-visible flags are maintained. The minimal runtime supplies all defined
64-bit CMP flags, including parity and auxiliary carry; it does not inherit the
upstream runtime's incomplete PF/AF helpers or imply fixes to the reference.

The development oracle statically links **exact original AMD64 function bytes**
into a separate x86-64 Mach-O executable, then runs it under installed Rosetta.
Its ABI bridge supplies initial RAX and a native RDI arena pointer, captures RAX/
RFLAGS immediately after the original function, and checks native stack balance.
Pointer addresses differ explicitly: this function only compares stored field
values and does not return pointer values. The ARM64 target uses guest offsets.

The oracle does not execute the lifter, guest runtime, or mathematical expected-value
code. It shares generated fixture-layout metadata and declarations, not the guest
behavior model. It is development-only and is never linked into an Apple native app target.
Rosetta is not a hardware PS4 execution oracle; exact platform/undefined-behavior
differences beyond this integer leaf are not resolved by this milestone.

## Reproduce with fresh paths

```sh
python3 tools/prepare_aot_workspace.py --reference references/PS4Recomp --output local/aot-workspace-2
GOTOOLCHAIN=local GOPROXY=off GOSUMDB=off GOWORK=off go -C local/aot-workspace-2 build -mod=vendor -o ../../build/p3d-slice-2 ./cmd/slice
GOTOOLCHAIN=local GOPROXY=off GOSUMDB=off GOWORK=off go -C local/aot-workspace-2 test -mod=vendor ./cmd/slice -count=1
GOTOOLCHAIN=local GOPROXY=off GOSUMDB=off GOWORK=off go -C local/aot-workspace-2 vet -mod=vendor ./pkg/elfloader ./pkg/disasm ./pkg/lifter ./cmd/slice
build/p3d-slice-2 --elf local/p3d/intake-1/elf-v4/eboot.elf --output generated/p3d/m2/slice --start 0x7790 --end 0x77bd --contract any-nonzero-u64-four-fields
python3 tools/run_aot_milestone.py --elf local/p3d/intake-1/elf-v4/eboot.elf --generated generated/p3d/m2/slice --build build/p3d-m2 --evidence local/p3d/m2/results
```

The runner first compares emitted original bytes against the original ELF file
mapping. It builds native ARM64 and oracle x86-64 executables, checks Mach-O
platform/symbols, executes edge/random fixtures, compares both with a mathematical
predicate/defined flag expectation, and checks preservation/negative paths. All
generated sources, byte fixtures, oracle objects, and results remain ignored.

The output manifest and source/workspace hashes identify the concrete generator
settings. Final execution status belongs in the milestone review after the gate
actually passes; the integration/build setup alone does not establish M2 success.
