# Full P3D macOS status

> **Historical (observed through 2026-10-11).** P3D has been playable on macOS since local PR 0006 and runs on iPad and iPhone
> (local PRs 0014, 0017). Dance gameplay and the milestones marked "not reached" below are superseded; current status is in
> `README.md` and `docs/reviews/`.

Observed through 2026-10-11 from commit messages and
local agent notes (not distributed) (self-check, not independent).
Handoff: `docs/boot-continuation.md`. GPU path: decision 0004 (accepted) runs
shadPS4's video core, the `tools/full_boot_build.py` default since 2026-10-12; decision
0003 (Metal compute) stays selectable with `--gpu-backend metal-compute`.

## Translation

- Input: prepared P3D 1.00 ELF from M1 plus the bundled PRXs.
- Translator: PS4Recomp `63510f6` with a local overlay (`runtime/boot/p3d-boot.patch`).
  The reference checkout was not modified.
- Last recorded translation: 19,251 functions, 1,248,709 instructions, 0 decode-cap hits.
  Opcode support is not semantic coverage.
- Lifter: SIMD and x87 forms corrected against a Rosetta differential oracle
  (`checkpoint-055`, `checkpoint-057`; 57 unsupported sites reduced to 1 in one build). Open items
  are listed in the `checkpoint-055` commit message.

## Milestones

| Milestone | Status |
| --- | --- |
| Build and link the full `ps4_app` for macOS ARM64 | Done |
| Logos: ATLUS, P-STUDIO, CRIWARE | Observed (shadPS4 path): 5.7 s, 8 s, 11 s |
| Opening movie | Reached at 12 s; picture correctness unverified |
| Title screen | Observed: logo about 133 s, PRESS ANY BUTTON about 137-154 s |
| Story events | Observed (scripted Cross presses): first 3D club event with Junpei, Yukari, Aigis and Ken, dialogue and choice menus advance, about 44 flips/s; 640 s run without a stop reaches the next event (`attempt-stall-5`) |
| Dance gameplay | Not reached yet |
| Full boot without fail-closed stop | Through the first story event: the `0xd24be` jump-table gap (`checkpoint-062`) and the job-system stall from unatomic LOCK instructions (`checkpoint-063`) are fixed |

## GPU

- shadPS4 path (`runtime/gpu/`, vendored shadPS4 `c9018ee`, GPL-2.0-or-later):
  about 45 flips/s at `-O2` after the title.
- Spike, one captured dialog frame (`dialog-86c`, observations, one run each):
  cold flip about 370 ms vs 6250 ms; steady 23-30 ms vs 433-449 ms (decision 0003).
  The dialog's top-left corner is clean on the shadPS4 path and speckled on 0003.
- `metal-compute` path: steady flip 466 ms at `-O0`; each run wires about 6.6 GB
  because Metal pins whole no-copy buffers (`checkpoint-054`).

## Known issues

- Jump-table gap at `0xd24be`, the current stop after the title.
- Movie luma noise, suspected in the recompiled CRI MPEG decoder. Not re-verified.
- Replay covers one captured frame (`dialog-86c`) on the shadPS4 path only.
- Vulkan validation: six shader modules declare `UniformAndStorageBuffer16BitAccess`
  without the feature enabled. KosmicKrisp tolerates this (upstream behavior).
- Dependencies of `runtime/gpu` are Homebrew versions, not shadPS4's submodule pins.
  Behavior not verified for those.

## Next gate

Run the shadPS4 path past the title with the pad script, past `0xd24be`, and into
the attract loop, with recorded frames. Then verify the movie picture and define the
first gameplay acceptance check. iOS stays deferred.

## Do not

- Treat a timeout, a zero return, a coverage triangle, or a live process as a game result.
- Copy code from GPCS4 or OpenOrbis (GPL-3.0) or fpPS4 (LGPL). Read only.
- Stage game bytes, `local/`, or `generated/`.
