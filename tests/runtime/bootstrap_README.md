# Allocator bootstrap verification

The runtime overlay is `runtime/boot/core-runtime.patch`, GPL-2.0-or-later,
against original PS4Recomp revision
`63510f6384ba362af89491900f631172483b5eea`. Apply it to the local disposable
checkout, never the original reference checkout. Its source is runtime glue,
not game-generated CPU code.

## Ownership evidence

Inspected local generated bodies, without modifying the chunks:

- libc `_malloc_init`, `fn_0x142e360` in `code_094.c`: gets process parameters,
  validates the replacement table, reads its init pointer at guest `0x142e406`,
  installs it into libc's callback slot at `0x142e4b0`, registers the heap API,
  performs C++ replacement setup and trace setup, then dispatches that init slot
  at `0x142e66b`. The callback's status is returned to the bootstrap caller.
- App init, `fn_0x282490` in `code_035.c`: requests direct memory at
  `0x28250d`, maps it at `0x282537`, creates its allocator, and stores its
  handle/size. Allocation or mapping failure returns status 1. There is no
  already-initialized guard on this path.
- `local/p3d/boot/baseline/launch.log` records one manual callback reservation
  before `_malloc_init` and a second failing reservation after libc starts.

The fix leaves callback ownership with libc. Missing `_malloc_init` and nonzero
returned status abort with diagnostics; `_new_setup` alone cannot replace full
heap initialization. Reached unimplemented host shims also abort, preserving
guest state and reporting shim identity, RIP, caller return address and registers.
No pool limit or direct-memory request size is changed.

## Reproduction

Run from the repository root:

```sh
python3 tests/runtime/bootstrap_test.py --runtime references/PS4Recomp/pkg/runtime/core/recomp_runtime.c --baseline
python3 tests/runtime/bootstrap_test.py --runtime local/ps4recomp-full/pkg/runtime/core/recomp_runtime.c
python3 tests/runtime/bootstrap_test.py
clang -std=c11 -fsyntax-only -I generated/p3d/full/runtime/core -I generated/p3d/full/runtime/modules/libkernel -I generated/p3d/full/runtime/kernel/vfs generated/p3d/full/runtime/core/recomp_runtime.c
git -C references/PS4Recomp apply --check ../../runtime/boot/core-runtime.patch
git -C local/ps4recomp-full apply --reverse --check ../../runtime/boot/core-runtime.patch
git diff --no-index -- local/ps4recomp-full/pkg/runtime/core/recomp_runtime.c generated/p3d/full/runtime/core/recomp_runtime.c
```

The runner extracts unchanged production bootstrap/dispatch bodies and the two
real translated guest bodies into ignored `local/p3d/boot/bootstrap-fixture/`.
It prints input SHA-256 values and compiles a focused native fixture with Clang
AddressSanitizer and UndefinedBehaviorSanitizer. No full main binary is rebuilt.

Observed results on macOS ARM64:

- Original bootstrap: two app callbacks/two constrained reservations, one map;
  the second request fails and status 1 is ignored by the original bootstrap.
- Both patched runtime copies: NID and named-symbol lookup paths each execute
  one callback, one reservation/map, retain the app allocator handle/size, and
  balance the guest stack. Heap registration, C++ setup and trace setup happen
  before that callback.
- Missing libc init, rejected allocation and invalid replacement table: SIGABRT
  with the expected missing-init or failed-status diagnostic.
- Unimplemented shim with valid or overflowing RSP: SIGABRT, correct bounded
  caller lookup, register dump, and original RAX/RSP values in the diagnostic.
- All fixture cases pass without sanitizer findings. Complete core C syntax
  check, forward/reverse overlay checks and runtime-copy equality pass.

Service doubles supply a synthetic 64 MiB direct-memory boundary and validate
arguments. They deliberately do not establish real Orbis service correctness,
real 30 GB reservation success, or full game boot. The allocation callback bodies
are real local AOT output; the service doubles are project-authored synthetic
fixtures. Full boot evidence awaits the main agent's rebuild/launch. Review here
is self-review only.
