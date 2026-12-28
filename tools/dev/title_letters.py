#!/usr/bin/env python3
"""Measure the letters of the song titles in the menus, for the names of Persona 4's songs (docs/dev/persona4.md).

    python3 tools/dev/title_letters.py music_title_p3d.spr6 music_title_p5d.spr6 \\
        --output local/ps4recomp-full/pkg/runtime/games/p3d/p3d_song_letters.h

The two files are in mainmenu/ of data/ps4.cpk, the same on both games' discs. Each has the titles of 63 songs as pictures
of 880 x 106 points, white with opacity: a line of large letters and for most a second line of small ones, both of one
typeface. This finds each letter in them and how far it stands from its neighbours; p3d_song_names.c sets other names with
that. The output has places and distances only, no pictures. Needs clang.
"""

from __future__ import annotations

import argparse
from collections import defaultdict
import ctypes
from pathlib import Path
from statistics import median
import subprocess
import tempfile

BC7 = Path(__file__).parents[2] / "local/ps4recomp-full/pkg/runtime/games/p3d/p3d_bc7.c"
WIDE, HIGH, SHEET, PARTS = 880, 106, 1024, 9
SOLID = 20  # of 255: what counts as ink between letters
FLAT = set("ABDEFHIKLMNPRTXZfhiklmnrx")  # letters that end at the line they stand on
# What the pictures say, by their number: large|small. Left out: Japanese ones and those pressed together to fit.
SAID = ({
    1: "Brand New Days|(Yuyoyuppe Remix)", 2: "Mass Destruction|", 3: "|(Hideki Naganuma Remix)",
    4: "Want To Be Close|(ATOLS Remix)", 5: "|(Lotus Juice Remix)", 6: "Deep Breath Deep Breath|(Yuu Miyake Remix)",
    7: "Soul Phrase", 8: "Light the Fire Up in the Night|", 9: "Burn My Dread|(Novoiski REMIX)",
    11: "Time|(ATLUS Kitajoh Remix)", 12: "Wiping All Out|(ATLUS Kozuka Remix)",
    13: "A Way of Life|(ATLUS Kitajoh Remix)", 14: "Heartful Cry|(ATLUS Konishi Remix)",
    15: "Light the Fire Up in the Night|", 16: "Mass Destruction|(Tetsuya Kobayashi Remix)", 18: "Burn My Dread",
    19: "|(Daisuke Asakura Remix)", 20: "|(ATLUS Meguro Remix)", 21: "Our Moment|(OP ver.)",
    22: "Moonlight Serendipity", 23: "Laser Beam|", 24: "Burn My Dread -Last Battle-", 25: "Brand New Days",
    28: "A Way of Life|-Deep inside my mind Remix-", 29: "Today", 30: "Break Out Of...|(ATLUS Kitajoh Remix)",
    32: "Voice|(ATLUS Tsuchiya Remix)", 34: "More Than One Heart", 35: "Fate is In Our Hands",
    36: "Burn My Dread|(OP ver.)", 37: "P3 fes|(OP ver.)", 38: "Soul Phrase|(OP ver.)", 40: "Heartful Cry|",
    41: "Dance!|(OP ver.)", 42: "Our Moment", 43: "Mass Destructiion|(PERSONA MUSIC FES 2013)",
    44: "Dream of Butterfly|(OP ver.)", 45: "unbreakable tie|(OP ver.)", 46: "|(ATLUS Tsuchiya Remix)",
    48: "Beneath the Mask", 50: "Shadow World|(OP ver.)", 51: "Best Friends|(OP ver.)",
    52: "Break Out Of...|(OP ver.)", 53: "MAZE OF LIFE|(OP ver.)", 54: "changing me",
    55: "Wake Up, Get Up, Get Out There|(OP ver.)", 56: "Break In To Break Out|(OP ver.)", 57: "The Whims of Fate|",
    58: "Life Will Change|", 59: "INFINITY|(ED ver.)", 60: "GROOVY", 61: "Pursuing My True Self|(OP ver.)",
}, {
    1: "Rivers In the Desert", 2: "Wake Up, Get Up, Get Out There|(Jazztronik Remix)", 3: "Keeper of Lust",
    4: "Blooming Villain|(ATLUS Konishi Remix)", 5: "|(tofubeats Remix)", 6: "Tokyo Daylight|(ATLUS Kozuka Remix)",
    7: "Wake Up, Get Up, Get Out There", 8: "Rivers In the Desert|(Mito Remix)", 9: "Blooming Villain",
    10: "Life Goes On", 11: "Price", 12: "The Whims of Fate|(Yukihiro Fukutomi Remix)",
    13: "Beneath the Mask|(KAIEN Remix)", 14: "Will Power|(Shacho Remix)", 15: "Last Surprise|",
    16: "|(ATLUS Kitajoh Remix)", 17: "Life Will Change|(ATLUS Meguro Remix)", 19: "Last Surprise",
    20: "Life Will Change", 21: "GROOVY|(OP ver.)", 22: "One Nightbreak", 23: "Rivers In the Desert|",
    25: "Last Surprise|(Jazztronik Remix)", 26: "Dream of butterfly|(OP ver.)", 27: "unbreakable tie|(OP ver.)",
    28: "|(ATLUS Tsuchiya Remix)", 29: "Will Power", 30: "Beneath the Mask", 32: "Shadow World|(OP ver.)",
    33: "Best Friends|(OP ver.)", 34: "Break Out Of...|(OP ver.)", 35: "MAZE OF LIFE|(OP ver.)", 36: "changing me",
    37: "Wake Up, Get Up, Get Out There|(OP ver.)", 38: "Break In To Break Out|(OP ver.)", 39: "The Whims of Fate|",
    40: "Life Will Change|", 41: "INFINITY|(OP ver.)", 42: "GROOVY", 43: "Pursuing My True Self|(OP ver.)",
    46: "A Way of Life|-Deep inside my mind Remix-", 47: "Today", 48: "Break Out Of...|(ATLUS Kitajoh Remix)",
    50: "Voice|(ATLUS Tsuchiya Remix)", 52: "More Than One Heart", 53: "Fate is In Our Hands",
    54: "Burn My Dread|(OP ver.)", 55: "P3 fes|(OP ver.)", 56: "Soul Phrase|(OP ver.)", 58: "Heartful Cry|",
    59: "Dance!|(OP ver.)", 60: "Our Moment", 61: "Mass Destructiion|(PERSONA MUSIC FES 2013)",
})
# Letters that nowhere stand apart from their neighbours, or only in a title left out above: picture, line, left, width and
# the row they stand on.
TOUCHING = ({"Y": (59, 0, 198, 37, 47), "K": (8, 1, 23, 33, 104), "J": (8, 1, 169, 25, 104), "'": (10, 0, 379, 7, 73)},
            {"Y": (41, 0, 186, 35, 43), "Z": (35, 0, 86, 31, 43), "J": (18, 0, 2, 28, 71)})


