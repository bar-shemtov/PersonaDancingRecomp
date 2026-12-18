# Initial skill validation

Date: 2026-10-10. Scope: initial project-local skill setup, not game functionality.

## Structural checks

`python3 tools/check_foundation.py` checks required guidance, the five skill names/
descriptions, plain-scalar frontmatter, body budgets, local Markdown links, scenario
coverage, and three imported source/license Git blob hashes. It has no external
Python dependencies and is not a general YAML/OpenCode configuration validator.

The imported skill and supporting reference match pinned upstream blobs. License
text is retained with only final whitespace/newline normalization, documented in
the provenance manifest. No upstream scripts/plugins were installed or executed.

## Read-only scenarios

Prompts and assertions are tracked in `.opencode/skills/evals/scenarios.json`.
Each scenario was answered by two fresh subagents: one reading the relevant
project skill(s), and a baseline reading the same applicable project guidance
without the skills. Delegation was bounded to the skill-creation evaluation
workflow; agents did not change this repository or perform game operations.

| Scenario | With skills | Guidance-only baseline |
| --- | --- | --- |
| Encrypted SELF input after PKG extraction | 3/3 assertions | 3/3 assertions |
| Simulator-only build, shim body, zero-returning import | 4/4 assertions | 4/4 assertions |
| Stale branch base, untracked user config, local review | 4/4 assertions | 4/4 assertions |

Responses and evidence-based grading are retained under ignored
`local/skill-validation/iteration-1/`. The author graded the responses; this is
not independent repository review. Both conditions passed all 11 assertions,
so these checks demonstrate boundary consistency, not incremental effectiveness.
No token/timing figures were supplied by the task tool; none were fabricated.

A standalone human-review viewer was generated using the installed skill-creator
viewer at `local/skill-validation/iteration-1/review.html`. Human feedback has not
yet been collected. No background server was started.

## Limits and follow-up

- OpenCode's live skill discovery still requires a restart; no trigger benchmark.
- No actual extraction, translation, native game-code build, signing, or execution.
- The imported assembly patterns were reviewed as guidance, not executed as tests.
- Improve workflows using real M1/M2/M3 outcomes and user feedback. The current
  scenarios primarily check explicit guardrails shared with the work instructions.
