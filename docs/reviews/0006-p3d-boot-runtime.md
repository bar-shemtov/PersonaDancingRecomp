# Local PR 0006 — Boot the full P3D executable to playable on macOS

- Branch: `fix/p3d-boot-runtime`
- Reviewer: self-review by the coordinating agent (Claude); most changes were produced by
  delegated subagents and checked by the coordinator. Not an independent review.
- Date: 2026-10-11

## Scope and acceptance

Take the fully recompiled P3D 1.00 executable from an aborting boot to the game running on
macOS ARM64 with the window showing the game. Acceptance: real game frames presented (not a
stand-in), every unsupported reached state fails closed, each fix covered by a synthetic or
differential test, overlay and vendored patches reproducible from pinned upstreams, and the
user's playtest.

## Changes

- Runtime services: directory save data (`sceSaveDataMount2` and related), libSceVideodec on
  VideoToolbox (unused by P3D: its movies are MPEG decoded by CRI in software), libSceAjm
  ATRAC9 batch jobs (fixes the song clock), corrected Gnm HLE PM4 header counts, base PS4
  (non-Neo) mode, development pad script.
- Translator: far-base and path-proven jump-table recovery (crashes at `0x356e0a`, `0xd24be`),
  LOCK-prefixed instructions as atomics (post-title job-system stall), CALL/PUSH/POP operand
  order relative to RSP (tutorial crash), SIMD/x87/SSE conversion fixes and PCMPISTRM found by
  a Rosetta differential oracle (`tools/oracle/simd_diff`).
- GPU: decision 0003 Metal-compute renderer (GCN to MSL, tiling, BC formats, depth, replay,
  batching) kept as default/fallback; decision 0004 accepted and implemented: shadPS4 `c9018ee`
  video core vendored as `runtime/gpu` (`libps4gpu`, guest-address layer, 16 KiB page tracking,
  portable SRT walker, KosmicKrisp arm64, CAMetalLayer presenter) behind
  `full_boot_build.py --gpu-backend shadps4`.
- Tools: overlay refresh/check, GCN disassembler, GPU replay, one-instance game lock,
  shadPS4 reference capture, build_ps4gpu.
- Docs: decisions 0003/0004, status and continuation notes.

## Verification

| Check / command | Actual result | Limits |
| --- | --- | --- |
| `tools/boot_tests/{graphics,gcn_draw,gcn_gfx,gcn_msl,videoout_present,tiling,savedata,videodec,ajm,pad_script}_test.py` | all rc=0 (2026-10-11) | synthetic fixtures; not hardware-verified |
| `tools/with_game_lock.py -- python3 tools/boot_tests/gpu_replay_test.py` | rc=0 | metal-compute path replay only |
| `python3 -m unittest tools/tests/test_gcn_disasm.py` | rc=0 | name tables from shadPS4 |
| `go test -mod=vendor ./pkg/...`, `go vet` (lifter, disasm, emitter) | ok / clean | in the ignored local translator copy |
| `tools/refresh_boot_overlay.py --check` | overlay reproduces the local tree | — |
| `tools/build_ps4gpu.py check-patch` | export equals shadPS4 c9018ee + tracked patch | — |
| `git diff --check main...HEAD` | clean | patch files exempt via .gitattributes |
| Game runs (shadps4, -O2), e.g. `attempt-ajmtrace-1`, `attempt-callback-1` | title, story events, Velvet Room, rhythm tutorial with notes and an advancing song clock; ~44 flips/s | scripted input; frames viewed by the coordinator |
| User playtest (2026-10-11) | playable, several levels, saves work; rhythm sections near full speed | see review findings |

## Review findings

Resolved during the branch (all in commit messages): false GPU execution claims at 8 GiB
no-copy windows (corrected in `checkpoint-042`); in-progress files once swept into the overlay
(fixed in `checkpoint-038`); local evidence `attempt-13..23` lost during the session (cause not
found); subagent rule deviations (deleting own fresh run dirs) disclosed.

Open, for the next branch (user playtest):
- Audio crackles from the opening movie on, continues on the title screen and stops entirely
  after about 2 s there.
- Settings and song-selection menus are slow (navigable).
- Metal HUD requested for performance gauging.
- Remaining oracle differences documented in `tools/oracle/simd_diff/README.md`.

## Integration decision

Ready. Serial `--no-ff` merge into `main` (unchanged since the base). The user's own commit
`checkpoint-068` (OpenCode package files) is on the branch and is preserved by the merge.
