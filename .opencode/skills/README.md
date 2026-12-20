# Project-local skills

OpenCode discovers `skills/<name>/SKILL.md` under this directory. No project
configuration or global installation is required for these default locations.
**Quit and restart OpenCode** after installation or modification.

| Skill | Ownership | Intended task |
| --- | --- | --- |
| `ps4-dump-intake` | Project-authored | Inventory/validate extracted PS4 inputs |
| `ps4-aot-slice` | Project-authored | Generate and verify bounded real AMD64 slices |
| `apple-aot-build` | Project-authored | macOS/simulator/iPhoneOS builds and evidence |
| `github-pr-workflow` | Project-authored | Checkpoint commits, GitHub pull requests with `gh`, rebase or squash merges (replaced `local-pr-workflow` on 2026-10-25) |
| `binary-analysis-patterns` | Imported, MIT | General disassembly/control-flow recognition |

## Imported skill provenance

- Repository: `https://github.com/wshobson/agents`
- Revision: `46891e7e60da0e52baf1050b7b6391b64e84c6d9`
- Source directory: `plugins/reverse-engineering/skills/binary-analysis-patterns/`
- Files: unmodified `SKILL.md`, `references/details.md`; repository `LICENSE`
  copied alongside the skill. See `binary-analysis-patterns/UPSTREAM.md`.
- Reviewed during setup: approximately 10.5K skill installs; source repository
  approximately 40.3K stars. These are selection signals, not correctness evidence.

Imported assembly examples are analysis hints, not an executable specification.
Check actual PS4 guest ABI/instruction effects. For example, BSR's zero-input
case and signed-modulo behavior need more care than a short idiom example shows;
Apple ARM64 ABI details must come from the native wrapper's actual ABI.

## Validation

- Structural validation: names/descriptions, local paths, provenance, and notices.
  Run `python3 tools/check_foundation.py` from the repository root.
- Scenario prompts: `evals/scenarios.json`; read-only evaluations can exercise
  boundary decisions without downloading dependencies or touching real dumps.
- Keep behavioral evaluation outputs under ignored `local/skill-validation/`.
- Actual runtime discovery requires an OpenCode restart. No game extraction,
  translation, compilation, or device execution is established by skill checks.

The foundation review records what was actually checked. These skills are initial
workflow drafts; improve them from real M1/M2/M3 results rather than claiming
general benchmarked reliability.

See `.opencode/skills/VALIDATION.md` for the initial scenario results and their limits.
