# Local PR 0023 — Fixes from the blind first-user evaluation

- Branch: `fix/blind-eval`
- Reviewer: self-review by the coordinating agent (Claude); fixes by a delegated subagent after a
  sandboxed newcomer evaluation (fresh clone, release-style quarantined zip, private home folder).
  Not an independent review.
- Date: 2026-10-25

## Scope

The evaluation's 10 ranked problems (3 blockers, 6 major, minor items) plus the owner's request
that the macOS launcher quits once the game runs.

## Changes

- Docs: README quick start and Releases link; a player page for the game files (no circumvention
  steps or tool links) with the intake manual moved to `docs/dev/game-intake.md`; App
  Translocation and quarantine explained; developer notes moved out of the user guides; glossary.
- `run_p3d.py` wrapper keeps the Vulkan loader and ICD next to the game; `full_boot_build.py
  --game <extracted folder>` builds without the `.pkg`; `ios_build.py` defaults to the shadPS4
  backend and embeds `guest_image.bin` like the app-built IPA.
- Launcher: translocation hint; game log follows `$HOME` with rotation; quits once the game runs
  (stays open on build errors and early exits).
- `config.toml` written on the first start; Apple Metal HUD off by default for new settings.
- `ajm_test`: libatrac9's out-of-bounds reads on invalid frames kept out of the fixture's search.
- `bootstrap.py` creates the translator checkout and prints one next step; bcdec fetched so its
  license is packaged.

## Verification

| Check | Result | Limits |
| --- | --- | --- |
| All 25 `tests/**/*_test.py`, tool unit tests, Go tests, `check_foundation`, overlay and patch checks, packaging with bundle-scan (agent; foundation and overlay rechecked by the coordinator) | pass | — |
| `run_p3d.py` and an extracted-folder build | reach the title screen | — |
| Launcher quit-after-launch, log rotation, config creation | verified with the packaged app and a fresh home | windows not seen on screen |
| ajm fixture on the evaluator's clone and a fresh clone | fails before, passes after | — |

## Review findings

Open: libatrac9 at the pinned revision still has the out-of-bounds bug on corrupt input and the
game links it (needs a patch through bootstrap and packaging); the translocation hint was not seen
live; the commit author email and the internal agent/process files are decisions for the public
audit.

## Integration decision

Ready. Serial `--no-ff` merge into `main`.
