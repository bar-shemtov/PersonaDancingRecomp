#!/usr/bin/env python3
"""Generate the P3D hook index (docs/dev/p3d-hook-index.md) from the executable profile.

Reads the hook profile (runtime/boot/p3d-cusa12636-hooks.json) and the translator overlay
(runtime/boot/p3d-boot.patch) and writes a Markdown reference grouped by game subsystem: each
hook's guest virtual address, kind, host function with its definition in the overlay, the register
contracts its profile reason states, and the reason itself. Fixture calls under tests/ are listed
too. Both inputs are project-owned text; no executable is read and the profile's expected
instruction text is deliberately not copied into the index.

Every hook function must have exactly one C definition in the overlay, written directly
(`void NAME(GuestContext *ctx) {`) or through a macro that pastes the id into such a definition
(`#define M(id, ...)` with `void ps4_hook_p3d_##id##_up(GuestContext *ctx) {`); otherwise the run
fails. Register contracts are taken from the reason text (clauses such as `r12 = work object`), so
they are only as complete as the profile states them.

Usage:
  python3 tools/dev/p3d_hook_index.py            # rewrite docs/dev/p3d-hook-index.md
  python3 tools/dev/p3d_hook_index.py --check    # exit 1 when the index is stale
  python3 tools/dev/p3d_hook_index.py --stdout   # print instead of writing
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
PROFILE = ROOT / "runtime/boot/p3d-cusa12636-hooks.json"
PATCH = ROOT / "runtime/boot/p3d-boot.patch"
OUTPUT = ROOT / "docs/dev/p3d-hook-index.md"
TESTS = ROOT / "tests"

# Subsystem groups in document order: (title, description, predicate on (function, reason)).
# The first match wins; anything else lands in UNCLASSIFIED, which --check reports.
GROUPS = (
    ("Display and frame timing",
     "Render size selection, the main loop's frame time and the song clocks above 60 Hz.",
     lambda f, r: f in ("ps4_hook_p3d_render_size", "ps4_hook_p3d_frame_dt") or r.startswith("frame time:")),
    ("30 pictures per second",
     "Runs the game's tasks twice per picture, so that menus keep their speed (pkg/runtime/games/p3d/p3d_half_rate.c).",
     lambda f, r: r.startswith("half rate:")),
    ("Picture quality",
     "Leaves out effects and shrinks the shadow maps for weaker hardware (pkg/runtime/games/p3d/p3d_quality.c).",
     lambda f, r: f in ("p3d_hook_effects", "p3d_hook_shadow_map")),
    ("Development control",
     "Starts a song directly for tests (pkg/runtime/games/p3d/p3d_dev_start.c, docs/dev/testing.md).",
     lambda f, r: r.startswith("dev control:")),
    ("Songs of the other game",
     "Mounts the other game's archives and adds its songs, title pictures and captions "
     "(pkg/runtime/games/p3d/p3d_other_game.c).",
     lambda f, r: r.startswith("other game:")),
    ("Menus of either game",
     "Shows Persona 3's or Persona 5's menus in either game (pkg/runtime/games/p3d/p3d_title.c) "
     "and changes them without a restart (pkg/runtime/games/p3d/p3d_style.c). Kind `entry` "
     "asks the translator for a function the program contains but never reaches.",
     lambda f, r: r.startswith("menu look:")),
    ("Progress of each title",
     "Keeps each title's totals and unlocks apart (pkg/runtime/games/p3d/p3d_records.c).",
     lambda f, r: r.startswith("both titles' progress:")),
    ("CROSS-SAVE",
     "SYSTEM, CROSS-SAVE with the project's own server (pkg/runtime/games/p3d/p3d_cross_save.c, server/cross-save).",
     lambda f, r: r.startswith("cross-save:")),
    ("SOCIAL with both casts",
     "Square changes to the other title's board (pkg/runtime/games/p3d/p3d_social.c).",
     lambda f, r: r.startswith("SOCIAL: every frame")),
    ("Song display and message windows",
     "Runs the version of the song's or event's title, copied from the other game's executable "
     "(pkg/runtime/games/p3d/p3d_graft.c, pkg/graft).",
     lambda f, r: r.startswith("title display:")),
    ("SOCIAL's protagonists",
     "Shows the event's protagonist beside a choice (pkg/runtime/games/p3d/p3d_title_media.c).",
     lambda f, r: r.startswith("SOCIAL:")),
    ("Portraits in Persona 5's main menu",
     "The Persona 3 cast has portraits of its own there (pkg/runtime/games/p3d/p3d_portraits.c).",
     lambda f, r: r.startswith("Persona 5's main menu:")),
    ("Persona 4's songs",
     "Persona 3's engine plays Persona 4: Dancing All Night's files as a third title "
     "(pkg/runtime/games/p3d/p3d_persona4*.c).",
     lambda f, r: r.startswith("Persona 4:")),
    ("Main menu QUIT item",
     "A seventh main menu row drawn from crops of the game's own pictures and letters.",
     lambda f, r: f.startswith(("p3d_main_menu_", "p3d_hook_sprite_")) or (
         f.startswith("p3d_hook_main_menu_")
         and f not in ("p3d_hook_main_menu_confirm", "p3d_hook_main_menu_item"))),
    ("Boot sequence and development routes",
     "Intro skip and the `P3D_DEV_START` main menu route.",
     lambda f, r: f.startswith(("p3d_hook_boot_", "p3d_hook_main_menu_"))),
    ("Config menu integration (PORT tab)",
     "The game draws the PORT rows. Hooks extend the menu, flag "
     "store and defaults, and map each new row to existing widget behavior.",
     lambda f, r: f.startswith(("p3d_config_", "p3d_flag_"))),
    ("Pad, song play and touch scratch",
     "Injected pad buttons and the frame markers that decide whether the click fallback applies.",
     lambda f, r: f in ("ps4_hook_p3d_pad_virtual", "ps4_hook_p3d_gameplay_input",
                        "ps4_hook_p3d_dance_scene", "ps4_hook_p3d_replay_input",
                        "ps4_hook_p3d_scratch_option")),
    ("Music select",
     "Song list, its draw positions and the music select sub-menus (Up/Down repeat tests).",
     lambda f, r: f.startswith(("ps4_hook_p3d_ms_", "ps4_hook_p3d_song_"))),
    ("Menus, windows and button legend",
     "Pointer and touch input for shared menus, dialogs, screens and the bottom-right legend.",
     lambda f, r: f.startswith("ps4_hook_p3d_")),
)
UNCLASSIFIED = ("Unclassified", "Add a group for these in tools/dev/p3d_hook_index.py.")

C_IDENT = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
HUNK = re.compile(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,\d+)? @@")
DEFINITION = re.compile(r"^void ([A-Za-z_]\w*)\(GuestContext \*ctx\)\s*\{")
MACRO_DEF = re.compile(r"^#define ([A-Za-z_]\w*)\(id\b[^)]*\)\s*(.*)$", re.S)
MACRO_BODY_FN = re.compile(r"void (\w*)##id(?:##(\w*))?\(GuestContext \*ctx\)\s*\{")
MACRO_ALIAS = re.compile(r"^([A-Za-z_]\w*)\(id\b")
MACRO_USE = re.compile(r"^([A-Za-z_]\w*)\(([A-Za-z_]\w*)\s*[,)]")
REGISTER = (r"(?:r(?:[89]|1[0-5])[dwb]?|r[a-d]x|r[sd]i|r[sb]p|e[a-d]x|e[sd]i|e[sb]p|"
            r"[a-d]l|[sd]il|xmm\d{1,2})")
REG_CLAUSE = re.compile(r"^(?:(?:float|int16|int32|byte|dword|qword) )?(?:\[" + REGISTER + r"[^\]]*\]|"
                        + REGISTER + r")(?: through \S+)?\s=\s(?!=)")


class HookIndexError(Exception):
    pass


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_profile(path):
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as err:
        raise HookIndexError(f"{path}: cannot read the profile: {err}")
    if not isinstance(data, dict) or set(data) - {"executable_sha256", "hooks"}:
        raise HookIndexError(f"{path}: expected an object with executable_sha256 and hooks")
    exe = data.get("executable_sha256")
    if not isinstance(exe, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", exe):
        raise HookIndexError(f"{path}: executable_sha256 is not a SHA-256")
    hooks = data.get("hooks")
    if not isinstance(hooks, list) or not hooks:
        raise HookIndexError(f"{path}: hooks is not a non-empty list")
    seen = {}
    out = []
    for i, h in enumerate(hooks):
        if not isinstance(h, dict) or set(h) - {"kind", "address", "function", "expect", "reason", "graft_only"}:
            raise HookIndexError(f"hook {i}: unexpected shape or fields")
        addr = h.get("address")
        if not isinstance(addr, str) or not re.fullmatch(r"0x[0-9a-fA-F]+", addr):
            raise HookIndexError(f"hook {i}: address {addr!r} is not 0x-prefixed hex")
        if len(addr) > 18:
            raise HookIndexError(f"hook {i}: address exceeds 64 bits")
        va = int(addr, 16)
        if va in seen:
            raise HookIndexError(f"hook {i}: second hook at {addr} (first is hook {seen[va]})")
        seen[va] = i
        fn = h.get("function")
        if not isinstance(fn, str) or not C_IDENT.match(fn):
            raise HookIndexError(f"hook {i} at {addr}: function {fn!r} is not a C identifier")
        kind = h.get("kind", "")
        if kind not in ("", "replace", "entry"):
            raise HookIndexError(f"hook {i} at {addr}: unknown kind {kind!r}")
        reason = h.get("reason", "")
        if not isinstance(reason, str) or not reason.strip():
            raise HookIndexError(f"hook {i} at {addr}: no reason")
        out.append({"va": va, "kind": kind or "instruction", "function": fn, "reason": reason.strip()})
    return exe.lower(), out


def parse_overlay(path):
    """Map C function name -> list of (overlay file, line in that file, line in the patch)."""
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except (OSError, UnicodeDecodeError) as err:
        raise HookIndexError(f"{path}: cannot read the overlay: {err}")
    defs = {}
    macros = {}  # name -> list of (prefix, suffix) of pasted definitions, or ("alias", target)
    uses = []  # (macro name, id, file, line, patch line)
    current = None
    new_line = None
    pending = None  # (text, file, line, patch line) of a #define continued with backslashes

    for pline, raw in enumerate(lines, 1):
        if raw.startswith("+++ "):
            target = raw[4:].split("\t")[0]
            current = target[2:] if target.startswith("b/") else None
            new_line = None
            continue
        m = HUNK.match(raw)
        if m:
            new_line = int(m.group(1))
            continue
        if current is None or new_line is None or raw.startswith(("--- ", "diff ")):
            continue
        if raw.startswith("-"):
            continue
        if not raw.startswith(("+", " ")):
            continue  # "\ No newline at end of file" and headers
        text = raw[1:]
        line = new_line
        new_line += 1
        if not current.endswith((".c", ".h")):
            continue
        if pending is not None:
            body = pending[0] + "\n" + text
            if text.endswith("\\"):
                pending = (body, *pending[1:])
                continue
            text, pending = body, None
        elif text.startswith("#define") and text.endswith("\\"):
            pending = (text, current, line, pline)
            continue
        md = MACRO_DEF.match(text)
        if md:
            name, body = md.groups()
            pasted = MACRO_BODY_FN.findall(body)
            if pasted:
                macros[name] = pasted
            else:
                alias = MACRO_ALIAS.match(body.strip())
                if alias:
                    macros[name] = ("alias", alias.group(1))
            continue
        d = DEFINITION.match(text)
        if d:
            defs.setdefault(d.group(1), []).append((current, line, pline))
            continue
        u = MACRO_USE.match(text)
        if u and current.endswith(".c"):
            uses.append((u.group(1), u.group(2), current, line, pline))

    def expand(name, depth=0):
        entry = macros.get(name)
        if entry is None or depth > 8:
            return []
        if isinstance(entry, tuple) and entry[0] == "alias":
            return expand(entry[1], depth + 1)
        return entry

    for name, ident, fname, line, pline in uses:
        for prefix, suffix in expand(name):
            defs.setdefault(prefix + ident + suffix, []).append((fname, line, pline))
    return defs


def repo_path(path):
    """Repository-relative POSIX path; a path outside the repository keeps its absolute form."""
    path = Path(path).resolve()
    return path.relative_to(ROOT).as_posix() if path.is_relative_to(ROOT) else path.as_posix()


def doc_link(path):
    """Link target from docs/dev/ for a path given by repo_path."""
    return path if path.startswith("/") else f"../../{path}"


def find_fixture_calls(tests_dir, names):
    """Map function name -> list of (repo-relative path, line) of calls in C test sources."""
    calls = {n: [] for n in names}
    if not tests_dir.is_dir():
        return calls
    pattern = re.compile(r"\b(" + "|".join(sorted(map(re.escape, names))) + r")\(")
    for path in sorted(tests_dir.rglob("*.c")):
        try:
            text = path.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        for n, line in enumerate(text.splitlines(), 1):
            for m in pattern.finditer(line):
                calls[m.group(1)].append((repo_path(path), n))
    return calls


def register_clauses(reason):
    out = []
    for part in re.split(r"[;,()]|: ", reason):
        part = part.strip()
        if REG_CLAUSE.match(part):
            out.append(part)
    return out


def classify(fn, reason):
    for title, desc, pred in GROUPS:
        if pred(fn, reason):
            return title
    return UNCLASSIFIED[0]


def cell(text):
    return text.replace("|", "\\|").replace("\n", " ")


def render(profile_path, patch_path, exe, hooks, defs, calls):
    rel = repo_path
    link = lambda p, line: f"{doc_link(rel(p))}#L{line}"
    kinds = {}
    for h in hooks:
        kinds[h["kind"]] = kinds.get(h["kind"], 0) + 1
    out = [
        "# P3D hook index",
        "",
        "<!-- Generated by tools/dev/p3d_hook_index.py; do not edit. Regenerate after changing the",
        "     profile or the overlay, and check with --check. -->",
        "",
        "Start with the [function guide](p3d-functions.md) for the calling conventions, menu layout and worked example.",
        f"This index connects the [profile]({doc_link(rel(profile_path))}) to definitions in the "
        f"[overlay]({doc_link(rel(patch_path))}). Paths under `pkg/` refer to the "
        "[patched translator](translator-overlay.md). Links point to the tracked patch.",
        "",
        "- **instruction** runs before the guest instruction at the given address. Earlier effects are visible.",
        "- **replace** wraps the translated function. The wrapper can call `orig_fn_0x<VA>`.",
        "- The build checks the executable hash and expected instruction at each site.",
        "- *Registers* shows assignment fragments extracted from the profile. Check the full reason and "
        "the implementation before relying on a register. Fixture links count direct C calls only.",
        "",
        "| Provenance | Value |",
        "| --- | --- |",
        f"| Executable SHA-256 (profile) | `{exe}` |",
        f"| Profile SHA-256 | `{sha256(profile_path)}` |",
        f"| Overlay patch SHA-256 | `{sha256(patch_path)}` |",
        f"| Hooks | {len(hooks)} ({', '.join(f'{v} {k}' for k, v in sorted(kinds.items()))}) |",
        "",
    ]
    grouped = {}
    for h in hooks:
        grouped.setdefault(classify(h["function"], h["reason"]), []).append(h)
    order = [g[:2] for g in GROUPS] + [UNCLASSIFIED]
    out.append("## Contents")
    out.append("")
    for title, _desc in order:
        if title in grouped:
            anchor = re.sub(r"[^a-z0-9 -]", "", title.lower()).replace(" ", "-")
            out.append(f"- [{title}](#{anchor}) ({len(grouped[title])})")
    out.append("- [Address index](#address-index)")
    out.append("")
    for title, desc in order:
        items = grouped.get(title)
        if not items:
            continue
        out += [f"## {title}", "", desc, "",
                "| Guest VA | Kind | Host function | Registers | Purpose (profile reason) |",
                "| --- | --- | --- | --- | --- |"]
        for h in sorted(items, key=lambda h: h["va"]):
            if h["kind"] == "entry":
                fn = f"`{h['function']}` (the game's)"
            else:
                fname, line, pline = defs[h["function"]][0]
                fn = f"[`{h['function']}`]({link(patch_path, pline)})<br>`{fname}:{line}`"
            fixtures = calls.get(h["function"]) or []
            if fixtures:
                path, n = fixtures[0]
                fn += f"<br>fixture: [{Path(path).name}:{n}]({doc_link(path)}#L{n})"
                if len(fixtures) > 1:
                    fn += f" (+{len(fixtures) - 1})"
            regs = "<br>".join(f"`{cell(c)}`" for c in register_clauses(h["reason"])) or "—"
            out.append(f"| `0x{h['va']:x}` | {h['kind']} | {fn} | {regs} | {cell(h['reason'])} |")
        out.append("")
    out += ["## Address index", "", "| Guest VA | Host function | Subsystem |", "| --- | --- | --- |"]
    for h in sorted(hooks, key=lambda h: h["va"]):
        out.append(f"| `0x{h['va']:x}` | `{h['function']}` | {classify(h['function'], h['reason'])} |")
    out.append("")
    return "\n".join(out)


def build(profile_path=PROFILE, patch_path=PATCH, tests_dir=TESTS):
    exe, hooks = load_profile(profile_path)
    defs = parse_overlay(patch_path)
    problems = []
    for h in hooks:
        found = defs.get(h["function"], [])
        if h["kind"] == "entry": # the game's own function: no host code
            continue
        if len(found) != 1:
            where = ", ".join(f"{f}:{l}" for f, l, _ in found) or "none"
            problems.append(f"0x{h['va']:x} {h['function']}: {len(found)} overlay definitions ({where})")
    if problems:
        raise HookIndexError("hook functions without exactly one overlay definition:\n  " + "\n  ".join(problems))
    calls = find_fixture_calls(tests_dir, {h["function"] for h in hooks})
    unclassified = [h["function"] for h in hooks if classify(h["function"], h["reason"]) == UNCLASSIFIED[0]]
    return render(profile_path, patch_path, exe, hooks, defs, calls), unclassified


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--profile", type=Path, default=PROFILE)
    ap.add_argument("--patch", type=Path, default=PATCH)
    ap.add_argument("--output", type=Path, default=OUTPUT)
    ap.add_argument("--tests", type=Path, default=TESTS, help="directory searched for fixture calls")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="fail when the output is not current")
    mode.add_argument("--stdout", action="store_true", help="print the index instead of writing it")
    args = ap.parse_args(argv)
    try:
        text, unclassified = build(args.profile, args.patch, args.tests)
    except HookIndexError as err:
        print(f"p3d_hook_index: {err}", file=sys.stderr)
        return 2
    for fn in unclassified:
        print(f"p3d_hook_index: warning: {fn} has no subsystem group", file=sys.stderr)
    if args.stdout:
        sys.stdout.write(text)
        return 0
    if args.check:
        current = args.output.read_text(encoding="utf-8") if args.output.exists() else None
        if current != text:
            print(f"p3d_hook_index: {args.output} is stale; run python3 tools/dev/p3d_hook_index.py",
                  file=sys.stderr)
            return 1
        if unclassified:
            return 1
        print(f"p3d_hook_index: {args.output} is current")
        return 0
    args.output.write_text(text, encoding="utf-8")
    print(f"p3d_hook_index: wrote {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
