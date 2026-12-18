# Local PR 0003 — Genuine P3D AOT execution

- Branch: `feat/p3d-aot-slice`
  (including this record)
- Reviewer: implementing agent, **self-review**
- Date: 2026-10-10

## Scope and acceptance

M2: translate one genuine bounded P3D function ahead of time, execute it on
macOS ARM64 through explicit guest state, and compare multiple fixtures with
independent expected behavior. iPhoneOS linkage and full boot are out of scope.

**Acceptance met for this one function.** It is not general translator coverage
or the iPhoneOS-linked game-code MVP.

## Checkpoints

- `checkpoint-011`: audited subset workspace, bounded generator, minimal guest runtime,
  macOS harness, development-only original-byte oracle, and acceptance criteria.
- `checkpoint-012`: execution status, provenance limits, and M3 handoff documentation.
- This record: whole-branch review and integration decision.

## Verification

| Check / command | Actual result | Limits |
| --- | --- | --- |
| Offline Go 1.26.6 build/vet of copied loader, disassembler, lifter, and driver | Passed; no downloads; reference go.mod unchanged | Selected subset only, not upstream's declared 1.27.1 whole project |
| `go test` driver rejection fixtures and focused unwind/bounds tests | Passed | Synthetic fixtures, not game semantics |
| Generator against pinned ELF | Unwind extent `[0x7790, 0x77bd)`; 11 instructions; no imports/globals | One leaf; gameplay role unknown |
| `tools/run_aot_milestone.py` | 412 ARM64 results matched original AMD64/Rosetta and the mathematical predicate for RAX and flag mask `0xcd5` | This function only; Rosetta is not PS4 hardware |
| Mach-O inspection | ARM64, platform MACOS, retained `_fn_0x7790` | CLI harness, not an app bundle or iPhoneOS binary |
| Negative paths | Bounds, alignment, bad return, and step limit failed visibly with guest RIP | Does not prove general unaligned-memory support |
| `python3 tools/check_foundation.py` | Passed | Static project checks |
| Full `main...HEAD` diff and whitespace check | Both implementation checkpoints reviewed; base unchanged | Self-review |

Evidence paths, hashes, and generator dirty-tree metadata are in
`docs/m2-status.md`. Game-derived C, binaries, and results stayed ignored.
`config.json` remains untracked.

## Findings

1. The generator binary was built before its first checkpoint. Embedded VCS
   metadata reports a dirty tree. Exact source and workspace hashes identify the
   committed generator; that limitation is recorded rather than hidden.
2. The oracle shares fixture-layout declarations, not the lifter or guest runtime.
   Documentation was corrected to say that precisely.
3. The selected runtime implements PF/AF for this leaf. That does not patch the
   upstream runtime's incomplete helpers.
4. A CLI harness is not the later running macOS application milestone.

## Integration decision

**Ready for serial `--no-ff` integration.** Preserve the branch and user
configuration. Next task is a launchable macOS app that runs this same slice.
