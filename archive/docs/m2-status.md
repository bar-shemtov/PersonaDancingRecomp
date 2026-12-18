# M2 execution status

Observed on 2026-10-10. **A genuine P3D function was statically translated, compiled,
linked, and executed on macOS ARM64, with matching original-byte and mathematical
fixture results.** Local review/integration completes the stop gate in
[M2 acceptance](m2-acceptance.md).

## Separate results

| Result | Status | Evidence / scope |
| --- | --- | --- |
| Genuine translation | Passed | Public PS4Recomp lifter; actual P3D bytes; no shim substitution |
| Native compilation/linking | Passed | ARM64 Mach-O, macOS platform, retained `_fn_0x7790` symbol |
| Native execution | Passed | 412 fixtures on ARM64; all 11 instructions reached across paths |
| Fixture semantic comparison | Passed | Full RAX and defined/preserved flag mask `0xcd5` match original AMD64 and mathematical expectation |
| Stack/register/memory effects | Passed | Guest return-slot/stack balance, untouched GPRs, unchanged arena; original oracle stack balance |
| Runtime negative paths | Passed | Bounds, alignment, return target, budget: four visible failures with guest RIP |
| Generator rejection paths | Passed | Synthetic unsupported opcode, CALL, indirect dispatch, escaping branch |
| iPhoneOS compile/link MVP | Not attempted | M3 remains the next milestone |
| Full boot/gameplay | Not attempted | One leaf function establishes neither |

## Function identity and dependencies

- P3D CUSA12636 1.00, prepared ELF SHA-256
  `b3946a655dee4f8584c7621e038f667d85545bede4b1a825923ab4e5e4a684b4`.
- Guest extent `[0x7790, 0x77bd)`, ELF file offset `0xb790`, 45 original bytes.
- Function SHA-256: `8da967eb80eec8a5ac255d27d32197105878aef41b887e29a3eafda7f54f64b8`.
- Extent agrees with recovered unwind bounds; complete linear/CFG instruction
  correspondence checked. 11 instructions, three conditional branches, two RETs.
- Four 64-bit field reads; no imports, TLS, globals, nested pointer dereferences,
  external branches, or instruction-side memory writes. Gameplay meaning unknown.
- Architectural behavior: AL reports any-nonzero; upper RAX retained; final CMP
  flags reflect the first nonzero field or final zero comparison. Other GPRs unchanged.

## Checks performed

412 deterministic cases include every field position, all-zero and multi-field
patterns, 64-bit/high-bit/parity edges, multiple initial RAX values, and seeded
random cases. Native AOT, original-byte AMD64/Rosetta, and mathematical expectations
agree. Observed instruction-step counts are 4, 6, 8, and 9; union visit mask `0x7ff`.
Instruction visits support path evidence, not general opcode semantic coverage.

The original-byte oracle is statically linked in a separate x86-64 executable.
There is no executable guest mapping or runtime CPU generation in the ARM64 target.
The oracle uses native pointers deliberately; the AOT wrapper uses guest offset
`0x100`. Results include no pointer-valued returns. Rosetta is an independent
development execution implementation, not physical PS4 hardware or an app dependency.

The runtime rejects unaligned u64 reads instead of claiming general AMD64 unaligned
memory support. Fixture semantic acceptance is limited to this aligned, bounded
integer leaf. Float/SIMD, imports, full ABI/TLS/unwinding, and other functions remain
unvalidated. PF/AF are explicitly implemented and tested here; upstream is unchanged.

The translator subset built/tested/vetted offline with installed Go 1.26.6. The
reference's Go 1.27.1 declaration was not modified. Source/workspace hashes identify
the exact audited subset and driver. Generator embedded VCS metadata reports the
pre-checkpoint base and a dirty tree; that fact is preserved rather than called a
clean-source build. Native execution evidence refers to checkpoint `checkpoint-011`.

## Local artifacts (ignored)

- `generated/p3d/m2/slice/`: real generated C/header, original function bytes,
  instruction/CFG/identity manifest.
- `local/aot-workspace-2/workspace-provenance.json`: dependency/driver hashes/notices.
- `build/p3d-slice-2`: offline generator.
- `build/p3d-m2/p3d-slice-arm64`: executed native harness.
- `build/p3d-m2/p3d-original-x86_64`: development oracle, not shipped.
- `local/p3d/m2/results/`: build/platform evidence, corpus, both outputs,
  `results.json`, and `generation-provenance.json`.

See [integration/reproduction commands](aot-slice.md). No game bytes, generated
game source, executable binaries, or oracle objects are committed.

## Next milestone

M3: link the same validated generated function/runtime/wrapper into an iPhoneOS
ARM64 diagnostic app, verify its actual platform and retained game-code symbol,
then track simulator/device execution separately. Stop after M2 local integration
as requested; do not silently expand this task into M3.
