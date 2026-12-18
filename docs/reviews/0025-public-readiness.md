# Local PR 0025 — Public readiness fixes from the pre-public audit

- Branch: `chore/public-prep`
- Reviewer: self-review by the coordinating agent (Claude); fixes by a delegated subagent after a
  read-only audit of the tree and the full history. Not an independent review.
- Date: 2026-10-25

## Scope

Owner decisions: remove the PKG decryption tooling; rewrite history afterwards (personal data,
author email, a GPL-3.0 test file) with a local backup; public author `bar-shemtov`.

## Changes

- Removed: the PKG extractor group from `bootstrap.py`, the intake `extract` command and their docs
  and credits; the project neither provides nor fetches dumping, extraction or decryption tools.
- The GPL-3.0 tiling oracle is replaced by `tests/runtime/tiling_reference.c`, written from
  shadPS4 only (fault injection confirms the test still fails on errors).
- Personal data removed from the archived reorganization proposal; generic package wording.
- License headers: KosmicKrisp patch origin, shadPS4 copyright lines on derived files, correct
  overlay patch license and PS4Recomp copyright, retrieval records inlined into the notices.
- CI never runs pull requests on a self-hosted runner; fork approval documented.

## Verification

| Check | Result |
| --- | --- |
| 27 runtime tests, 63 tool unit tests, Go tests, `check_foundation`, overlay and patch checks, `bootstrap.py --check`, packaging with bundle-scan (agent) | pass |
| Tree grep for the owner's names, email, user name, removed tools | no hits (only the English word "silent") |

## Integration decision

Ready. Serial `--no-ff` merge into `main`, followed by the history rewrite (see the release notes in
`docs/dev/release-process.md`).
