"""Propose addresses in one game's executable for another game's hooks and data (docs/dev/p5d-plan.md, phase 4).

The two titles are built from one code tree, so functions correspond. Both prepared executables are
disassembled with the installed LLVM, functions are aligned by their instructions with branch targets and
RIP-relative displacements masked, and the instructions of each matched pair are aligned in turn. That
maps hook sites and, through the masked operands of aligned instructions, globals and call targets.

A proposal is evidence about where to look, not proof of behavior: every ported hook still needs a run.

    python3 tools/dev/port_hooks.py --from-elf A.elf --from-code <translated dir of A> \\
        --to-elf B.elf --to-code <translated dir of B> --hooks runtime/boot/p3d-cusa12636-hooks.json \\
        --output local/p5d/port [--address 0x983d50 ...]

The function starts are taken from the translated C of each executable. Outputs are game-derived and
stay under local/.
"""

from __future__ import annotations

import argparse
import bisect
from collections import Counter, defaultdict
import difflib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check_prepared_input import decoder_object  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
LINE = re.compile(r"^\s*([0-9a-f]+):[ \t]+(?:[0-9a-f]{2} )+[ \t]*(.+)$")
FUNCTION = re.compile(r"\b(?:orig_)?fn_0x([0-9a-f]+)\(GuestContext")
RIP = re.compile(r"\[rip(?: ([+-]) 0x([0-9a-f]+))?\]")
BRANCH = re.compile(r"^(call|j[a-z]+|loop[a-z]*)\s+0x([0-9a-f]+)")
MAX_BODY = 20000
WINDOW = 150  # how far from the proportional position a changed function's counterpart is looked for


class Image:
    def __init__(self, elf: Path, code: Path, scratch: Path, label: str):
        data = elf.read_bytes()
        phoff, = struct.unpack_from("<Q", data, 32)
        size, count = struct.unpack_from("<HH", data, 54)
        segments = [struct.unpack_from("<IIQQQQQQ", data, phoff + i * size) for i in range(count)]
        text = next(s for s in segments if s[0] == 1 and s[1] & 1)
        _, _, offset, address, _, filesz, _, _ = text
        witness = scratch / f"{label}.o"
        witness.write_bytes(decoder_object(data[offset:offset + filesz], address))
        listing = subprocess.run(["xcrun", "llvm-objdump", "--disassemble", "--x86-asm-syntax=intel", str(witness)],
                                 capture_output=True, text=True, check=True).stdout
        witness.unlink()
        self.addresses, self.text = [], []
        for line in listing.splitlines():
            match = LINE.match(line)
            if match:
                self.addresses.append(int(match[1], 16))
                # Without llvm's target comments and symbol notes: they hold layout addresses.
                text = re.sub(r"\s*(<[^>]*>|#.*)", "", match[2]).split()
                self.text.append(" ".join(text) or "<unknown>")
        self.index = {a: i for i, a in enumerate(self.addresses)}
        starts = set()
        for source in code.glob("code_*.c"):
            starts.update(int(m, 16) for m in FUNCTION.findall(source.read_text()))
        if not starts:
            raise ValueError(f"no translated functions in {code}")
        self.starts = sorted(starts)
        self.tokens = [self.token(t) for t in self.text]
        self.bodies = []
        for n, start in enumerate(self.starts):
            end = self.starts[n + 1] if n + 1 < len(self.starts) else address + filesz
            low = bisect.bisect_left(self.addresses, start)
            high = bisect.bisect_left(self.addresses, end)
            while high > low and self.tokens[high - 1].split()[0] in ("int3", "nop"):
                high -= 1
            # The last function would run on through the data that follows the code.
            self.bodies.append((low, min(high, low + MAX_BODY)))
        self.keys = [hash(tuple(self.tokens[low:high])) for low, high in self.bodies]

    @staticmethod
    def token(text: str) -> str:
        if BRANCH.match(text):
            return text.split()[0] + " T"
        return RIP.sub("[rip+D]", text)

    def function_of(self, address: int) -> int:
        return bisect.bisect_right(self.starts, address) - 1

    def body(self, n: int) -> list[str]:
        low, high = self.bodies[n]
        return self.tokens[low:high]

    def operand_target(self, i: int) -> int | None:
        """The address a RIP-relative operand or a direct branch of instruction i refers to."""
        branch = BRANCH.match(self.text[i])
        if branch:
            return int(branch[2], 16)
        rip = RIP.search(self.text[i])
        if rip is None or i + 1 >= len(self.addresses):
            return None
        displacement = int(rip[2], 16) if rip[2] else 0
        return self.addresses[i + 1] + (-displacement if rip[1] == "-" else displacement)


