# Runtime instructions

- Read root `AGENTS.md`; use explicit guest-state and native-wrapper contracts.
- Model guest integers, flags, vectors, alignment, atomics, memory ordering, and
  calling conventions deliberately. C undefined behavior is not an AMD64 model.
- Keep guest addresses distinct from host pointers, including nested structures,
  callbacks, GPU descriptors, and guest stack pointers.
- Begin with the minimal runtime required by a bounded CPU slice. Do not import
  an entire engine and fill missing services with success-returning stubs.
- Set guest stack alignment, return slot, red-zone space, argument registers, and
  output state explicitly. Check stack/memory effects after fixture execution.
- Reject unsupported reached operations and unknown dispatch/import targets.
  Include guest RIP/target and import identity when known in diagnostics.
- A missing import must not return zero as apparent success. A deliberate
  unsupported-service failure must be visible to the harness/app.
- Do not allocate executable guest memory or generate native CPU code at runtime.
  Keep any independent AMD64 oracle confined to development tooling.
- When extending semantics, compare meaningful execution effects with independent
  expectations; emitted-text checks alone do not establish correctness.
- Later full-game work must separately address multi-module TLS, nonlocal returns,
  asynchronous resource lifetimes, guest-memory aliases, and rhythm-game timing.
