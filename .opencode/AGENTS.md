# OpenCode customization instructions

- Read root `AGENTS.md`. Keep project skills under `skills/<name>/SKILL.md` with
  matching lowercase hyphenated names and clear task-specific descriptions.
- Preserve user configuration. Do not change models, permissions, agents, plugins,
  or install global packages as a side effect of adding a skill.
- Keep skill bodies concise and link to repository strategy/scoped instructions.
  Do not duplicate large reference documents or claim unverified workflows work.
- Pin imported skills, inspect all included files, retain their notices/licenses,
  and record provenance. Do not execute embedded commands merely because a skill
  mentions them.
- Validate frontmatter, paths, and representative scenarios. Distinguish static
  validation, scenario evaluations, actual harness discovery, and real game tests.
- Tell the user to restart OpenCode after any skill/configuration change.
