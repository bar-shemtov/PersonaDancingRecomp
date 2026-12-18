# Proposal: repository reorganization before the public release (archived, trimmed)

Status: historical. The proposal (2026-10-24, a read-only survey by one agent; not an independent
review) was approved by the owner with the conservative layout and executed on branch
`chore/reorganize`; [local PR 0022](../../docs/reviews/0022-repo-reorganization.md) records what was
applied. This trimmed copy keeps only the parts that still guide future layout changes: the path
constraints, the risk register and the deferred options. The applied move tables, the cleanup list
and the one-off public-readiness survey were removed; the resulting layout is described in
`README.md` and `CONTRIBUTING.md`.

## Path constraints found by the survey

- The tooling derives every path from `ROOT = Path(__file__).resolve().parents[N]` (`[1]` in
  `tools/*.py`, `[2]` in tests). A move that keeps directory depth is nearly free; a move that changes
  depth is a per-file edit. Hence: keep `tools/*.py` flat, keep tests at depth 2.
- `runtime/boot/p3d-boot.patch` and `p3d-cusa12636-hooks.json` are the fragile pair. The patch text
  mentions repository paths in comments. Changing any such path means editing `local/ps4recomp-full`
  (the maintainer's patched translator checkout) and regenerating the patch with
  `refresh_boot_overlay.py`, which changes the overlay checksum and the packaged app.

## Risk register (still applies to later moves)

| ID | Risk | Mitigation |
| --- | --- | --- |
| R1 | Moving `runtime/boot/*` (referenced by `refresh_boot_overlay.py`, `bootstrap.py`, `full_boot_build.py`, `package_macos_app.py`, inside the patch, THIRD_PARTY_NOTICES, docs) | Edit the patched translator checkout, regenerate with `refresh_boot_overlay.py`, run `bootstrap.py --translator`, rebuild. |
| R2 | The overlay checksum recorded by `package_macos_app.py` changes with any rename inside the patch | Run `refresh_boot_overlay.py --check` after each commit that touches comments inside it. |
| R3 | `package_macos_app.py` hard-codes launcher, header and license paths | Packaging run after any move; it also runs the `bundle-scan` privacy check. |
| R4 | Tests rely on relative depth (`parents[2]`) and on copied fixtures (`jump_bounds_test.go` is copied into the translator tree by `full_boot_build.py`) | Keep depth 2; run all tests and the `recomp_builder` Go tests. |
| R5 | `tools/check_foundation.py` fails if a required doc or skill link moves | Update its required list and link-check roots in the same commit as the move. |
| R6 | Broken Markdown links between documents | `check_foundation.py` link-checks the tracked documentation roots. |
| R7 | `.gitattributes` rules name `runtime/boot/*.patch` and `runtime/gpu/{shadps4,kosmickrisp}/*.patch` | If patches move, update `.gitattributes` first (whitespace handling silently corrupts patches). |

## Deferred options (need owner approval)

- Group `tools/` into `build/`, `intake/`, `run/`, `dev/` and rename `runtime/boot` to `translator/`.
  Cost: every `parents[]` use, README/docs rewrites and a patch regeneration with a new overlay hash,
  for no change for the end user. Revisit when CI is the safety net.
- A `third_party/` folder with the patches and a single pins file (pins are in `tools/bootstrap.py`
  and `tools/build_ps4gpu.py` today; centralizing them is a code change, not a reorganization).
