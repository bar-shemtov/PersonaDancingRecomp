# Contributing

This project recompiles a game you must own. It never contains game code, assets or keys: do not
add game bytes to tests, patches, commit messages or reviews (details in [AGENTS.md](AGENTS.md)).

## Set up

1. Follow [docs/dev/building.md](docs/dev/building.md); terms are explained in the
   [glossary](docs/dev/glossary.md). `python3 tools/bootstrap.py --check`
   lists what is missing.
2. Keep your packages and everything derived from them under the ignored folders (`game-files/`,
   `local/`, `generated/`, `build/`, `references/`).

## Layout

`apps/` app sources, `runtime/` host runtime (boot overlay, GPU stack, modules), `tools/` entry
points and the Go build driver, `tests/` fixtures and tests, `docs/user` and `docs/dev` documents,
`docs/decisions` numbered decision records, `docs/reviews` historical local PR records, `archive/` superseded
material. References to `local/` paths in tracked documents and comments point to the maintainer's
ignored working folders (logs, checkpoints, the patched translator checkout); they are not part of
the repository.

## Checks

Run the checks that fit your change; the full list with commands is in
[docs/dev/testing.md](docs/dev/testing.md). Before a commit that touches tools, docs or the overlay:

```sh
python3 tools/check_foundation.py
python3 tools/refresh_boot_overlay.py --check
python3 tools/build_ps4gpu.py check-patch
```

## Commits and review records

Use short-lived task branches, small commits with `chore:`, `ci:`, `docs:`, `feat:`, `fix:` or
`test:` prefixes, and a GitHub pull request against `main` whose description records the scope,
changes, actual check results and review. CI must be green before merging; pull requests are
merged by rebase or squash. The full procedure is [docs/dev/git-workflow.md](docs/dev/git-workflow.md).
State honestly whether a review was a self-review.

## Rules that matter

- Generated game CPU code is native ahead-of-time code. No runtime code generation or JIT.
- Unsupported instructions, imports and dispatch targets stop with a diagnostic; never skip them.
- Third-party code: record the revision and keep its license (`THIRD_PARTY_NOTICES.md`).
- The project is GPL-2.0-only (`LICENSE`).
