"""Defensive PS4 package inventory and plaintext ELF/SELF preparation.

This tool does not extract or decrypt packages or executables and does not execute
guest code. `prepare` works on a game folder the user has already extracted and
decrypted; encrypted input is reported, not interpreted. Format references are in
docs/dev/game-intake.md.
"""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]
MAX_METADATA = 64 * 1024 * 1024
MAX_ELF = 512 * 1024 * 1024
EXPECTED_TITLES = {"P3D": "CUSA12636", "P5D": "CUSA12380", "P4D": "CUSA12112"}


class FormatError(ValueError):
    pass


def checked_range(offset: int, size: int, limit: int, label: str) -> None:
    if offset < 0 or size < 0 or offset > limit or size > limit - offset:
        raise FormatError(f"{label}: range {offset:#x}+{size:#x} exceeds {limit:#x}")


def span(data: bytes | bytearray, offset: int, size: int, label: str) -> bytes:
    checked_range(offset, size, len(data), label)
    return bytes(data[offset:offset + size])


def unpack(fmt: str, data: bytes | bytearray, offset: int, label: str) -> tuple:
    return struct.unpack(fmt, span(data, offset, struct.calcsize(fmt), label))


def sha256(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def cstring(data: bytes, offset: int, limit: int, label: str) -> str:
    checked_range(offset, 1, limit, label)
    end = data.find(b"\0", offset, limit)
    if end < 0:
        raise FormatError(f"{label}: unterminated string")
    try:
        return data[offset:end].decode("utf-8")
    except UnicodeDecodeError as error:
        raise FormatError(f"{label}: invalid UTF-8") from error


def parse_sfo(data: bytes) -> dict:
    magic, version, keys, values, count = unpack("<4sIIII", data, 0, "SFO header")
    if magic != b"\0PSF" or version != 0x101 or count > 4096:
        raise FormatError("Unsupported SFO header/version/count")
    table_end = 20 + count * 16
    if not table_end <= keys <= values <= len(data):
        raise FormatError("SFO tables overlap or exceed file")
    result = {}
    for index in range(count):
        key, kind, length, capacity, offset = unpack(
            "<HHIII", data, 20 + index * 16, "SFO entry")
        name = cstring(data, keys + key, values, "SFO key")
        if name in result or length > capacity:
            raise FormatError("Duplicate SFO key or value exceeds capacity")
        checked_range(values + offset, capacity, len(data), "SFO value capacity")
        value = span(data, values + offset, length, "SFO value")
        if kind == 0x404 and length == 4:
            result[name] = struct.unpack("<I", value)[0]
        elif kind == 0x204:
            if not value or not value.endswith(b"\0"):
                raise FormatError(f"SFO text {name}: missing terminator")
            try:
                result[name] = value.rstrip(b"\0").decode("utf-8")
            except UnicodeDecodeError as error:
                raise FormatError(f"SFO text {name}: invalid UTF-8") from error
        elif kind == 0x004:
            result[name] = {"binary_length": length,
                            "sha256": hashlib.sha256(value).hexdigest()}
        else:
            raise FormatError(f"Unsupported SFO type/size for {name}: {kind:#x}/{length}")
    return result


def inspect_pkg(path: Path, with_hash: bool = False) -> dict:
    size = path.stat().st_size
    with path.open("rb") as stream:
        header = stream.read(0x1000)
        if len(header) != 0x1000 or header[:4] != b"\x7fCNT":
            raise FormatError(f"{path}: truncated or invalid PKG header")
        count, = unpack(">I", header, 0x10, "PKG entry count")
        table, = unpack(">I", header, 0x18, "PKG table offset")
        declared, = unpack(">Q", header, 0x430, "PKG declared size")
        if count > 100000 or declared != size:
            raise FormatError("PKG count exceeds budget or declared size differs from file")
        checked_range(table, count * 32, size, "PKG entry table")
        content_id = header[0x40:0x64].rstrip(b"\0").decode("ascii")
        if not re.fullmatch(r"[A-Z]{2}[0-9]{4}-CUSA[0-9]{5}_[0-9]{2}-[A-Z0-9_]{16}", content_id):
            raise FormatError(f"Unsupported PKG content ID: {content_id!r}")
        ranges = {}
        for label, location in (("body", 0x20), ("content", 0x30), ("pfs_image", 0x410)):
            offset, length = unpack(">QQ", header, location, f"PKG {label}")
            checked_range(offset, length, size, f"PKG {label}")
            ranges[label] = {"offset": offset, "size": length}
        cache, = unpack(">I", header, 0x43c, "PKG PFS cache")
        if cache * 2 > 256 * 1024 * 1024:
            raise FormatError("PKG PFS cache exceeds initial extractor memory budget")
        stream.seek(table)
        entries_data = stream.read(count * 32)
        entries = []
        ids = set()
        sfo = None
        for index in range(count):
            entry_id, name_offset, flags1, flags2, offset, length, _ = unpack(
                ">IIIIIIQ", entries_data, index * 32, "PKG entry")
            checked_range(offset, length, size, f"PKG entry {entry_id:#x}")
            if entry_id in ids or length > MAX_METADATA:
                raise FormatError("Duplicate PKG entry or metadata exceeds budget")
            ids.add(entry_id)
            entries.append({"id": hex(entry_id), "filename_offset": name_offset,
                            "flags1": hex(flags1), "flags2": hex(flags2),
                            "offset": offset, "size": length})
            if entry_id == 0x1000:
                stream.seek(offset)
                sfo = parse_sfo(stream.read(length))
        if sfo is None:
            raise FormatError("PKG has no plaintext param.sfo entry")
        title = content_id[7:16]
        if sfo.get("TITLE_ID") != title:
            raise FormatError("PKG content ID and SFO TITLE_ID disagree")
    return {"path": str(path), "bytes": size, "sha256": sha256(path) if with_hash else None,
            "hash_status": "full-file" if with_hash else "not-computed",
            "content_id": content_id, "title_id": title, "sfo": sfo,
            "content_type": unpack(">I", header, 0x74, "content type")[0],
            "content_flags": hex(unpack(">I", header, 0x78, "content flags")[0]),
            "pfs_cache_size": cache, "ranges": ranges, "entries": entries,
            "payload_plaintext_status": "not-established-by-metadata"}


def elf_headers(data: bytes, base: int = 0) -> tuple[dict, list[dict]]:
    fields = unpack("<16sHHIQQQIHHHHHH", data, base, "ELF header")
    ident, kind, machine, version, entry, phoff, shoff, flags, ehsize, phsize, count, shsize, shcount, shnames = fields
    if ident[:7] != b"\x7fELF\x02\x01\x01" or machine != 62 or version != 1:
        raise FormatError("Expected little-endian ELF64 AMD64")
    if ehsize != 64 or phsize != 56 or not 0 < count <= 1024 or phoff < 64:
        raise FormatError("Unsupported ELF header/program-table layout")
    checked_range(base + phoff, count * phsize, len(data), "ELF program headers")
    programs = []
    for index in range(count):
        values = unpack("<IIQQQQQQ", data, base + phoff + index * 56, "ELF program header")
        p = dict(zip(("type", "flags", "offset", "vaddr", "paddr", "filesz", "memsz", "align"), values))
        p["index"] = index
        if p["offset"] + p["filesz"] > MAX_ELF:
            raise FormatError("ELF file image exceeds 512 MiB budget")
        if p["vaddr"] + p["memsz"] > 1 << 64:
            raise FormatError("ELF virtual address range overflows AMD64")
        if p["type"] in (1, 7, 0x61000010) and p["filesz"] > p["memsz"]:
            raise FormatError("ELF initialized data exceeds memory segment")
        if p["align"] and p["align"] & (p["align"] - 1):
            raise FormatError("ELF alignment is not a power of two")
        programs.append(p)
    return {"type": hex(kind), "entry": entry, "phoff": phoff, "phnum": count,
            "section_offset": shoff, "section_count": shcount}, programs


def plaintext_image(data: bytes) -> tuple[bytes, dict]:
    if len(data) > MAX_ELF:
        raise FormatError("Executable exceeds 512 MiB budget")
    segments = []
    self_layout = None
    if data[:4] == b"\x7fELF":
        header, programs = elf_headers(data)
        image = data
        container = "ELF"
    elif data[:4] == b"O\x15=\x1d":
        span(data, 0, 32, "SELF header")
        if data[6] != 1:
            raise FormatError("Unsupported SELF byte order")
        declared, = unpack("<Q", data, 16, "SELF declared size")
        count, = unpack("<H", data, 24, "SELF segment count")
        if not 32 <= declared <= len(data) or count > 4096:
            raise FormatError("SELF declared size exceeds input or segment budget exceeded")
        trailer = data[declared:]
        self_layout = {"declared_size": declared, "actual_size": len(data),
                       "trailer_bytes": len(trailer),
                       "trailer_sha256": hashlib.sha256(trailer).hexdigest() if trailer else None,
                       "trailer_interpretation": "unmapped unless exact non-runtime PT_SCE_LIBVERSION payload",
                       "trailer_mapping": None}
        data = data[:declared]
        base = 32 + count * 32
        header, programs = elf_headers(data, base)
        header_end = header["phoff"] + len(programs) * 56
        end = max([header_end] + [p["offset"] + p["filesz"] for p in programs])
        if end > MAX_ELF:
            raise FormatError("Reconstructed ELF exceeds image budget")
        image = bytearray(end)
        image[:header_end] = span(data, base, header_end, "Embedded ELF headers")
        covered = [(0, header_end)]
        mapped = set()
        for index in range(count):
            flags, offset, size, memory_size = unpack("<QQQQ", data, 32 + index * 32, "SELF segment")
            checked_range(offset, size, len(data), "SELF segment payload")
            target = (flags >> 20) & 0xfff
            segments.append({"index": index, "flags": hex(flags), "offset": offset,
                             "size": size, "memory_size": memory_size,
                             "program_index": target, "blocked": bool(flags & 0x800),
                             "encrypted": bool(flags & 2), "compressed": bool(flags & 8)})
            if not flags & 0x800:
                continue
            if flags & 2:
                raise FormatError(f"SELF segment {index} is encrypted; plaintext required")
            if flags & 8:
                raise FormatError(f"SELF segment {index} is compressed; layout unsupported")
            if target >= len(programs) or target in mapped:
                raise FormatError("Invalid or duplicate SELF program mapping")
            p = programs[target]
            if size != memory_size or size != p["filesz"]:
                raise FormatError("Unsupported SELF blocked segment sizes")
            checked_range(p["offset"], size, len(image), "SELF destination")
            if any(size and a < p["offset"] + size and p["offset"] < b for a, b in covered):
                raise FormatError("Overlapping SELF destination segments")
            image[p["offset"]:p["offset"] + size] = span(data, offset, size, "SELF plaintext payload")
            covered.append((p["offset"], p["offset"] + size))
            mapped.add(target)
        for p in programs:
            if p["filesz"] and not any(a <= p["offset"] and p["offset"] + p["filesz"] <= b for a, b in covered):
                if (p["type"] == 0x6fffff01 and p["memsz"] == 0 and p["vaddr"] == 0
                        and p["flags"] == 0 and len(trailer) == p["filesz"]
                        and self_layout["trailer_mapping"] is None):
                    if any(a < p["offset"] + p["filesz"] and p["offset"] < b for a, b in covered):
                        raise FormatError("SELF library-version metadata overlaps mapped payload")
                    image[p["offset"]:p["offset"] + p["filesz"]] = trailer
                    covered.append((p["offset"], p["offset"] + p["filesz"]))
                    self_layout["trailer_mapping"] = {
                        "program_index": p["index"], "type": "PT_SCE_LIBVERSION",
                        "source_offset": declared, "elf_offset": p["offset"],
                        "bytes": len(trailer), "content_semantics": "not-interpreted"}
                else:
                    raise FormatError(f"SELF program {p['index']} is not backed by plaintext")
        if header["section_count"]:
            raise FormatError("SELF section reconstruction unsupported; program-only input required")
        image = bytes(image)
        container = "SELF"
    else:
        raise FormatError("Unsupported executable magic; expected ELF or PS4 SELF")
    executable = []
    for p in programs:
        checked_range(p["offset"], p["filesz"], len(image), "ELF file segment")
        if p["type"] == 1 and p["flags"] & 1 and p["filesz"]:
            code = span(image, p["offset"], p["filesz"], "ELF executable segment")
            if not any(code):
                raise FormatError("Executable segment contains only zero bytes")
            executable.append(p)
    if not executable:
        raise FormatError("No nonempty executable PT_LOAD segment")
    if header["entry"] and not any(p["vaddr"] <= header["entry"] < p["vaddr"] + p["filesz"] for p in executable):
        raise FormatError("ELF entry point is not backed by executable file bytes")
    return image, {"container": container, "architecture": "AMD64", "header": header,
                   "program_headers": programs, "self_segments": segments,
                   "self_layout": self_layout,
                   "plaintext_status": "validated-supported-layout",
                   "instruction_semantics": "not-checked"}


def dynamic_inventory(image: bytes, programs: list[dict]) -> dict:
    dynamic = next((p for p in programs if p["type"] == 2), None)
    if dynamic is None:
        return {"dynamic_status": "absent", "tls": [p for p in programs if p["type"] == 7]}
    if dynamic["filesz"] % 16:
        raise FormatError("Dynamic table is not a multiple of entry size")
    tags = []
    terminated = False
    for offset in range(dynamic["offset"], dynamic["offset"] + dynamic["filesz"], 16):
        tag, value = unpack("<QQ", image, offset, "Dynamic entry")
        tags.append({"tag": hex(tag), "value": value})
        if tag == 0:
            terminated = True
            break
    if not terminated:
        raise FormatError("Dynamic table has no DT_NULL terminator")
    values = {int(t["tag"], 16): t["value"] for t in tags}
    blob_header = next((p for p in programs if p["type"] == 0x61000000), None)
    result = {"dynamic_status": "validated", "tags": tags,
              "tls": [p for p in programs if p["type"] == 7], "imports": [],
              "needed_libraries": [], "needed_modules": []}
    if blob_header is None:
        result["orbis_symbols_status"] = "absent"
        return result
    blob = span(image, blob_header["offset"], blob_header["filesz"], "Orbis dynlib data")
    required = (0x61000035, 0x61000037, 0x61000039, 0x6100003f)
    if not all(tag in values for tag in required):
        raise FormatError("Orbis dynamic string/symbol tags missing")
    strings = span(blob, values[0x61000035], values[0x61000037], "Orbis strings")
    symbols = span(blob, values[0x61000039], values[0x6100003f], "Orbis symbols")
    if len(symbols) % 24:
        raise FormatError("Orbis symbol table size is invalid")
    for offset in range(0, len(symbols), 24):
        name, info, other, section, address, size = unpack("<IBBHQQ", symbols, offset, "Orbis symbol")
        symbol = cstring(strings, name, len(strings), "Orbis symbol name")
        if symbol and not section:
            result["imports"].append({"name": symbol, "type": info & 15, "binding": info >> 4})
    for item in tags:
        if int(item["tag"], 16) in (0x6100000f, 0x61000015):
            target = "needed_modules" if int(item["tag"], 16) == 0x6100000f else "needed_libraries"
            result[target].append({"name": cstring(strings, item["value"] & 0xffffffff,
                                                   len(strings), "Orbis dependency"),
                                   "id": item["value"] >> 48, "raw": item["value"]})
    result["orbis_symbols_status"] = "validated"
    result["symbol_count"] = len(symbols) // 24
    return result


def local_output(path: Path) -> Path:
    resolved = path.resolve()
    if not resolved.is_relative_to(ROOT / "local"):
        raise FormatError("Intake outputs must stay under ignored repository local/")
    if path.is_symlink():
        raise FormatError("Output must not be a symlink")
    return resolved


def write_json(path: Path, value: dict) -> None:
    path = local_output(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("x", encoding="utf-8") as stream:
        json.dump(value, stream, indent=2)
        stream.write("\n")


def source_provenance() -> dict:
    return {"tool": "tools/ps4_intake.py", "sha256": sha256(Path(__file__)),
            "revision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
            "source_status": subprocess.check_output(
                ["git", "status", "--porcelain", "--", "tools/ps4_intake.py"], cwd=ROOT, text=True).strip(),
            "utc": datetime.now(timezone.utc).isoformat()}


def inventory(args: argparse.Namespace) -> int:
    packages = []
    for game, title in EXPECTED_TITLES.items():
        for path in sorted((args.root / game).rglob("*.pkg")):
            record = inspect_pkg(path, with_hash=args.hash_base and path.parent == args.root / game)
            if record["title_id"] != title:
                raise FormatError(f"Unexpected package title in {game}: {path}")
            record["game"] = game
            record["role"] = "dlc" if "DLC" in path.relative_to(args.root / game).parts else "base-or-update"
            packages.append(record)
    if not packages:
        raise FormatError("No Persona packages found")
    write_json(args.output, {"schema_version": 1, "generator": source_provenance(), "packages": packages})
    for game in EXPECTED_TITLES:
        selected = [p for p in packages if p["game"] == game]
        print(f"{game}: {len(selected)} packages; metadata validated; payload plaintext not established")
    return 0


def prepare(args: argparse.Namespace) -> int:
    extracted = args.extracted.resolve()
    sfo = parse_sfo((extracted / "sce_sys/param.sfo").read_bytes())
    if sfo.get("TITLE_ID") not in EXPECTED_TITLES.values():
        raise FormatError(f"Unexpected TITLE_ID in param.sfo: {sfo.get('TITLE_ID')!r}")
    package = None
    if args.package is not None:  # optional cross-check against the user's original package metadata
        package = inspect_pkg(args.package, with_hash=True)
        if sfo.get("TITLE_ID") != package["title_id"] or sfo.get("CONTENT_ID") != package["content_id"]:
            raise FormatError("Extracted SFO identity disagrees with original package")
    elf_dir = local_output(args.elf_dir)
    manifest_path = local_output(args.manifest)
    if elf_dir.exists() or manifest_path.exists():
        raise FormatError("Preparation outputs already exist; choose fresh paths")
    paths = sorted(p for p in extracted.rglob("*") if p.name == "eboot.bin" or p.suffix in (".prx", ".sprx"))
    if extracted / "eboot.bin" not in paths:
        raise FormatError("Extracted eboot.bin missing")
    records = []
    elf_dir.mkdir(parents=True)
    for path in paths:
        if path.is_symlink() or not path.resolve().is_relative_to(extracted):
            raise FormatError("Executable path escapes extraction directory")
        record = {"path": str(path.relative_to(extracted)), "bytes": path.stat().st_size,
                  "sha256": sha256(path), "translation_ready": False,
                  "role": "primary" if path == extracted / "eboot.bin" else
                          "bundled-module" if path.relative_to(extracted).parts[0] == "sce_module" else "auxiliary"}
        try:
            if path.stat().st_size > MAX_ELF:
                raise FormatError("Executable exceeds input budget")
            image, parsed = plaintext_image(path.read_bytes())
            record.update(parsed)
            record["dynamic"] = dynamic_inventory(image, parsed["program_headers"])
            destination = elf_dir / path.relative_to(extracted).with_suffix(".elf")
            destination.parent.mkdir(parents=True, exist_ok=True)
            with destination.open("xb") as stream:
                stream.write(image)
            record.update(elf_path=str(destination), elf_sha256=hashlib.sha256(image).hexdigest(),
                          elf_bytes=len(image), translation_ready=True)
        except FormatError as error:
            record["blocker"] = str(error)
        records.append(record)
        print(f"{record['path']}: {'plaintext layout validated' if record['translation_ready'] else record['blocker']}")
    primary = next(r for r in records if r["path"] == "eboot.bin")
    manifest = {"schema_version": 1, "generator": source_provenance(), "package": package,
                "extracted_sfo": sfo, "executable_inventory": records,
                "translation_ready": primary["translation_ready"],
                "readiness_scope": "primary executable structural/plaintext validation; not instruction semantics or full boot",
                "modules_ready": all(r["translation_ready"] for r in records if r["role"] == "bundled-module"),
                "all_executable_files_ready": all(r["translation_ready"] for r in records)}
    write_json(manifest_path, manifest)
    print(f"Primary translation-ready: {manifest['translation_ready']}; manifest: {manifest_path}")
    return 0 if manifest["translation_ready"] else 2


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("inventory")
    p.add_argument("--root", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--hash-base", action="store_true")
    p.set_defaults(run=inventory)
    p = commands.add_parser("prepare", help="validate an already extracted, decrypted game folder")
    p.add_argument("--extracted", type=Path, required=True, help="the folder with eboot.bin and sce_sys/")
    p.add_argument("--package", type=Path, help="optional: the original .pkg, to cross-check its metadata identity")
    p.add_argument("--elf-dir", type=Path, required=True)
    p.add_argument("--manifest", type=Path, required=True)
    p.set_defaults(run=prepare)
    args = parser.parse_args()
    try:
        return args.run(args)
    except (FormatError, OSError, subprocess.SubprocessError, UnicodeError) as error:
        print(f"Intake failed: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
