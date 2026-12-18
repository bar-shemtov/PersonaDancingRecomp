# Local PR 0005 — Full P3D macOS translation

- Branch: `feat/full-macos-recomp`
  (including this record)
- Reviewer: implementing agent, **self-review**
- Date: 2026-10-10

## Scope and acceptance

Change priority from slices/iOS to a full P3D executable running on macOS.
Translate reachable code, link it, and launch the real entry point.

**Partial.** Translation and link succeeded. The process starts at `0x21dc40`
and reaches FIOS threads. It is not a running or playable game.

## Changes

- `checkpoint-018`: priority decision in instructions, README, strategy, and ADR 0002.
- Status commit: first full-launch result and the memory blocker.
- This record.

Generated C, the binary, and the local translator copy stay ignored.

## Verification

| Check | Result | Limit |
| --- | --- | --- |
| Go 1.26.6 build of the local translator copy | Produced `build/ps4-recomp` | Reference `go.mod` still declares 1.27.1 and was not edited |
| `analyze` on the prepared ELF | 11,425 functions, no missing opcodes in that pass | Recognition is not semantic proof |
| Full emit with 12 PRXs | 19,251 functions, 1,248,709 instructions, 158 C files | Includes reference runtime shims |
| `ninja -j 4` | Linked `generated/p3d/full/ps4_app` after adding local LibAtrac9 and SPIRV-Cross | Not an iOS binary |
| Launch with the extracted app directory | Entry ran; second 30 GB allocation failed; `ICEBP` at `0xdd1d83`; exit 134 | Not menus, rendering, or gameplay |

## Findings

The reference runtime's direct-memory pool cannot satisfy a second constrained
30 GB reservation. That failure is recorded instead of being replaced with a
success return. 221 unresolved imports remain for later, after this allocation
path is fixed.

## Integration decision

**Ready to merge the priority change and the honest launch result.** The game
is not running. Next work stays on this macOS boot blocker.