def similarity(a: list[str], b: list[str]) -> float:
    return difflib.SequenceMatcher(None, a, b, autojunk=False).ratio()


def match_functions(a: Image, b: Image) -> dict[int, tuple[int, float]]:
    """Function index in a -> (index in b, similarity): identical runs first, then the best of each gap."""
    pairs: dict[int, tuple[int, float]] = {}
    order = difflib.SequenceMatcher(None, a.keys, b.keys, autojunk=False)
    for tag, a0, a1, b0, b1 in order.get_opcodes():
        if tag == "equal":
            pairs.update({a0 + k: (b0 + k, 1.0) for k in range(a1 - a0)})
        elif tag == "replace":
            taken: set[int] = set()
            bags = {j: Counter(b.body(j)) for j in range(b0, b1)}
            for i in range(a0, a1):
                body = a.body(i)
                bag = Counter(body)
                near = b0 + (i - a0) * (b1 - b0) // (a1 - a0)
                # Comparing sequences is costly: shortlist by shared instructions among the neighbors.
                short = sorted((-2 * sum((bag & bags[j]).values()) / (len(body) + len(b.body(j)) + 1), j)
                               for j in range(max(b0, near - WINDOW), min(b1, near + WINDOW + 1)) if j not in taken)[:3]
                best = max(((similarity(body, b.body(j)), j) for score, j in short if -score >= 0.5), default=(0, -1))
                if best[0] >= 0.6:
                    pairs[i] = (best[1], best[0])
                    taken.add(best[1])
    print(f"functions paired in order: {len(pairs)}", flush=True)
    counts = Counter(b.keys)
    unique_b = {k: j for j, k in enumerate(b.keys) if counts[k] == 1}
    used = {j for j, _ in pairs.values()}
    for i, key in enumerate(a.keys):
        if i not in pairs and key in unique_b and unique_b[key] not in used:
            pairs[i] = (unique_b[key], 1.0)
    # Code that was linked elsewhere or changed: compare what is left, wherever it is, best pairs first.
    used = {j for j, _ in pairs.values()}
    bags = {j: Counter(b.body(j)) for j in range(len(b.keys)) if j not in used}
    found = []
    for i in range(len(a.keys)):
        if i in pairs:
            continue
        body, bag = a.body(i), Counter(a.body(i))
        short = sorted((-2 * sum((bag & other).values()) / (len(body) + sum(other.values()) + 1), j)
                       for j, other in bags.items())[:5]
        found.extend((similarity(body, b.body(j)), i, j) for score, j in short if -score >= 0.4)
    for ratio, i, j in sorted(found, reverse=True):
        if ratio >= 0.5 and i not in pairs and j not in used:
            pairs[i] = (j, ratio)
            used.add(j)
    return pairs


def align(a: Image, b: Image, pairs: dict[int, tuple[int, float]]):
    """(instruction map a -> b, address votes a -> Counter of b) over every matched function pair."""
    instructions: dict[int, int] = {}
    votes: dict[int, Counter] = defaultdict(Counter)
    for i, (j, ratio) in pairs.items():
        (a0, a1), (b0, b1) = a.bodies[i], b.bodies[j]
        if ratio == 1.0:
            blocks = [(0, 0, a1 - a0)]
        else:
            matcher = difflib.SequenceMatcher(None, a.tokens[a0:a1], b.tokens[b0:b1], autojunk=False)
            blocks = [(m.a, m.b, m.size) for m in matcher.get_matching_blocks()]
        for x, y, size in blocks:
            for k in range(size):
                instructions[a0 + x + k] = b0 + y + k
                source, target = a.operand_target(a0 + x + k), b.operand_target(b0 + y + k)
                if source is not None and target is not None:
                    votes[source][target] += 1
    return instructions, votes


