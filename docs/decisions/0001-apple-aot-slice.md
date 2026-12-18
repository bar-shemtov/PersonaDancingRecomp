# ADR 0001 — Begin with a genuine P3D AOT slice on Apple ARM64

- Date: 2026-10-10
- Status: accepted by the user during initial planning

## Context

The goal is P3D/P5D on iOS/macOS. Inputs currently consist of PS4 PKGs. References
provide experimental AMD64-to-C translation, mature portions of PS4 graphics/HLE,
and Apple AOT deployment patterns, but no complete drop-in port.

The user selected a real P3D-translated code slice linked into an iPhoneOS ARM64
app as the first technical MVP. Full game boot is not required for this milestone.

## Decision

Prepare a validated plaintext P3D executable, select a bounded nontrivial function,
translate with an audited adapter around PS4Recomp, and compile a minimal explicit
guest runtime/native wrapper. Use the same slice for macOS host checks and iOS
builds. Separate link acceptance, fixture execution, and semantic correctness.

Use shadPS4 as an Orbis/GCN reference, bloodborne_pc for later PS4 integration,
and ZeldaWWHDRecomp for Apple host/verification patterns. Keep P5D as a separate
versioned profile sharing validated mechanisms.

## Consequences

- The first milestone does not require graphics/audio or a complete Orbis runtime.
- Package extraction and executable plaintext validation block genuine translation.
- Small guest memory is sufficient for a register/stack-only slice; full PS4
  virtual addressing and iOS working-set budgets need a later feasibility gate.
- Unknown operations fail explicitly. No runtime native CPU generation/JIT fallback
  is allowed in Apple targets; development-only independent oracles remain possible.
- Generated game source and fixtures stay local. Reused source licenses/provenance
  must be retained; no blanket project code license is selected in M0.
