# Execution oracles

Development-time tools that run original AMD64 code or compare against an independent
implementation (`oracle_host.c` and `oracle_bridge.S`, `simd_diff/`, the window capture helpers).
They exist to check the translator and the runtime. They are never built into, linked into or
packaged with a shipped target, and the Apple apps contain no runtime code generation. See
[simd_diff](simd_diff/README.md) for the instruction-level differential tester.