def pictures(file: Path) -> dict[int, list[bytes]]:
    """The opacity of each title, as rows."""
    data = file.read_bytes()
    with tempfile.TemporaryDirectory() as folder:
        library = Path(folder) / "bc7.dylib"
        subprocess.run(["clang", "-O2", "-dynamiclib", BC7, "-o", library], check=True)
        block = ctypes.CDLL(str(library)).p3d_bc7_block
        out = (ctypes.c_uint8 * 64)()
        found = {}
        at = 0
        for sheet in range(7):
            at = data.index(b"GNF \xf8\0\0\0", at) + 0x100
            points = bytearray(SHEET * SHEET)
            for y in range(SHEET // 4):
                for x in range(SHEET // 4):
                    tile = sum((x >> i & 1) << 2 * i | (y >> i & 1) << 2 * i + 1 for i in range(3))
                    start = at + 16 * ((y // 8 * (SHEET // 32) + x // 8) * 64 + tile)
                    block(data[start:start + 16], out)
                    for row in range(4):
                        to = (4 * y + row) * SHEET + 4 * x
                        points[to:to + 4] = bytes(out)[16 * row + 3:16 * row + 16:4]
            for i in range(PARTS):
                top = 2 + (HIGH + 2) * i
                found[sheet * PARTS + i + 1] = [bytes(points[y * SHEET + 2:y * SHEET + 2 + WIDE]) for y in range(top, top + HIGH)]
    return found


def runs(values, over: int) -> list[tuple[int, int]]:
    found, start = [], None
    for i, value in enumerate([*values, 0]):
        if value > over and start is None:
            start = i
        elif value <= over and start is not None:
            found.append((start, i))
            start = None
    return found


def lines(picture) -> list[tuple[int, int]]:
    return runs([max(row) for row in picture], 24)


def columns(picture, line) -> list[tuple[int, int]]:
    return runs([max(column) for column in zip(*picture[line[0]:line[1]])], SOLID)


def share(word: str, inks, size: int, widths, ratio: float):
    """Which letters of the word each run of ink has, by the letters' widths: [(first letter, how many)], or None."""
    def width(letter):
        own, other = widths.get((letter, size)), widths.get((letter, 1 - size))
        return own or (other * ratio if size else other / ratio) if own or other else None

    best = {0: (0.0, [])}
    for left, right in inks:
        following = {}
        for first, (cost, path) in best.items():
            for count in range(1, min(4, len(word) - first) + 1):
                each = [width(letter) for letter in word[first:first + count]]
                off = (6 if count == 1 else 9) if None in each else abs(right - left - sum(each) - (count - 1)) + 2 * (count > 1)
                if first + count not in following or cost + off < following[first + count][0]:
                    following[first + count] = cost + off, [*path, (first, count)]
        best = following
    cost, path = best.get(len(word), (None, None))
    return path if path and cost <= 4 * len(word) else None


def find(titles, said, widths, ratio):
    """Letters as {(letter, size): [(width, picture, line, left)]}; neighbours as (one, next, size, distance, a space between)."""
    letters, neighbours = defaultdict(list), []
    for number, text in said.items():
        for size, line in enumerate(text.split("|")):
            if not line:
                continue
            ink = columns(titles[number], lines(titles[number])[size])
            words = line.split(" ")
            wide = sorted(range(1, len(ink)), key=lambda i: ink[i - 1][1] - ink[i][0])[:len(words) - 1]
            cuts = [0, *sorted(wide), len(ink)]
            before = None  # the last letter of the word before, and where it ends
            for word, i, j in zip(words, cuts, cuts[1:]):
                path = [(k, 1) for k in range(len(word))] if j - i == len(word) else share(word, ink[i:j], size, widths, ratio)
                last = None
                for (first, count), (left, right) in zip(path or [], ink[i:j]):
                    if count == 1:
                        letters[word[first], size].append((right - left, number, size, left))
                        if last and last[0] == first - 1:
                            neighbours.append((word[first - 1], word[first], size, left - last[1], False))
                        if before and first == 0:
                            neighbours.append((before[0], word[0], size, left - before[1], True))
                        last = first, right
                before = (word[-1], last[1]) if last and last[0] == len(word) - 1 else None
    return letters, neighbours


def distances(neighbours, ratio):
    """What each letter keeps free on its left and right, and the width of a space, in points of the large size."""
    left, right, space = defaultdict(float), defaultdict(float), 14.0
    for _ in range(400):
        after, ahead, spaces = defaultdict(list), defaultdict(list), []
        for one, following, size, distance, apart in neighbours:
            free = distance / (ratio if size else 1)
            if apart:
                spaces.append(free - right[one] - left[following])
            free -= space * apart
            after[one].append(free - left[following])
            ahead[following].append(free - right[one])
        for side, seen in ((right, after), (left, ahead)):
            for letter, values in seen.items():
                side[letter] = side[letter] / 2 + (sum(values) + 2) / (len(values) + 1) / 2
        space = median(spaces)
    return left, right, space


def measure(titles, said, touching):
    ratio, widths = 0.79, {}
    for _ in range(4):
        letters, neighbours = find(titles, said, widths, ratio)
        widths = {key: median(each[0] for each in seen) for key, seen in letters.items()}
        both = [widths[letter, 1] / widths[letter, 0] for letter, size in widths if not size and (letter, 1) in widths and widths[letter, 0] > 18]
        ratio = median(both)
    left, right, space = distances(neighbours, ratio)
    letters = {key: seen for key, seen in letters.items() if key[0] not in touching or key[1]}
    for letter, (number, line, start, width, _) in touching.items():
        letters[letter, 0] = [(width, number, line, start)]

    def ends(number, line, start, width, over):
        top, bottom = lines(titles[number])[line]
        rows = [y for y in range(top, bottom) if max(titles[number][y][start:start + width]) > over]
        return rows[0], rows[-1] + 1

    stands = {}  # the line the letters stand on, for each line of each picture
    for (letter, _), seen in letters.items():
        for width, number, line, start in seen:
            if letter in FLAT:
                stands.setdefault((number, line), []).append(ends(number, line, start, width, 128)[1])
    stands = {key: round(median(rows)) for key, rows in stands.items()}
    stands |= {(each[0], each[1]): each[4] for each in touching.values()}
    rows = {}
    for (letter, size), seen in letters.items():
        middle = median(each[0] for each in seen)
        width, number, line, start = min(seen, key=lambda each: (abs(each[0] - middle), each[1]))
        top, bottom = ends(number, line, start, width, 8)
        l, r = (left.get(letter, 2.5), right.get(letter, 2.5))
        if letter in "VY":  # hardly any stand next to another; these fill their whole width
            l, r = min(l, 0.5), min(r, 0.5)
        rows[letter, size] = [number, start, top, width, bottom - top, stands[number, line] - top, round(8 * l), round(8 * r)]
    if ("'", 0) not in rows:  # a comma as high as the capitals
        comma, capital = rows[",", 0], rows["D", 0]
        rows["'", 0] = [*comma[:5], capital[5], *comma[6:]]
    return rows, ratio, space


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("p3", type=Path)
    parser.add_argument("p5", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    text = ["// Written by tools/dev/title_letters.py: where the letters of the song titles are in the games' pictures.",
            "// Letter, small, picture, left, top, width, height, height above the line, free on its left and right in 1/8 points.", ""]
    sizes = []
    for name, file, said, touching in zip("35", (args.p3, args.p5), SAID, TOUCHING):
        rows, ratio, space = measure(pictures(file), said, touching)
        sizes.append((ratio, space))
        text.append(f"static const SongLetter kLetters{name}[] = {{")
        line = "   "
        for (letter, size), row in sorted(rows.items()):
            shown = "\\'" if letter == "'" else letter
            entry = f" {{'{shown}', {size}, {', '.join(map(str, row))}}},"
            if len(line + entry) > 124:
                text.append(line)
                line = "   "
            line += entry
        text += [line, "};"]
    text += ["// The small size as a part of the large one, and the width of a space, for Persona 3's and Persona 5's.",
             "static const float kSmall[2] = {%.4ff, %.4ff}, kSpace[2] = {%.2ff, %.2ff};" % (*(s[0] for s in sizes), *(s[1] for s in sizes)), ""]
    args.output.write_text("\n".join(text))


if __name__ == "__main__":
    main()
