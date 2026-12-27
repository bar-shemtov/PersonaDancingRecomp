# Project work instructions

## Goal and scope

- Target PS4 P3D first, then P5D, for native Apple ARM64 using CPU ahead-of-time
  translation. Read `docs/dev/strategy.md` and the current review in
  `docs/dev/agent-handoff.md` before starting. Verify the intended remote.
- P3D has reached gameplay on macOS and iOS. Follow the current review for
  remaining work. Run only one game instance on this machine, using the
  probe and locking instructions in `docs/dev/testing.md`.
- Track compilation, linking, execution, semantic correctness, full boot, and
  gameplay as separate results. A shell app does not satisfy the game-code MVP.
- Maintain separate executable/version profiles. Share mechanisms between games
  only when evidence supports equivalent behavior.

## Working practices

- Read the nearest scoped `AGENTS.md` before changing a directory. Guidance in
  `tools/`, `runtime/`, `apps/`, and `docs/` supplements this file.
- Treat unfamiliar files and changes as user work. Inspect before editing; stage
  only intended paths. Preserve untracked user configuration.
- Keep original packages and reference checkouts intact. Before consulting or
  changing a reference project, read its applicable instructions. Obtain explicit
  user direction before changing reference repositories.
- Work in bounded, useful increments with clear acceptance checks. Use structured
  task tracking for multi-step work and give concise updates for real discoveries.
- Document in English. Keep code, names, and layout consistent with surrounding
  project code; avoid speculative abstraction or unrelated cleanup.
- Do not spawn subagents by default. Delegate only when explicitly requested by
  the user or applicable instructions, with bounded ownership. An agent reviewing
  its own work must not label that review independent.

## Evidence and correctness

- Record package identity, executable SHA-256, guest virtual addresses, selected
  function bounds, data dependencies, source revisions, and generator settings.
- Read binary formats defensively. Report unsupported/encrypted input instead of
  interpreting it as usable instructions.
- Separate guest AMD64 state/ABI from the host C/ARM64 ABI. Never pass native
  pointers as guest addresses without an explicit conversion contract.
- Reject reached unsupported instructions/imports/dispatch targets with useful
  diagnostics. Do not silently skip them, substitute output, or return success.
- Generated game CPU code must be native AOT. No runtime CPU code generation,
  writable-executable guest mappings, or JIT fallback in the Apple app. Independent
  development-time execution oracles are allowed and stay out of shipped targets.
- Choose meaningful verification: real instruction/function fixtures, independent
  expected behavior where available, observable memory/register effects, and
  explicit negative paths. Do not report opcode recognition as semantic coverage.
- Run checks appropriate to the change. Do not invent tests for documentation-only
  edits or repeat broad checks after they pass without a reason.

## Git workflow: standing user authorization

The user requests task branches, commits throughout, and GitHub pull requests
created, checked and merged with `gh` (since 2026-10-25; local PR records in
`docs/reviews/` are history). Follow `docs/dev/git-workflow.md`; no extra approval is
needed within the requested task for: creating branches, committing, pushing task
branches, opening pull requests, and merging them once CI is green.

- Keep `main` integrated and use short-lived task branches from `origin/main`.
  Merge pull requests by rebase or squash (`gh pr merge --rebase` or `--squash`);
  `main` takes no merge commits.
- Make small meaningful checkpoint commits; do not save all work for one final
  commit. Use `chore:`, `docs:`, `feat:`, `fix:`, or `test:` prefixes.
- Before each commit inspect status, diff, staged diff, and recent history. Stage
  explicit intended paths and run `git diff --cached --check`.
- Before opening a pull request inspect the full branch range and run applicable
  checks; put honest review/check results in the pull request description.
- Use native Git tools for history, diffs, worktrees, merge-base, and recovery when
  useful. Use `gh` for GitHub operations (pull requests, checks, runs).
- Do not alter Git config, bypass hooks, amend commits, reset user work, or
  force-push, push directly to `main`, or change repository settings without explicit
  permission. Fix failures in new commits.
- Do not merge `main` into a task branch. If its base becomes stale, stop and
  reconcile deliberately rather than rewriting existing history by default.

## Local material and dependencies

- Keep packages, extracted executables/assets, translated game source, byte
  fixtures, game-derived data manifests, app packages, and build outputs under
  ignored paths documented in `README.md`.
- Track project-owned tools and non-game-derived documentation/configuration.
  Do not add game bytes to tests, patches, commit messages, or review records.
  One exception, decided by the owner on 2026-12-27: the nine black and white portraits in
  `p3d_portrait_data.c`, drawn from the game's 3D models (`docs/dev/combined-games.md`).
- Record third-party revisions and retain licenses/notices before incorporating
  code. Reference code is not automatically reusable under one project license.
- Inspect dependency downloads before execution and pin selected sources. New
  external tools beyond the approved skill setup should be explained to the user
  before installation. Never silently switch/download Go toolchains.

## Skills

Project-local skills live under `.opencode/skills/`. Consult the relevant skill
for dump intake, bounded AOT slices, Apple builds, or pull request integration. Read
`.opencode/skills/README.md` for provenance and validation status. Restart OpenCode
after changing skills; the running session does not automatically discover them.
