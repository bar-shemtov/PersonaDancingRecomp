#!/usr/bin/env python3
"""Write the profiles of the functions that each game copies from the other (runtime/boot/graft-*.json).

  python3 tools/dev/graft_profile.py P3D_ELF P5D_ELF [--check]

The arguments are prepared executables (generated/<game>/<build>/input/eboot.elf). Both are cut into
functions, and functions that are equal except for addresses are paired in program order. The pairs say where
each function and variable of one executable is in the other. A profile holds the functions of the two modules that
have no pair (the message windows and the song's display), the functions that paired code or a table enters them by, and for
everything they refer to outside themselves its address in the other executable. It fails when something has no
known counterpart. The output is addresses only; the translator checks every one again (pkg/graft).

Needs llvm-objdump (Xcode's objdump).
"""
import argparse
import bisect
import collections
import difflib
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import game_profiles  # noqa: E402

# The first and last address of the two modules.
MODULES = {"p3d": ((0x48c50, 0x4e900), (0x188cd0, 0x19d000)), "p5d": ((0x48c50, 0x51bc0), (0x18bf90, 0x19f500))}
# Hooks that the copied code needs. The others in it exist to show the other title in the game's own version.
HOOKS = {"p3d": ["ps4_hook_p3d_gameplay_input", "ps4_hook_p3d_replay_input", "ps4_hook_p3d_scratch_option"],
         "p5d": ["ps4_hook_p3d_gameplay_input", "ps4_hook_p3d_scratch_option"]}
CODE_END = {"p3d": 0x40a000, "p5d": 0x40cb00}  # constants follow the code in the same segment
PAIRS_BY_SIZE = 0x1a0000  # above it, blocks of functions that differ in constants only are pairs too


class Executable:
    def __init__(self, key: str, path: Path):
        self.key, data = key, path.read_bytes()
        self.sha256 = hashlib.sha256(data).hexdigest()
        if self.sha256 != game_profiles.for_key(key).executable_sha256():
            raise ValueError(f"{path} is not the {key} executable the hooks are for")
        offset, count = struct.unpack_from("<Q", data, 0x20)[0], struct.unpack_from("<H", data, 0x38)[0]
        segments = [struct.unpack_from("<IIQQQQQQ", data, offset + 56 * i) for i in range(count)]
        loads = [s for s in segments if s[0] == 1]
        self.text, self.variables = loads[0], loads[1][3]
        # PT_SCE_RELRO holds pointers that the loader fills in: variables too.
        self.variables = min([self.variables, *(s[3] for s in segments if s[0] == 0x61000010 and s[3])])
        # Tables of functions are there as well; the file holds their values before relocation.
        relro = next(s for s in segments if s[0] == 0x61000010)
        self.tables = set(struct.unpack_from(f"<{relro[5] // 8}Q", data, relro[2]))
        self.image = data[self.text[2]:self.text[2] + self.text[5]]
        self.code = self.disassemble()
        self.next = {a[0]: b[0] for a, b in zip(self.code, self.code[1:])}
        self.functions = self.split()
        self.starts = [f[0][0] for f in self.functions]

    def disassemble(self) -> list[tuple[int, str, str]]:
        """objdump lists sections only, which these executables do not have: wrap the segment in one."""
        names = b"\0.text\0.shstrtab\0"
        body = self.image
        header = struct.pack("<16sHHIQQQIHHHHHH", b"\x7fELF\x02\x01\x01", 2, 62, 1, 0, 0, 64 + len(body) + len(names),
                             0, 64, 0, 0, 64, 3, 2)
        sections = bytes(64) + struct.pack("<IIQQQQIIQQ", 1, 1, 6, 0, 64, len(body), 0, 0, 16, 0) + \
            struct.pack("<IIQQQQIIQQ", 7, 3, 0, 0, 64 + len(body), len(names), 0, 0, 1, 0)
        with tempfile.NamedTemporaryFile(suffix=".elf") as wrapped:
            wrapped.write(header + body + names + sections)
            wrapped.flush()
            listing = subprocess.run(["objdump", "-d", "--no-show-raw-insn", "--x86-asm-syntax=intel", wrapped.name],
                                     capture_output=True, text=True, check=True).stdout
        code = []
        for line in listing.splitlines():
            found = re.match(r"\s*([0-9a-f]+):\s+(\S+)\s*(.*)", line)
            if found:
                code.append((int(found[1], 16), found[2], found[3].split("#")[0].split("<")[0].strip()))
        return code

    def split(self) -> list[list[tuple[int, str, str]]]:
        called = {int(o, 16) for _, op, o in self.code if op == "call" and re.fullmatch("0x[0-9a-f]+", o)}
        functions, current, before = [], [], ""
        for item in self.code:
            address, op, operand = item
            entry = op == "push" and operand == "rbp" and before in ("ret", "jmp", "nop", "ud2", "int3")
            if current and (address in called or entry):
                functions.append(current)
                current = []
            if op not in ("nop", "int3"):
                current.append(item)
            before = op
        return functions + ([current] if current else [])

    def shape(self, function) -> str:
        text = []
        for _, op, operand in function:
            operand = re.sub(r"\[rip [+-] 0x[0-9a-f]+\]", "[rip]", operand)
            if op[0] == "j" or op == "call":
                operand = re.sub(r"0x[0-9a-f]+", "X", operand)
            text.append(op + " " + re.sub(r"0x[0-9a-f]{5,}", "G", operand))
        return hashlib.sha256("\n".join(text).encode()).hexdigest()

    def references(self, function) -> list[tuple[int, int]]:
        found = []
        for address, op, operand in function:
            if (op == "call" or op[0] == "j") and re.fullmatch("0x[0-9a-f]+", operand):
                found.append((address, int(operand, 16)))
            for sign, distance in re.findall(r"\[rip ([+-]) 0x([0-9a-f]+)\]", operand):
                offset = int(distance, 16)
                found.append((address, self.next.get(address, 0) + (offset if sign == "+" else -offset)))
        return found


