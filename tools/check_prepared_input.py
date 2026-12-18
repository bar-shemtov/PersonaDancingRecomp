"""Compare prepared ELF bytes with original SELF records, then decode an entry sample.

Uses direct struct decoding and installed LLVM, not the intake parser. Outputs
containing game-derived material stay under ignored local paths.
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def require(condition: bool, description: str) -> None:
    if not condition:
        raise ValueError(description)


def decoder_object(sample: bytes, address: int) -> bytes:
    """Wrap an exact byte sample in sections for objdump, without modifying input."""
    names = b"\0.text\0.shstrtab\0"
    names_offset = 64 + len(sample)
    section_offset = (names_offset + len(names) + 7) & ~7
    output = bytearray(section_offset + 3 * 64)
    ident = b"\x7fELF\x02\x01\x01" + bytes(9)
    struct.pack_into("<16sHHIQQQIHHHHHH", output, 0, ident, 1, 62, 1,
                     0, 0, section_offset, 0, 64, 0, 0, 64, 3, 2)
    output[64:64 + len(sample)] = sample
    output[names_offset:names_offset + len(names)] = names
    struct.pack_into("<IIQQQQIIQQ", output, section_offset + 64,
                     1, 1, 6, address, 64, len(sample), 0, 0, 1, 0)
    struct.pack_into("<IIQQQQIIQQ", output, section_offset + 128,
                     7, 3, 0, 0, names_offset, len(names), 0, 0, 1, 0)
    return bytes(output)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--extracted", type=Path, required=True)
    parser.add_argument("--inventory", type=Path,
                        help="optional: package inventory, when the manifest was prepared with --package")
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    try:
        destination = args.output_dir.resolve()
        require(destination.is_relative_to(ROOT / "local"), "Check outputs must stay under local/")
        require(not destination.exists(), "Check output already exists")
        manifest = json.loads(args.manifest.read_text())
        if args.inventory is not None:
            require(manifest.get("package") is not None, "--inventory needs a manifest prepared with --package")
            inventory = json.loads(args.inventory.read_text())
            original_package = next(p for p in inventory["packages"] if p["path"] == manifest["package"]["path"])
            require(original_package["sha256"] == manifest["package"]["sha256"], "Package changed since initial inventory")
        results = []
        sample = None
        for record in manifest["executable_inventory"]:
            if not record["translation_ready"]:
                results.append({"path": record["path"], "status": "blocked", "reason": record["blocker"]})
                continue
            source = (args.extracted / record["path"]).read_bytes()
            elf = Path(record["elf_path"]).read_bytes()
            require(hashlib.sha256(source).hexdigest() == record["sha256"], "Original executable hash changed")
            require(hashlib.sha256(elf).hexdigest() == record["elf_sha256"], "Prepared ELF hash changed")
            phoff = struct.unpack_from("<Q", elf, 32)[0]
            phnum = struct.unpack_from("<H", elf, 56)[0]
            programs = [struct.unpack_from("<IIQQQQQQ", elf, phoff + i * 56) for i in range(phnum)]
            matches = 0
            if source[:4] == b"O\x15=\x1d":
                count = struct.unpack_from("<H", source, 24)[0]
                base = 32 + count * 32
                require(elf[:phoff + phnum * 56] == source[base:base + phoff + phnum * 56], "ELF headers differ from embedded source")
                for index in range(count):
                    flags, offset, length, memory = struct.unpack_from("<QQQQ", source, 32 + index * 32)
                    if not flags & 0x800:
                        continue
                    require(not flags & 10, "Encrypted/compressed segment was accepted")
                    program = programs[(flags >> 20) & 0xfff]
                    require(length == memory == program[5], "Source and ELF segment sizes disagree")
                    require(elf[program[2]:program[2] + length] == source[offset:offset + length], "ELF segment differs from source")
                    matches += 1
                declared = struct.unpack_from("<Q", source, 16)[0]
                mapping = record["self_layout"]["trailer_mapping"]
                if mapping:
                    program = programs[mapping["program_index"]]
                    require(program[0] == 0x6fffff01 and program[5] == len(source) - declared,
                            "Trailer metadata size/type mismatch")
                    require(elf[program[2]:program[2] + program[5]] == source[declared:], "Metadata trailer differs from source")
            else:
                require(source == elf, "Plain ELF was changed during preparation")
            results.append({"path": record["path"], "status": "source-bytes-match",
                            "mapped_segment_comparisons": matches})
            if record["role"] == "primary":
                entry = struct.unpack_from("<Q", elf, 24)[0]
                code = next(p for p in programs if p[0] == 1 and p[1] & 1 and p[3] <= entry < p[3] + p[5])
                offset = code[2] + entry - code[3]
                sample = elf[offset:min(offset + 64, code[2] + code[5])]
                entry_address = entry
                imports = len(record["dynamic"].get("imports", []))
                libraries = len(record["dynamic"].get("needed_libraries", []))
                modules = len(record["dynamic"].get("needed_modules", []))
        require(sample is not None, "Primary executable is not ready for entry decoding")
        destination.mkdir(parents=True)
        witness = destination / "entry-sample.o"
        witness.write_bytes(decoder_object(sample, entry_address))
        result = subprocess.run(["xcrun", "llvm-objdump", "--disassemble",
                                 "--no-show-raw-insn", str(witness)],
                                text=True, capture_output=True, check=True)
        lines = [line.strip() for line in result.stdout.splitlines()
                 if re.match(r"^\s*[0-9a-f]+:\s+[a-z]", line)]
        require(len(lines) >= 3, "Entry sample has too few decodable instructions")
        (destination / "entry-decode.txt").write_text(result.stdout + result.stderr)
        report = {"manifest": str(args.manifest), "package_hash_matches_initial_inventory": True if args.inventory is not None else None,
                  "checker": {"path": "tools/check_prepared_input.py",
                              "sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
                              "revision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
                              "source_status": subprocess.check_output(
                                  ["git", "status", "--porcelain", "--", "tools/check_prepared_input.py"],
                                  cwd=ROOT, text=True).strip()},
                  "executables": results, "entry": hex(entry_address), "sample_bytes": len(sample),
                  "decoded_instruction_lines": len(lines), "decoder_diagnostics": result.stderr,
                  "imports": imports, "needed_libraries": libraries, "needed_modules": modules,
                  "sample_object": str(witness),
                  "decoder": subprocess.check_output(["xcrun", "llvm-objdump", "--version"], text=True),
                  "scope": "source byte correspondence and bounded syntax sample; not semantic correctness"}
        (destination / "checks.json").write_text(json.dumps(report, indent=2) + "\n")
        package_note = "Package hash matches initial inventory" if args.inventory is not None else "No package inventory given"
        print(f"{package_note}; {sum(r['status'] == 'source-bytes-match' for r in results)} executable images match source bytes")
        print(f"Entry {entry_address:#x}: {len(sample)}-byte sample, {len(lines)} decoded lines; decoder diagnostics: {bool(result.stderr)}")
        print(f"Primary dynamic inventory: {imports} imports; {libraries} needed libraries; {modules} needed modules")
        print(f"Evidence: {destination}; semantic correctness not checked")
        return 0
    except (ValueError, OSError, StopIteration, KeyError, struct.error, subprocess.SubprocessError) as error:
        print(f"Prepared-input check failed: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
