# ADR 0002 — Recompile and run the full game on macOS before iOS slices

- Date: 2026-10-10
- Status: accepted by the user after the slice app attempt

## Decision

Stop using bounded slices as the active path. The higher priority is translating
the full P3D executable and running that translated game on macOS. An iOS slice
app is deferred until the macOS full-game path is actually running.

## Consequences

- Keep the completed slice evidence. Do not extend it as the next task.
- Generate and compile reachable P3D code, then launch the real entry point.
- Report boot progress separately from a playable game. A window or a
  zero-returning import is not gameplay.
- Unsupported reached services still fail visibly. Do not add new success stubs
  to manufacture a boot.
