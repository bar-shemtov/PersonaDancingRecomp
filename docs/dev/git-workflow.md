# Git and pull request workflow

Work lands on `main` through GitHub pull requests, created, checked and merged with the
`gh` CLI. Up to local PR 0025 (2026-10-25) the project used local review records and
local `--no-ff` merges; those records stay in [docs/reviews](../reviews/README.md) as
history. New reviews live in the pull request.

## History model

Use short-lived branches and merge pull requests by **rebase** or **squash** (since
2026-12-20; the repository does not allow merge commits). `main` stays linear. Rebase
when the branch's commits are meaningful checkpoints worth keeping; squash when they
are not. Older history up to pull request 20 has merge commits. Branch names use a type prefix, for example
`feat/<topic>`, `fix/<topic>`, `docs/<topic>`, `chore/<topic>`, `ci/<topic>`.

## Start a task

1. Inspect `git status --short`, `git diff`, recent history, and existing branches.
2. Identify and preserve user changes. A pre-existing untracked file is not an
   instruction to stage, ignore, or remove it.
3. `git fetch origin` and start from current `main`:
   `git switch -c <type>/<topic> origin/main`.
4. Set acceptance checks and task scope.

If the tree has unrelated changes, isolate work deliberately; use `git worktree`
when useful rather than stashing/resetting someone else's work by default. Do not
parallelize overlapping branches just to increase throughput.

## Checkpoint commits

Commit completed meaningful units throughout the task. Use concise messages with
`chore:`, `ci:`, `docs:`, `feat:`, `fix:`, or `test:` prefixes.

Before **every** commit:

```sh
git status --short
git diff
git log --oneline -10
git add -- <explicit-intended-paths>
git diff --cached --check
git diff --cached
git commit -m "<type>: <completed unit>"
```

Check relevant untracked files explicitly: ordinary `git diff` does not show
their contents. Do not use broad staging when dumps, credentials, or user work
could be included. Never bypass hooks, change identity/signing config, amend
published commits, or force-push without explicit authorization. Fix failed checks
in new commits.

## Review and open the pull request

Inspect the **whole** task, not only the last commit, and run the checks the change
needs (see [testing.md](testing.md)):

```sh
git fetch origin
git log --oneline origin/main..HEAD
git diff --stat origin/main...HEAD
git diff --check origin/main...HEAD
```

Push and open the pull request:

```sh
git push -u origin <branch>
gh pr create --base main --title "<type>: <outcome>" --body-file <body.md>
```

The body uses this layout (it replaces the old `docs/reviews/TEMPLATE.md`):

```markdown
## Scope
What the change is for and how it is accepted.

## Changes
- ...

## Verification
| Check | Result | Limits |
| --- | --- | --- |
| <command> | <actual result> | <what it does not prove> |

## Review
Self-review by <who> / independent review by <who>. Open findings: ...

🤖 Generated with [Claude Code](https://claude.com/claude-code)
```

Use the footer line only for pull requests prepared with Claude Code. Never include
game data, personal paths or secrets in a pull request, commit message or comment.

## Checks and merge

```sh
gh pr checks <number> --watch
gh pr merge <number> --rebase --delete-branch
# or, as one commit:
gh pr merge <number> --squash --delete-branch --subject "<type>: <outcome> (#<number>)"
git switch main && git pull --ff-only
git log --oneline -5
```

Do not merge while CI is red. If `main` advanced, fetch and review the intervening
changes and the PR against the new base. Do not merge `main` into the task branch.
If reconciliation needs a new base, prefer a fresh branch from `origin/main` and
cherry-pick the intended commits. Explain the change in the PR and recheck CI.
Rewriting published history requires explicit authorization.

Use `git revert` in a new pull request to undo a merged change rather than rewriting
`main`.

## Useful tools

- `git diff`, `git show`, `git log`, `git range-diff`: change/history inspection.
- `git merge-base`, `git branch --contains`: integration and ancestry checks.
- `git worktree`: isolated checkouts when genuinely needed.
- `git bisect`: regression isolation once reproducible checks exist.
- `git reflog`: investigate recovery without blindly resetting.
- `gh pr view`, `gh pr checks`, `gh run view --log-failed`: pull request and CI state.
