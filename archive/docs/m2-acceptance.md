# M2 acceptance — genuine P3D AOT execution

Set on 2026-10-10 at the user's request to continue until a milestone is reached.

## Stop gate

Stop only after a genuine, nontrivial bounded P3D function has been:

1. Selected from the pinned prepared P3D 1.00 ELF with defensible function/CFG
   boundaries and documented instruction/data dependencies.
2. Statically translated through an audited PS4Recomp integration; no host shim
   replacement, constant-result stand-in, or runtime native CPU generation.
3. Compiled and linked into a macOS **ARM64** harness through explicit guest state.
4. Executed with multiple meaningful fixtures, including edge cases, observable
   register/memory effects, guest-stack balance, and explicit negative paths.
5. Compared against independent expected behavior. An original-byte x86-64
   executable running under installed Rosetta is a development-only candidate
   oracle; mathematical expectations should additionally check understood outputs.
6. Reviewed honestly, checkpoint-committed, and integrated serially via local PR.

The function must respond nontrivially to its inputs. Compilation/linking alone,
opcode recognition, a shell app, or a zero-returning import does not pass this gate.
Record generation, compilation, linking, execution, and semantic checks separately.

## Boundaries

- Primary source is `local/p3d/intake-1/elf-v4/eboot.elf`, SHA-256
  `b3946a655dee4f8584c7621e038f667d85545bede4b1a825923ab4e5e4a684b4`.
- Prefer an integer leaf with no imports, TLS, nonlocal returns, or global state.
- Keep game-derived C, bytes, manifests, oracle objects, and execution results
  ignored. Preserve the original executable and reference repositories.
- Keep guest AMD64 ABI separate from host C/ARM64 ABI. No executable guest mappings
  or JIT fallback. A development oracle stays out of shipped native targets.
- Audit the translator subset against the installed toolchain explicitly; no
  silent Go download, reference go.mod change, or dependency substitution.
- iPhoneOS linkage is the following M3 gate, not M2. Full boot/gameplay remain later.

## Starting status (at milestone definition)

M1 inputs are ready. No M2 function has yet been selected or translated. Follow
`strategy.md`, `intake-status.md`, and applicable scoped work instructions.

## Result

The execution/fixture gate passed. See [M2 status](m2-status.md) for separate results,
provenance, limits, and artifacts. The task stops after its local review and merge.