def expectation(expect: str, b: Image, j: int) -> str:
    """The translator's text of instruction j of b, from the source hook's text: only the operand that
    depends on the layout (a call target or a RIP-relative displacement) is rewritten. The translator
    checks the result against its own disassembly."""
    branch = BRANCH.match(b.text[j])
    if branch:
        return f"{expect.split()[0]} 0x{int(branch[2], 16):x}"
    rip = RIP.search(b.text[j])
    if rip and "[rip" in expect:
        replacement = f"[rip{rip[1] or '+'}0x{int(rip[2] or '0', 16):x}]"
        return re.sub(r"\[rip[^\]]*\]", replacement, expect)
    return expect


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--from-elf", type=Path, required=True)
    parser.add_argument("--from-code", type=Path, required=True)
    parser.add_argument("--to-elf", type=Path, required=True)
    parser.add_argument("--to-code", type=Path, required=True)
    parser.add_argument("--hooks", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--address", type=lambda v: int(v, 0), action="append", default=[],
                        help="also map this data or code address of the source executable")
    args = parser.parse_args()
    output = args.output.resolve()
    if not output.is_relative_to(ROOT / "local"):
        print("--output must be under local/ (game-derived)", file=sys.stderr)
        return 2
    output.mkdir(parents=True, exist_ok=True)
    a = Image(args.from_elf, args.from_code, output, "from")
    b = Image(args.to_elf, args.to_code, output, "to")
    pairs = match_functions(a, b)
    instructions, votes = align(a, b, pairs)
    # A heavily changed function is still identified by what calls it from identical code.
    starts = {address: n for n, address in enumerate(b.starts)}
    used = {j for j, _ in pairs.values()}
    called = 0
    for i, address in enumerate(a.starts):
        if i in pairs or address not in votes:
            continue
        j = starts.get(votes[address].most_common(1)[0][0])
        if j is not None and j not in used:
            pairs[i] = (j, similarity(a.body(i), b.body(j)))
            used.add(j)
            called += 1
    if called:
        print(f"paired through their callers: {called}")
        instructions, votes = align(a, b, pairs)
    exact = sum(1 for _, ratio in pairs.values() if ratio == 1.0)
    print(f"functions: {len(a.starts)} source, {len(pairs)} matched, {exact} identical after masking")

    proposals = []
    for hook in json.loads(args.hooks.read_text())["hooks"]:
        address = int(hook["address"], 16)
        i = a.index.get(address)
        n = a.function_of(address)
        entry = {"function": hook["function"], "from": hook["address"], "kind": hook.get("kind", "")}
        if i is None or i not in instructions:
            entry["to"] = None
            entry["function_match"] = round(pairs[n][1], 3) if n in pairs else 0
        else:
            j = instructions[i]
            low, high = a.bodies[n]
            window = [k for k in range(i - 8, i + 9) if low <= k < high]
            agreeing = sum(1 for k in window if instructions.get(k) == j + (k - i))
            entry.update({"to": hex(b.addresses[j]), "expect": expectation(hook["expect"], b, j),
                          "function_match": round(pairs[n][1], 3), "window": f"{agreeing}/{len(window)}",
                          "from_text": a.text[i], "to_text": b.text[j]})
        proposals.append(entry)

    mapped = {}
    for address in args.address:
        if address in votes:
            best = votes[address].most_common(3)
            mapped[hex(address)] = {"to": hex(best[0][0]), "votes": best[0][1], "total": sum(votes[address].values()),
                                    "others": [[hex(t), c] for t, c in best[1:]]}
        elif address in a.index and a.index[address] in instructions:
            mapped[hex(address)] = {"to": hex(b.addresses[instructions[a.index[address]]]), "instruction": True}
        else:
            mapped[hex(address)] = None

    (output / "proposals.json").write_text(json.dumps({"hooks": proposals, "addresses": mapped}, indent=1) + "\n")
    solid = [p for p in proposals if p.get("to") and p["window"].split("/")[0] == p["window"].split("/")[1]]
    print(f"hooks: {len(proposals)}, proposed {sum(1 for p in proposals if p.get('to'))}, "
          f"with a fully aligned window {len(solid)}")
    for p in proposals:
        if p not in solid:
            print(f"  check {p['function']} {p['from']} -> {p.get('to')} function {p['function_match']} "
                  f"window {p.get('window')}")
    for address, found in mapped.items():
        print(f"  address {address} -> {found}")
    print(f"wrote {output / 'proposals.json'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
