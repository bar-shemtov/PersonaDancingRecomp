# Tools instructions

- Read root `AGENTS.md` and `docs/dev/strategy.md` first.
- Keep extraction/analysis/generation offline-capable and reproducible. Accept
  explicit input/output paths; write game-derived outputs under ignored paths.
- Distinguish PKG extraction, SELF reconstruction, segment decryption, and AMD64
  decoding. Never treat success in one stage as success in another.
- Preserve original inputs. Validate ranges, integer arithmetic, archive paths,
  declared sizes, and decompression limits before allocation or extraction.
- Emit provenance and diagnostics including executable hash, virtual addresses,
  decode bounds, instruction budgets, selected functions, and data dependencies.
- For the first slice prefer direct single-function decoding with inspected bounds
  over broad reachable-code discovery. Reject incomplete CFGs and silent skips.
- Keep companion PRX/TLS/import inventory even when the first slice uses none.
- For Go changes use formatting, focused tests, and `go vet` as applicable. Explicitly
  control the toolchain and dependency resolution; do not lower a module's Go
  requirement or modify a reference checkout just to make a build proceed.
- Synthetic format fixtures may test parser behavior but cannot count as real P3D
  translation. Keep real game-byte fixtures local and ignored.