def pair(a: Executable, b: Executable) -> tuple[list[tuple[int, int]], dict, dict]:
    matcher = difflib.SequenceMatcher(None, [a.shape(f) for f in a.functions], [b.shape(f) for f in b.functions],
                                      autojunk=False)
    pairs = []
    for tag, i, j, k, m in matcher.get_opcodes():
        same = tag == "equal" or (j - i == m - k and a.starts[i:i + 1] and a.starts[i] > PAIRS_BY_SIZE and
                                  all(len(x) == len(y) for x, y in zip(a.functions[i:j], b.functions[k:m])))
        if same:
            pairs += zip(range(i, j), range(k, m))
    forward, back = {}, {}
    for i, k in pairs:
        forward[a.starts[i]], back[b.starts[k]] = b.starts[k], a.starts[i]
    seen = collections.defaultdict(collections.Counter), collections.defaultdict(collections.Counter)
    for i, k in pairs:
        x, y = a.references(a.functions[i]), b.references(b.functions[k])
        if len(x) == len(y):
            for (_, p), (_, q) in zip(x, y):
                seen[0][p][q] += 1
                seen[1][q][p] += 1
    for table, counted in ((forward, seen[0]), (back, seen[1])):
        for address, counts in counted.items():
            table.setdefault(address, counts.most_common(1)[0][0] if len(counts) == 1 else None)
    return pairs, forward, back


def profile(source: Executable, target: Executable, paired: set[int], into: dict) -> dict:
    alone = [f for i, f in enumerate(source.functions)
             if i not in paired and any(lo <= f[0][0] < hi for lo, hi in MODULES[source.key])]
    code: list[list[int]] = []
    for function in alone:
        start, end = function[0][0], source.next[function[-1][0]]
        # Alignment between two functions is part of the range, so that every range is instructions only.
        if code and start - code[-1][1] < 16:
            code[-1][1] = end
        else:
            code.append([start, end])

    def copied(address):
        at = bisect.bisect_right(code, [address, 1 << 62]) - 1
        return at >= 0 and code[at][0] <= address < code[at][1]

    shared, constants, own = {}, [], []
    for function in alone:
        for at, address in source.references(function):
            if copied(address):
                continue
            variable = address >= source.variables
            if not variable and address >= CODE_END[source.key]:
                constants.append(address)
            elif into.get(address) is not None:
                shared[address] = into[address]
            elif variable:
                own.append(address)
            else:
                raise ValueError(f"{source.key} {at:#x} refers to {address:#x}: no counterpart in {target.key}")
    entries = set()
    starts = {f[0][0] for f in alone}
    for i in paired:
        entries |= {address for _, address in source.references(source.functions[i]) if address in starts}
    entries |= starts & source.tables
    result = {
        "description": f"{source.key.upper()}'s message windows and song display, for {target.key.upper()} "
                       "(tools/dev/graft_profile.py)",
        "from_executable_sha256": source.sha256, "into_executable_sha256": target.sha256,
        "code": [[hex(a), hex(b)] for a, b in code],
        # Sizes of constants are unknown, so all of them are copied; none contains an address.
        "read_only": [hex(min(constants) & ~0xfff), hex(len(source.image))],
        "entries": [hex(e) for e in sorted(entries)], "hooks": HOOKS[source.key],
        "shared": {hex(k): hex(v) for k, v in sorted(shared.items())}}
    if own:
        result["own_variables"] = [hex(min(own)), hex(max(own) + 16)]
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("p3d", type=Path)
    parser.add_argument("p5d", type=Path)
    parser.add_argument("--check", action="store_true", help="compare with the committed profiles")
    args = parser.parse_args()
    a, b = Executable("p3d", args.p3d), Executable("p5d", args.p5d)
    pairs, forward, back = pair(a, b)
    stale = 0
    for source, target, paired, into in ((b, a, {k for _, k in pairs}, back), (a, b, {i for i, _ in pairs}, forward)):
        path = game_profiles.graft(game_profiles.for_key(source.key), game_profiles.for_key(target.key))
        text = json.dumps(profile(source, target, paired, into), indent=1) + "\n"
        text = re.sub(r"\[\n\s+(\"0x[0-9a-f]+\"),\n\s+(\"0x[0-9a-f]+\")\n\s+\]", r"[\1, \2]", text)
        if args.check:
            current = path.is_file() and path.read_text() == text
            print(f"{path.name}: {'current' if current else 'differs'}")
            stale += not current
        else:
            path.write_text(text)
            print(f"wrote {path}")
    return 1 if stale else 0


if __name__ == "__main__":
    raise SystemExit(main())
