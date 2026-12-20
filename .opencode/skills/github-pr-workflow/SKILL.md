---
name: github-pr-workflow
description: Integrate Persona Dancing work through task branches, meaningful checkpoint commits and GitHub pull requests created, checked and merged with the gh CLI. Use when starting a task branch, committing checkpoints, opening or reviewing a pull request, or merging into main.
---

# GitHub pull request integration

Read root `AGENTS.md`, `docs/AGENTS.md`, and `docs/dev/git-workflow.md`. Task branches,
commits, pushing task branches, and opening and merging pull requests with `gh` have
standing user authorization within a requested task. Local PR records in
`docs/reviews/` are history (0001-0025); new reviews live in the pull request.

## Workflow

1. Inspect status, unstaged/staged diffs, recent history, branches, and `origin/main`.
   Preserve unfamiliar/untracked user work; never reset/stash it without deliberate
   authorization. Use a worktree if isolation is useful.
2. `git fetch origin` and start a short-lived named branch from current `origin/main`
   (`git switch -c <type>/<topic> origin/main`); define bounded acceptance.
3. Make meaningful commits throughout. Before every commit inspect status, diff,
   staged diff, and `git log --oneline -10`; stage only explicit intended paths and
   run `git diff --cached --check`. Fix failures in new commits.
4. Review all branch commits and the `origin/main...HEAD` diff, run checks
   appropriate to the scope, and record actual results and limits.
5. Push the branch (`git push -u origin <branch>`) and open the pull request with
   `gh pr create --base main` using the body layout in `docs/dev/git-workflow.md`
   (scope, changes, verification table with real results, review findings, honest
   self-review label, Claude Code footer only when applicable). Never put game data, personal paths or secrets in
   a PR, commit message or comment.
6. Wait for CI (`gh pr checks <n> --watch`). Fix failures with new commits on the
   branch. Never merge red CI or merge `main` into the task branch. If the base
   moved, review the intervening changes and reconcile as described in
   `docs/dev/git-workflow.md`. Report any base change and recheck CI.
7. Merge by rebase (keeps the checkpoint commits) or squash (one commit); `main` takes
   no merge commits: `gh pr merge <n> --rebase --delete-branch`, or
   `gh pr merge <n> --squash --delete-branch --subject "<type>: <outcome> (#<n>)"`.
   Then `git switch main && git pull --ff-only` and verify with `git log --oneline -5`.

## Output and boundaries

Report the branch, checkpoint commits, PR URL, check results, merged commits, and final
status. Pushing `main` directly, force-pushing, changing repository settings or
visibility, deleting other people's branches, and creating releases or tags need
explicit permission. Never change Git config, bypass hooks, amend published commits,
or erase history without explicit permission.
