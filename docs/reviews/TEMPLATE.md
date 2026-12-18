<!-- Historical template for local PR records (0001-0025). New work uses GitHub pull requests: see docs/dev/git-workflow.md. -->
# Local PR NNNN — Topic

- Branch: `<task-branch>`
- Reviewer: `<self-review or independent reviewer identity>`
- Date: `<YYYY-MM-DD>`

## Scope and acceptance

Describe the bounded task and observable acceptance checks.

## Changes

Summarize all meaningful commits/components in the branch.

## Verification

| Check / command | Actual result | Limits |
| --- | --- | --- |
| `<command>` | `<observed result>` | `<what it does not establish>` |

## Review findings

Record resolved issues and any remaining blockers. Do not imply independent
review, execution, or correctness checks that were not performed.

## Integration decision

`Ready` only after acceptance/checks pass. Identify the intended serial merge and
any unrelated user changes to preserve. The merge commit records the final branch
tip through its second parent, so no self-referential commit hash is necessary.
