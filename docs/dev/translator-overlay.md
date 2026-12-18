# Translator overlay

The AMD64-to-C translator is the pinned upstream PS4Recomp (see the revision in
`tools/refresh_boot_overlay.py` and `THIRD_PARTY_NOTICES.md`). This project changes it through one
tracked patch, the overlay, instead of tracking a fork.

| File | Role |
| --- | --- |
| `runtime/boot/p3d-boot.patch` | every change to upstream `pkg/` (translator and runtime), GPL-2.0-only as a whole (see the patch header); whitespace is significant (`.gitattributes` marks it `-whitespace`) |
| `runtime/boot/p3d-cusa12636-hooks.json` | the executable profile: title id, executable hash, per-function hooks with the expected instruction text that gates each hook |
| `local/ps4recomp-full/` | ignored working copy: pinned upstream plus the overlay; edit here |

## Workflow

```sh
python3 tools/bootstrap.py              # fetch the pinned upstream into references/ and create
                                        # local/ps4recomp-full (upstream + overlay) when it is missing
# edit local/ps4recomp-full, test, then regenerate the tracked patch:
python3 tools/refresh_boot_overlay.py
python3 tools/refresh_boot_overlay.py --check   # the patch must reproduce the working copy
```

`refresh_boot_overlay.py --only PATH` refreshes selected files and keeps the rest of the committed
patch. `go.mod` (use the required Go toolchain without lowering its version) and `pkg/disasm/boot_bounds_test.go` (copied from
`tests/runtime/jump_bounds_test.go` by `tools/full_boot_build.py`) are excluded.

## Rules

- A hook only applies when the executable hash and the recorded instruction text match; a mismatch
  fails the build, it does not skip the hook.
- Comments inside the patch mention repository paths as they were when written. Editing them means
  regenerating the patch, which changes the overlay checksum recorded by the packaged app. Do that
  only together with a real overlay change.
- `package_macos_app.py` refuses to package when `local/ps4recomp-full` does not reproduce the
  tracked overlay.
