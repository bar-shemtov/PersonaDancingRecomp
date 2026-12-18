# Local PR 0002 — P3D dump intake

- Branch: `feat/p3d-dump-intake`
  (including this record)
- Reviewer: implementing agent, **self-review**
- Date: 2026-10-10

## Scope and acceptance

M1: establish a provenance-checked plaintext P3D executable suitable for bounded
function selection. Inventory P5D and DLC separately. Preserve original inputs,
record unsupported files honestly, and retain game-derived artifacts locally.

**Acceptance met for the primary executable:** P3D CUSA12636 1.00's AMD64 ELF
is reconstructed from plaintext SELF payloads, backed by source-byte comparisons
and a bounded decoder sample. All 12 bundled PRXs also validate. This does not
establish all package executables, assets, imports, instruction semantics, or boot.

## Checkpoints and changes

- `checkpoint-006`: defensive PKG/SFO/ELF/SELF intake, local extraction/provenance wrapper,
  synthetic negative checks, approved/pinned native extractor setup documentation.
- `checkpoint-007`: explicit library-version trailer handling, source-comparison checker,
  primary/bundled/auxiliary readiness separation, Mod Compendium assessment, and
  foundation-check scope correction after OpenCode installed its own dependencies.
- `checkpoint-008`: installed LLVM objdump entry evidence, checker provenance, current
  intake status, and M2 handoff documentation.
- This record/index commit: full-range review and integration decision.

The external extractor and its required Crypto++/zlib sources were downloaded and
built only after explicit user approval. Their revisions/licenses/build commands
are recorded in `docs/dump-intake.md`; sources remain clean under ignored `local/`.
The reference checkouts were not modified.
(Later note: the extractor setup and the intake `extract` command were removed from the project
before the public release; the tools now start from a user-extracted folder.)

## Verification

| Check / command | Actual result | Limits |
| --- | --- | --- |
| Pinned CMake/Ninja CLI build and `xcrun lipo -archs` | Successful build; `arm64` | Extractor build, not translated game code or iPhoneOS target |
| `python3 -m unittest discover -s tools/tests -v` | 24 checks passed after SELF layout fixes | Synthetic format fixtures, not game CPU semantics |
| Intake `inventory --hash-base` | 54 P3D and 60 P5D packages; identities/SFO/ranges validated; both bases fully hashed | DLC hashes/payloads not validated or mounted |
| Intake `extract` into `local/p3d/intake-1` | Exit 0; log reports 35 filesystem entries; original source read-only and child writes confined | Extractor read/decompression propagation is incomplete; no all-asset integrity claim |
| Intake `prepare`, final `preparation-v4.json` | Main executable and 12 bundled PRXs accepted; auxiliary `right.sprx` rejected as encrypted | Supported plaintext layout only; no code execution or full-service readiness |
| `check_prepared_input.py`, final `checks-final/` | 13 ELF images match original headers/mapped source bytes; P3D PKG hash unchanged | Separate implementation by the same author, not independent repository review |
| Installed Apple LLVM 21 `llvm-objdump` on exact 64-byte entry sample | 19 decoded instruction lines at guest `0x21dc40`; no diagnostics | Syntax sample, not semantic coverage, function bounds, or translation |
| `python3 tools/check_foundation.py` | Passed project metadata/provenance/document checks after scan-scope correction | No game runtime checks |
| Full branch log/diffs, staged/range whitespace checks | All three implementation checkpoints reviewed; checks passed; main base unchanged | Self-review |
| `git check-ignore` and `git ls-files` input/output paths | Game-derived inputs/outputs, dependencies, builds, and references remain untracked | User configuration is preserved, not staged |

Exact executable hashes, manifest/evidence paths, dependencies, and result limits
are in `docs/intake-status.md`. The generator/checker have clean-source revision
and SHA-256 evidence in the final local manifests. No game bytes are committed.

## Findings and resolutions

1. Initial exact-SELF-size validation rejected appended metadata. Inspected
   original headers: trailers exactly match non-runtime `PT_SCE_LIBVERSION`
   payload lengths. Added an explicit bounded mapping with hashes; tests ensure
   trailers cannot supply missing executable segments or mismatched metadata.
   Earlier failure manifests remain local as diagnostic history.
2. `sce_sys/about/right.sprx` is genuinely encrypted and remains rejected. Its
   eventual runtime necessity is unknown. Primary readiness and all-file readiness
   are separate; no decryption bypass, invented output, or success stub was used.
3. Xcode supplies `llvm-objdump`, but not `llvm-mc`/`llvm-readobj` here. A first
   decoder attempt failed explicitly. Used the installed decoder with an exact-byte
   sectioned sample object; original/prepared executables remain unchanged. No
   additional decoder package was downloaded.
4. Restarting OpenCode introduced ignored `.opencode/node_modules` documents.
   The old foundation checker falsely scanned them. Scoped it to project guidance
   and skills; no installed packages/user configuration were edited or deleted.
5. Mod Compendium was added by the user for later game-data work. Pinned its
   revision and recorded P3D/P5D CPK builders and Windows-tool limitations. No CPK
   contents were copied or processed as part of this CPU-input milestone.

## Integration decision

**Ready for serial `--no-ff` integration into `main`.** Preserve the task branch,
untracked `config.json`, ignored OpenCode state, and local evidence. M1 does not
satisfy the game-code compile/link MVP. Next task: `feat/p3d-aot-slice`, including
an explicit PS4Recomp/Go-toolchain audit before function selection/translation.
