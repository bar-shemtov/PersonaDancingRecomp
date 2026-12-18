"""Save bounded guest-code disassembly with installed LLVM under ignored paths."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

from check_prepared_input import decoder_object

ROOT = Path(__file__).resolve().parents[1]


def number(value: str) -> int:
    return int(value, 0)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--offset", type=number, required=True)
    parser.add_argument("--address", type=number, required=True)
    parser.add_argument("--size", type=number, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        destination = args.output.resolve()
        if not destination.is_relative_to(ROOT / "local") or destination.exists():
            raise ValueError("Choose a fresh local/ disassembly destination")
        if not 0 < args.size <= 65536 or args.offset < 0 or args.offset + args.size > args.input.stat().st_size:
            raise ValueError("Requested code range is invalid or exceeds budget")
        with args.input.open("rb") as stream:
            stream.seek(args.offset)
            data = stream.read(args.size)
        destination.mkdir(parents=True)
        witness = destination / "guest-code.o"
        witness.write_bytes(decoder_object(data, args.address))
        command = ["xcrun", "llvm-objdump", "--disassemble", "--x86-asm-syntax=intel", str(witness)]
        result = subprocess.run(command, text=True, capture_output=True, check=True)
        (destination / "disassembly.txt").write_text(result.stdout + result.stderr)
        (destination / "range.json").write_text(json.dumps({
            "input": str(args.input), "offset": args.offset, "guest_address": hex(args.address),
            "size": args.size, "range_sha256": hashlib.sha256(data).hexdigest(), "command": command,
            "scope": "bounded syntax evidence; not function validity or semantic proof"}, indent=2) + "\n")
        print(f"Disassembly: {destination / 'disassembly.txt'}")
        return 0
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"Guest-code inspection failed: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
