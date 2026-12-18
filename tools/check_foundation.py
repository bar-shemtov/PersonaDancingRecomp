"""Check foundation documents and the project's plain-scalar skill metadata."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[1]
SKILLS = ROOT / ".opencode/skills"
EXPECTED_SKILLS = {
    "ps4-dump-intake",
    "ps4-aot-slice",
    "apple-aot-build",
    "github-pr-workflow",
    "binary-analysis-patterns",
}


def main() -> int:
    errors: list[str] = []
    required = (
        "README.md", "AGENTS.md", "tools/AGENTS.md", "runtime/AGENTS.md",
        "apps/AGENTS.md", "docs/AGENTS.md", "docs/dev/strategy.md",
        "docs/dev/reference-assessment.md", "docs/dev/git-workflow.md",
        "docs/decisions/0001-apple-aot-slice.md", "docs/reviews/TEMPLATE.md",
        ".opencode/AGENTS.md", ".opencode/skills/README.md",
    )
    for name in required:
        if not (ROOT / name).is_file():
            errors.append(f"Missing required document: {name}")

    found: set[str] = set()
    for path in sorted(SKILLS.glob("*/SKILL.md")):
        text = path.read_text(encoding="utf-8")
        sections = text.split("---\n", 2)
        if len(sections) != 3 or sections[0]:
            errors.append(f"Invalid frontmatter envelope: {path.relative_to(ROOT)}")
            continue
        # This project uses only one-line, unquoted plain scalars. Fail closed
        # on other YAML forms rather than claiming to validate arbitrary YAML.
        fields: dict[str, str] = {}
        for line in sections[1].splitlines():
            match = re.fullmatch(r"([a-z][a-z-]*): (.+)", line)
            if not match or match[1] in fields:
                errors.append(f"Unsupported/duplicate metadata: {path}: {line}")
                continue
            fields[match[1]] = match[2]
        name = fields.get("name", "")
        if not re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", name) or len(name) > 64:
            errors.append(f"Invalid skill name: {path}")
        if name != path.parent.name or name in found:
            errors.append(f"Mismatched/duplicate skill name: {path}")
        found.add(name)
        if not fields.get("description", "").strip() or not sections[2].strip():
            errors.append(f"Missing description/body: {path}")
        if len(text.splitlines()) >= 500:
            errors.append(f"Skill exceeds intended body budget: {path}")
    if found != EXPECTED_SKILLS:
        errors.append(f"Unexpected skill set: {sorted(found)}")

    imported = SKILLS / "binary-analysis-patterns"
    provenance = json.loads((imported / "provenance.json").read_text())
    if not re.fullmatch(r"[0-9a-f]{40}", provenance["revision"]):
        errors.append("Imported skill revision is not pinned")
    for entry in provenance["files"]:
        path = imported / entry["local"]
        data = path.read_bytes()
        blob = b"blob " + str(len(data)).encode("ascii") + b"\0" + data
        if hashlib.sha1(blob).hexdigest() != entry["git_blob_sha1"]:
            errors.append(f"Imported source differs from recorded blob: {path}")

    scenarios = json.loads((SKILLS / "evals/scenarios.json").read_text())["evals"]
    ids: set[int] = set()
    exercised: set[str] = set()
    for scenario in scenarios:
        if scenario["id"] in ids:
            errors.append(f"Duplicate scenario ID: {scenario['id']}")
        ids.add(scenario["id"])
        exercised.update(scenario["skills"])
        if not set(scenario["skills"]) <= found:
            errors.append(f"Unknown scenario skill: {scenario['name']}")
        if not scenario["prompt"] or not scenario["assertions"]:
            errors.append(f"Incomplete scenario: {scenario['name']}")
    if exercised != EXPECTED_SKILLS - {"binary-analysis-patterns"}:
        errors.append("Scenario prompts do not cover all project-authored skills")

    documents = [ROOT / "README.md", ROOT / "AGENTS.md", ROOT / ".opencode/AGENTS.md"]
    documents.extend(SKILLS.rglob("*.md"))
    for directory in ("docs", "tools", "runtime", "apps", "archive", "tests"):
        documents.extend((ROOT / directory).rglob("*.md"))
    links = 0
    for path in documents:
        text = path.read_text(encoding="utf-8")
        for target in re.findall(r"\[[^\]]+\]\(([^)]+)\)", text):
            if "://" in target or target.startswith("#"):
                continue
            destination = target.split("#", 1)[0]
            links += 1
            if not (path.parent / destination).exists():
                errors.append(f"Broken local link in {path.relative_to(ROOT)}: {target}")

    if errors:
        for error in errors:
            print(f"FAIL: {error}")
        return 1
    print(f"PASS: {len(found)} skills; {len(scenarios)} scenarios; "
          f"{len(documents)} Markdown files; {links} local links; "
          f"{len(provenance['files'])} imported blob hashes")
    print("Limits: static checks only; no harness discovery or game build verified.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
