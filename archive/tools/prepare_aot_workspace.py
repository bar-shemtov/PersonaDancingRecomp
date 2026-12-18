"""Prepare an offline, provenance-pinned translator subset without changing references."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
REVISION = "63510f6384ba362af89491900f631172483b5eea"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        source = args.reference.resolve()
        output = args.output.resolve()
        if not output.is_relative_to(ROOT / "local") or output.exists():
            raise ValueError("Choose a fresh ignored local/ workspace")
        revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=source, text=True).strip()
        if revision != REVISION or subprocess.check_output(["git", "status", "--porcelain"], cwd=source):
            raise ValueError("Reference must be clean at the audited revision")
        output.mkdir(parents=True)
        for directory in ("pkg/elfloader", "pkg/disasm", "pkg/lifter", "vendor"):
            shutil.copytree(source / directory, output / directory)
        shutil.copy2(source / "LICENSE", output / "LICENSE")
        shutil.copytree(ROOT / "tools/aot_slice", output / "cmd/slice")
        # This is a new integration module, not a modified reference go.mod.
        (output / "go.mod").write_text(
            "module ps4-recomp\n\ngo 1.26.6\n\nrequire golang.org/x/arch v0.31.0\n")
        files = {}
        for path in sorted(output.rglob("*")):
            if path.is_file():
                files[str(path.relative_to(output))] = hashlib.sha256(path.read_bytes()).hexdigest()
        manifest = {"reference": "https://github.com/wie-project/PS4Recomp", "revision": revision,
                    "reference_go_requirement": "1.27.1", "integration_go_requirement": "1.26.6",
                    "decoder": "vendored golang.org/x/arch v0.31.0; Go 1.26.0 requirement",
                    "packages": ["elfloader", "disasm", "lifter"], "files_sha256": files,
                    "status": "prepared; compatibility must be checked by build/test/vet"}
        (output / "workspace-provenance.json").write_text(json.dumps(manifest, indent=2) + "\n")
        print(f"Prepared {output}: pinned subset and notices retained; no dependency downloads")
        return 0
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print(f"Workspace preparation failed: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
