# Local PR 0022 — Repository reorganization before the public release

- Branch: `chore/reorganize`
- Reviewer: self-review by the executing agent; not independent
- Date: 2026-10-24

## Scope and acceptance

Execute the owner-approved plan in [the proposal](../../archive/docs/repo-reorganization-proposal.md) (since archived and trimmed) with the conservative
layout: `tools/*.py` entry points, `runtime/boot`, `runtime/gpu` and `tools/recomp_builder` stay; apps move to
`apps/`, tests to `tests/`, documents are split into `docs/user` and `docs/dev`, stale status documents go to
`archive/docs`. No behavior change. Acceptance: every test, the foundation check, the overlay and GPU patch
checks, the Go tests and a packaging run give the same results as before the first move.

Not done on purpose: GitHub Actions workflows (a separate later step), archive pruning (owner decision),
rewriting the historical text of reviews and decisions.

## Changes

- Untracked and ignored `config.json` and `.opencode/package*.json` (files stay on disk).
- Indexes: records 0019 to 0021 and decision 0010 added; a note on moved documents and untracked `local/` paths.
- `archive/docs/`: full-macos-status, boot-continuation, intake-status, features-design (the design record of the
  former features roadmap). New `docs/user/settings-and-controls.md` holds the live settings and known limits.
- `docs/user/`: macos-app, ios-app, preparing-your-game (was dump-intake), settings-and-controls, troubleshooting.
  `docs/dev/`: strategy, reference-assessment, git-workflow, ios-device-checklist, building, architecture,
  translator-overlay, testing, release-process. Skill validation moved next to the skills.
- `tools/boot_tests` to `tests/runtime`, `tools/tests` to `tests/tools` (same depth for runtime tests).
- `platform/apple/macos-app` to `apps/macos-launcher`, `platform/apple/ios` to `apps/ios`.
- `tools/gcn_disasm.py` and `tools/ios_settings_preview.py` to `tools/dev/`.
- README slimmed; CONTRIBUTING.md; READMEs for `apps/`, `tests/`, `tools/oracle/`.
- Pointers to untracked local agent notes replaced by a plain statement that they are not distributed.

## Verification

| Check / command | Actual result | Limits |
| --- | --- | --- |
| every `tests/runtime/*_test.py` plus `unittest discover -s tests/tools` | 26 of 26 rc 0, identical to the baseline run before step 1 (logs under `local/agent-checkpoints/reorg-*`, ignored) | tests that need a booted iOS simulator or game files report what they covered |
| `python3 tools/check_foundation.py` | PASS, 87 Markdown files, 120 local links (link roots now include `apps`, `tests`, `archive`) | static checks only |
| `python3 tools/refresh_boot_overlay.py --check` | overlay reproduces `local/ps4recomp-full` from PS4Recomp 63510f6 | the patch itself was not touched |
| `python3 tools/build_ps4gpu.py check-patch` | export equals shadPS4 c9018ee plus tracked patch | |
| `cd tools/recomp_builder && GOTOOLCHAIN=local GOWORK=off go test ./...` | ok | results were cached |
| `python3 tools/bootstrap.py --check` | 51 ok, 0 missing | |
| `python3 tools/package_macos_app.py` (after the apps move and again at the end) | rc 0, bundle scan ok, no game content, 31 warnings (license and toolchain byte sharing) | not compared against a pre-move bundle; the game was not run |
| `run_p3d.py --dry-run`, `ios_build.py --help`, `ios_settings_preview.py --help` | work | no device or game run |

## Review findings

- The commits `checkpoint-166` and `checkpoint-167` both carry the subject about the features design record: a failed `git add`
  let the first commit contain only the rename; the second completed it. History was not rewritten (no amend). The
  tree at `checkpoint-166` alone may fail the foundation check.
- Comments inside `runtime/boot/p3d-boot.patch` still name old paths (`tools/boot_tests`, `tools/gcn_disasm.py`,
  two local agent notes). Rewriting them needs a regenerated overlay; left for a real overlay change.
- `tools/run_p3d.py` now warns that the newest local game build is stale, because commits touched `tools/` and
  `runtime/`; the changes were paths and comments only.
- Historical reviews and decisions keep their old paths as written (see the note in the reviews index).

## Integration decision

Ready for a serial `git merge --no-ff` into `main` after the owner reads the review. The merge is not done by
the agent that prepared this branch.
