# Documentation instructions

- Read root `AGENTS.md`. Keep documents in English, concise, and evidence-based.
- Distinguish observed source, historical artifacts, fresh test results,
  hypotheses, and future work. Reference README claims are not verified behavior.
- Use repository-relative paths and pinned source revisions in durable documents.
- Update milestone status only after its stated acceptance checks are met. Keep
  known blockers and the next actionable gate visible.
- Record consequential architecture choices in numbered `decisions/` files.
- Record scope, checks, limits and review findings in the GitHub pull request
  per `dev/git-workflow.md`. State whether review was self or independent.
  Keep `reviews/` as historical evidence. Update `dev/agent-handoff.md` when
  the current priorities, verification status or next steps change.
- Record what stays unfinished, untested or fragile in `dev/open-work.md`, and remove
  an entry with the change that settles it.
- Do not embed game bytes/assets, secrets, or signing data. Hashes, counts,
  addresses, and format descriptions may document provenance without game data.
