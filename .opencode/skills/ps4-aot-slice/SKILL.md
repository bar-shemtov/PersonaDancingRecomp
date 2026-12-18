---
name: ps4-aot-slice
description: Select, statically translate, and validate bounded AMD64 functions from a genuine Persona Dancing PS4 executable using explicit guest state. Use for PS4Recomp slice generation, native wrappers, guest ABI fixtures, or CPU translation correctness checks.
---

# Bounded PS4 AOT slice

Read root `AGENTS.md`, `tools/AGENTS.md`, `runtime/AGENTS.md`, and
`docs/dev/strategy.md`. Establish input readiness with the dump-intake workflow.

## Workflow

1. Pin executable SHA-256/version and translator source/settings. Refuse encrypted
   or unsupported input; use genuine game bytes only under ignored paths.
2. Select a nontrivial function with defensible start/end/CFG bounds. Initially
   prefer integer leaf code with no imports, TLS, constructors, exceptions,
   indirect calls, or GPU dependencies. Do not choose a constant-return stub.
3. Inventory actual instructions, branch/call targets, data references, inputs,
   live-outs, and an instruction budget. Decode one function explicitly; extend
   only to a bounded inspected callee closure. Fail on incomplete decoding.
4. Audit the PS4Recomp adapter. Full CLI/runtime generation is not the initial
   slice path. Selected emission can still include whole-image imports or replace
   named guest functions with host shims; verify the actual emitted body.
5. Emit translated C and provenance/data manifests under ignored paths. Fail on
   unsupported reached operations, imports, unknown targets, and lifter errors.
   Recognition-only opcode reports are not semantic coverage.
6. Provide a minimal runtime and stable native wrapper. Explicitly initialize
   guest registers, argument values, stack alignment/red zone/return slot, and
   memory. Guest addresses are not host pointers; original guest code addresses
   identify functions without requiring executable guest mappings.
7. Compile/execute on macOS ARM64. Check multiple nonconstant input vectors,
   return/live-out registers, stack balance, memory effects, and negative paths.
8. Compare defined effects against independent expected behavior or a separate
   development-only AMD64 oracle. Mask undefined flags deliberately. Do not compare
   two copies of the same lifter and call that independent validation.
9. Pass the same generated C/runtime/wrapper to the Apple build workflow.

## Acceptance and output

Report identity, selected guest ranges and dependencies, translated function/
instruction counts, emitted paths, compiler settings, fixtures/effects, oracle
provenance, and unsupported paths. Separately label **generated**, **compiled**,
**linked**, **executed**, and **semantically checked**.

No JIT fallback or runtime native CPU generation in Apple targets. An unknown import
must not be turned into a zero-returning success stub. Toolchain changes are
deliberate: PS4Recomp's declared Go requirement must not trigger silent downloads.
