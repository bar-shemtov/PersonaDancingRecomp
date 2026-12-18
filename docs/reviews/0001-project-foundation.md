# Local PR 0001 — Project foundation

- Branch: `chore/project-foundation`
- Reviewer: implementing agent, **self-review**
- Date: 2026-10-10

## Scope and acceptance

M0 only: establish the P3D-first Apple ARM64 AOT strategy, root/scoped instructions,
project-local skills, local Git workflow, and appropriate validation. The technical
MVP remains genuine P3D-translated code linked in an iPhoneOS ARM64 app; no game
translation/build is claimed by this foundation task.

## Changes and checkpoints

- `checkpoint-002`: strategy, pinned assessment of all four references (including
  shadPS4), architecture decision, root/scoped instructions, review template,
  and explicit local branch/checkpoint/no-ff workflow.
- `checkpoint-003`: four project-authored skills, pinned MIT binary-analysis skill with
  supporting reference/license/provenance, scenario prompts/results, reusable
  static checker, and root-anchored input exclusions.
- This review/index commit: whole-branch review and integration decision.

The initial `checkpoint-001` commit on `main` establishes ignore rules for the previously
empty repository. Game packages and reference checkouts are not tracked.

## Verification

| Check / command | Actual result | Limits |
| --- | --- | --- |
| `python3 tools/check_foundation.py` | Passed: five skills, three scenarios, local links, three imported blob hashes | Plain-scalar metadata/static structure, not live discovery or game behavior |
| Pinned GitHub contents metadata and `git hash-object` | Skill/reference match upstream; MIT notice retained with recorded final-whitespace normalization | No imported assembly examples executed |
| Three read-only scenarios, with-skill and guidance-only baseline | All 11 assertions passed in each condition; six responses retained locally | Author graded; no incremental improvement or trigger reliability established |
| Installed skill-creator `generate_review.py --static` | Generated `local/skill-validation/iteration-1/review.html` | Human feedback not collected; no server started |
| `git diff --check main...HEAD` and staged whitespace checks | Passed | Formatting check, not runtime testing |
| `git check-ignore --verbose` for package/reference/local/generated/app/build paths | Intended root paths excluded | No package contents/decryption inspected in M0 |
| `git ls-files --error-unmatch .opencode/skills/binary-analysis-patterns/references/details.md` | Supporting skill reference is tracked | Does not validate skill triggering |
| `git ls-files game-files references local generated artifacts config.json` | No matching tracked paths | User `config.json` remains untracked and untouched |
| `git merge-base main HEAD`, branch log, full `main...HEAD` diff | Base unchanged; both implementation checkpoints reviewed | Self-review, not independent code review |

No game extraction, CPU translation, native game-code compilation/linking,
simulator/device execution, signing, full boot, or gameplay was performed.

## Findings and resolutions

1. **Ignore collision:** the original unanchored `references/` rule hid the
   imported skill's nested supporting folder. Anchored both input exclusions to
   the repository root and verified the skill reference is tracked while original
   reference repositories stay ignored. The first staging attempt failed before
   a commit; no hooks or ignore rules were bypassed.
2. **Imported-file transcription:** compared imported files with upstream blob
   identities and corrected differences before committing. Recorded intentional
   license-final-whitespace normalization explicitly.
3. **Acceptance honesty:** simulator architecture, host shims, opcode recognition,
   and zero-returning imports cannot substitute for genuine game-code evidence.
4. **Unrelated user configuration:** preserved the newly present `config.json`;
   no configuration, Git identity, signing settings, or reference source changed.

## Integration decision

**Ready for serial `--no-ff` integration into `main`.** Preserve the task branch
and user configuration. Inspect ancestry and first-parent/full history after merge.
M0 is integrated when this branch is merged; next task is `feat/p3d-dump-intake`.
Restart OpenCode to discover skills before the next session. Extraction-tool
selection and plaintext executable validation remain M1 gates.
