#!/usr/bin/env python3
"""Check the shared look (runtime/gpu/ps4gpu/ui_theme.h, docs/dev/ui-design.md):

- every text / background pair the screens use keeps a WCAG contrast of at least 4.5:1;
- the header compiles as C, C++ and Objective-C, Swift imports its values and the macOS launcher
  typechecks with it, as tools/package_macos_app.py compiles it;
- the design document lists every colour with its value.

No game data.
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

# (text, background)
PAIRS = [
    # on the blue backdrop, rows, buttons and title bars
    *((text, ground) for text in ("WHITE", "MUTED") for ground in ("DEEP", "SKY", "DISC", "ROW")),
    # the settings menu: white on its list disc; help and prompts on its bottom bar
    ("WHITE", "PANEL"), *((text, "NIGHT") for text in ("WHITE", "MUTED", "YELLOW", "DANGER_ON_BLUE")),
    ("PALE", "NIGHT"), ("PALE", "DEEP"),
    ("YELLOW", "ROW"), ("YELLOW", "DEEP"), ("YELLOW", "SKY"), ("DANGER_ON_BLUE", "ROW"), ("DANGER_ON_BLUE", "DEEP"),
    # on the white selected band, dialogue boxes and pills
    *((text, ground) for text in ("ROW", "INK", "INK_SOFT", "DANGER", "AMBER_TEXT") for ground in ("WHITE", "PAPER")),
    # primary buttons and selected segments
    ("INK", "ORANGE"),
    # Persona 5's look
    *(("WHITE", ground) for ground in ("P5_RED", "P5_DEEP", "P5_BLACK", "P5_SMOKE")),
    *(("P5_MUTED", ground) for ground in ("P5_BLACK", "P5_SMOKE", "P5_DEEP")),
    ("P5_BLACK", "WHITE"), ("P5_BLACK", "P5_CYAN"), ("P5_RED", "WHITE"),
    # Persona 4's strip on the Games page
    ("P5_BLACK", "P4_YELLOW"), ("P4_YELLOW", "P5_BLACK"),
    # the button symbols
    ("CROSS", "INK"), ("CIRCLE", "INK"), ("SQUARE", "INK"), ("TRIANGLE", "INK"),
]


def luminance(rgb):
    def channel(value):
        value /= 255
        return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4
    return 0.2126 * channel(rgb >> 16 & 255) + 0.7152 * channel(rgb >> 8 & 255) + 0.0722 * channel(rgb & 255)


def contrast(a, b):
    low, high = sorted((luminance(a), luminance(b)))
    return (high + 0.05) / (low + 0.05)


def main():
    root = Path(__file__).resolve().parents[2]
    header = root / "runtime/gpu/ps4gpu/ui_theme.h"
    text = header.read_text()
    colors = {name: int(value, 16) for name, value in re.findall(r"#define PS4_UI_(\w+) 0x([0-9A-Fa-f]{6})\b", text)}

    # The formula itself, on known values.
    assert abs(contrast(0x000000, 0xFFFFFF) - 21) < 0.01 and abs(contrast(0x777777, 0xFFFFFF) - 4.48) < 0.01

    failed = [(a, b, round(contrast(colors[a], colors[b]), 2)) for a, b in PAIRS if contrast(colors[a], colors[b]) < 4.5]
    assert not failed, f"text pairs under 4.5:1: {failed}"
    lowest = min(PAIRS, key=lambda p: contrast(colors[p[0]], colors[p[1]]))
    print(f"PASS {len(PAIRS)} text pairs, lowest {contrast(colors[lowest[0]], colors[lowest[1]]):.2f}:1 "
          f"({lowest[0]} on {lowest[1]})")

    document = (root / "docs/dev/ui-design.md").read_text()
    missing = [name for name, value in colors.items() if not re.search(rf"`{name}` \| `#{value:06X}`", document)]
    assert not missing, f"docs/dev/ui-design.md misses or has other values for: {missing}"
    print(f"PASS {len(colors)} colours documented")

    names = re.findall(r"#define PS4_UI_(?!THEME_H)(\w+) ", text)
    use = "".join(f"  (void)PS4_UI_{name};\n" for name in names)
    source = f'#include "ui_theme.h"\n#include "ui_theme.h"\nint main(void) {{\n{use}  return 0;\n}}\n'
    with tempfile.TemporaryDirectory() as temp:
        temp = Path(temp)
        for language, standard in (("c", "c11"), ("c++", "c++17"), ("objective-c", "c11")):
            subprocess.run(["clang", "-x", language, f"-std={standard}", "-Wall", "-Wextra", "-Werror", "-fsyntax-only",
                            "-I", str(header.parent), "-"], input=source, text=True, check=True)
            print(f"PASS compiles as {language}")
        if not shutil.which("swiftc"):
            print("SKIP Swift import: no swiftc")
            return
        swift = temp / "use.swift"
        swift.write_text("".join(f"_ = PS4_UI_{name}\n" for name in names))
        subprocess.run(["swiftc", "-typecheck", "-import-objc-header", str(header), str(swift)], check=True)
        print(f"PASS Swift imports all {len(names)} values")
        sources = sorted((root / "apps/macos-launcher").glob("*.swift"))
        subprocess.run(["swiftc", "-typecheck", "-parse-as-library", "-swift-version", "5", "-target",
                        "arm64-apple-macos26.0", "-import-objc-header", str(header), *map(str, sources)], check=True)
        print(f"PASS the launcher typechecks ({len(sources)} files)")


if __name__ == "__main__":
    main()
