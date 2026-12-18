# Archive

Superseded material kept in git for history and evidence. Files here are moved
out of the main layout and are not part of the current build or test path.

- The bounded-slice milestone (M2 AOT slice: a single generated function set
  executed through a small host and an Apple app wrapper) that came before
  [decision 0002](../docs/decisions/0002-full-macos-before-ios.md), which made the
  full macOS P3D recompile the active priority.
- Status and handoff documents of the earlier full-macOS and boot work
  (`full-macos-status.md`, `boot-continuation.md`, `intake-status.md`), superseded by the
  README and `docs/reviews/`, and the executed repository reorganization proposal
  (`repo-reorganization-proposal.md`, trimmed).
- The Metal-compute `gcn_compile_bench` benchmark, superseded by
  [decision 0004](../docs/decisions/0004-shadps4-gpu-spike.md) (see that
  decision for the replacement path).

Nothing in this directory is built or tested by default. Its tools and sources
may no longer match the current generator, runtime, or app layout. Do not add
it back to active checks without a new decision and review.

Historical references in `docs/reviews/` and `docs/decisions/` keep their
original paths as written.

## Moved files

| Archived path | Original path |
| --- | --- |
| `archive/docs/full-macos-status.md` | `docs/full-macos-status.md` |
| `archive/docs/boot-continuation.md` | `docs/boot-continuation.md` |
| `archive/docs/intake-status.md` | `docs/intake-status.md` |
| `archive/docs/features-design.md` | `docs/features-roadmap.md` (design record; live parts in `docs/user/settings-and-controls.md`) |
| `archive/docs/repo-reorganization-proposal.md` | `docs/proposals/repo-reorganization.md` (trimmed) |
| `archive/docs/m2-acceptance.md` | `docs/m2-acceptance.md` |
| `archive/docs/m2-status.md` | `docs/m2-status.md` |
| `archive/docs/aot-slice.md` | `docs/aot-slice.md` |
| `archive/docs/macos-slice-app.md` | `docs/macos-slice-app.md` |
| `archive/tools/build_macos_slice_app.py` | `tools/build_macos_slice_app.py` |
| `archive/tools/run_aot_milestone.py` | `tools/run_aot_milestone.py` |
| `archive/tools/prepare_aot_workspace.py` | `tools/prepare_aot_workspace.py` |
| `archive/tools/aot_slice/main.go` | `tools/aot_slice/main.go` |
| `archive/tools/aot_slice/main_test.go` | `tools/aot_slice/main_test.go` |
| `archive/platform/apple/slice_host.c` | `platform/apple/slice_host.c` |
| `archive/platform/apple/macos/Info.plist` | `platform/apple/macos/Info.plist` |
| `archive/platform/apple/macos/main.m` | `platform/apple/macos/main.m` |
| `archive/runtime/slice/slice_api.h` | `runtime/slice/slice_api.h` |
| `archive/runtime/slice/slice_context.h` | `runtime/slice/slice_context.h` |
| `archive/runtime/slice/slice_runtime.c` | `runtime/slice/slice_runtime.c` |
| `archive/tools/boot_tests/gcn_compile_bench.py` | `tools/boot_tests/gcn_compile_bench.py` |
| `archive/tools/boot_tests/gcn_compile_bench.mm` | `tools/boot_tests/gcn_compile_bench.mm` |
