#!/usr/bin/env python3
"""Measure the letters of the song titles in the menus, for the names of Persona 4's songs (docs/dev/persona4.md).

    python3 tools/dev/title_letters.py music_title_p3d.spr6 music_title_p5d.spr6 \\
        --output local/ps4recomp-full/pkg/runtime/games/p3d/p3d_song_letters.h

The two files are in mainmenu/init_p3.bin and init_p5.bin of data/ps4.cpk, the same on both games' discs and in all
languages. (The files of the same names next to those packs have the Japanese games' titles, in other typefaces; no menu
shows them.) Each has the titles of 63 songs as pictures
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
INK = 100  # of 255: what belongs to a letter
SOLID = 24  # what is seen of it
FLAT = set("ABDEFHIKLMNPRTXZfhiklmnrx")  # letters that end at the line they stand on
# What the pictures say, by their number: large|small. Left out: Japanese ones and those pressed together to fit.
SAID = ({
    1: "Brand New Days|(Yuyoyuppe Remix)", 2: "Mass Destruction|", 3: "|(Hideki Naganuma Remix)",
    4: "Want To Be Close|(ATOLS Remix)", 5: "Deep Mentality|(Lotus Juice Remix)",
    6: "Deep Breath Deep Breath|(Yuu Miyake Remix)", 7: "Soul Phrase", 8: "Light the Fire Up in the Night|",
    9: "Burn My Dread|(Novoiski REMIX)", 11: "Time|(ATLUS Kitajoh Remix)", 12: "Wiping All Out|(ATLUS Kozuka Remix)",
    13: "A Way of Life|(ATLUS Kitajoh Remix)", 14: "|(ATLUS Konishi Remix)", 15: "Light the Fire Up in the Night|",
    16: "Mass Destruction|(Tetsuya Kobayashi Remix)", 17: "Aria of the Soul|(t.komine REMIX)", 18: "Burn My Dread",
    19: "|(Daisuke Asakura Remix)", 20: "Memories of You|(ATLUS Meguro Remix)", 21: "Our Moment|(OP ver.)",
    22: "Moonlight Serendipity", 23: "Laser Beam|", 25: "Brand New Days", 27: "Tanaka's Amazing Commodities|",
    28: "A Way of Life|-Deep inside my mind Remix-", 29: "Today", 30: "Break Out Of...|(ATLUS Kitajoh Remix)",
    32: "Voice|(ATLUS Tsuchiya Remix)", 33: "Memories of You", 34: "More Than One Heart", 35: "Fate is In Our Hands",
    36: "Burn My Dread|(OP ver.)", 37: "P3 fes|(OP ver.)", 38: "Soul Phrase|(OP ver.)", 41: "Dance!|(OP ver.)",
    42: "Our Moment", 43: "Mass Destruction|(PERSONA MUSIC FES 2013)", 45: "unbreakable tie|(OP ver.)",
    46: "The Snow Queen|(ATLUS Tsuchiya Remix)", 47: "Will Power", 48: "Beneath the Mask", 49: "Opening|(OP ver.)",
    50: "Shadow World|(OP ver.)", 51: "Best Friends|(OP ver.)", 52: "Break Out Of...|(OP ver.)",
    53: "MAZE OF LIFE|(OP ver.)", 54: "changing me", 55: "Wake Up, Get Up, Get Out There|(OP ver.)",
    56: "BREAK IN TO BREAK OUT|(OP ver.)", 57: "The Whims of Fate|", 58: "Life Will Change|",
    59: "INFINITY|(ED ver.)", 60: "GROOVY", 61: "Pursuing My True Self|(OP ver.)",
}, {
    1: "Rivers In the Desert", 2: "Wake Up, Get Up, Get Out There|(Jazztronik Remix)", 3: "Keeper of Lust",
    4: "Blooming Villain|(ATLUS Konishi Remix)", 5: "Hoshi To Bokura To|(tofubeats Remix)",
    6: "Tokyo Daylight|(ATLUS Kozuka Remix)", 7: "Wake Up, Get Up, Get Out There",
    8: "Rivers In the Desert|(mito Remix)", 9: "Blooming Villain", 10: "Life Goes On", 11: "Price",
    12: "The Whims of Fate|(Yukihiro Fukutomi Remix)", 13: "Beneath the Mask|(KAIEN Remix)",
    14: "Will Power|(President Remix)", 15: "Last Surprise|", 16: "When Mother Was There|(ATLUS Kitajoh Remix)",
    17: "Life Will Change|(ATLUS Meguro Remix)", 19: "Last Surprise", 20: "Life Will Change", 21: "GROOVY|(OP ver.)",
    22: "One Nightbreak", 23: "Rivers In the Desert|", 25: "Last Surprise|(Jazztronik Remix)",
    27: "unbreakable tie|(OP ver.)", 28: "|(ATLUS Tsuchiya Remix)", 29: "Will Power", 30: "Beneath the Mask",
    31: "Opening|(OP ver.)", 32: "Shadow World|(OP ver.)", 33: "Best Friends|(OP ver.)",
    34: "Break Out Of...|(OP ver.)", 35: "MAZE OF LIFE|(OP ver.)", 36: "changing me",
    37: "Wake Up, Get Up, Get Out There|(OP ver.)", 38: "BREAK IN TO BREAK OUT|(OP ver.)", 39: "The Whims of Fate|",
    40: "Life Will Change|", 41: "INFINITY|(ED ver.)", 42: "GROOVY", 43: "Pursuing My True Self|(OP ver.)",
    45: "Tanaka's Amazing Commodities|", 46: "A Way of Life|-Deep inside my mind Remix-", 47: "Today",
    48: "Break Out Of...|(ATLUS Kitajoh Remix)", 50: "Voice|(ATLUS Tsuchiya Remix)", 52: "More Than One Heart",
    53: "Fate is In Our Hands", 54: "Burn My Dread|(OP ver.)", 55: "P3 fes|(OP ver.)", 56: "Soul Phrase|(OP ver.)",
    59: "Dance!|(OP ver.)", 60: "Our Moment", 61: "Mass Destruction|(PERSONA MUSIC FES 2013)",
})
# Letters that touch their neighbours in every title, or are only in a title left out above: picture, line, left, width,
# the row they stand on.
TOUCHING = ({}, {"J": (2, 1, 13, 12, 92), "Y": (18, 0, 2, 35, 67), "Z": (35, 0, 86, 33, 39)})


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


def shapes(picture, line) -> list[tuple[int, int, set]]:
    """The connected shapes of a line from left to right, dots with their letters: left, right, points."""
    ink = {(x, y) for y in range(*line) for x, value in enumerate(picture[y]) if value > INK}
    found = []
    while ink:
        todo = [ink.pop()]
        points = set(todo)
        while todo:
            x, y = todo.pop()
            for near in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                if near in ink:
                    ink.remove(near)
                    points.add(near)
                    todo.append(near)
        if len(points) > 7:
            across, down = zip(*points)
            found.append([min(across), max(across) + 1, min(down), max(down) + 1, points])
    small = [shape for shape in found if shape[1] - shape[0] < 15 and shape[3] - shape[2] < 15]
    large = [shape for shape in found if shape not in small]
    for dot in small:
        middle = (dot[0] + dot[1]) / 2
        # The dot of an i is above its letter, that of a ! below a shape as narrow.
        own = [shape for shape in large if shape[0] - 3 <= middle <= shape[1] + 3
               and (shape[2] >= dot[3] - 1 or shape[3] <= dot[2] + 1 and shape[1] - shape[0] < 15)]
        own = own or [shape for shape in large if dot[3] < sum(line) / 2 and shape[1] - shape[0] > 15 and shape[0] <= middle <= shape[1]]  # letters that touch
        if own:
            shape = min(own, key=lambda each: abs(each[0] + each[1] - 2 * middle))
            shape[0], shape[1] = min(shape[0], dot[0]), max(shape[1], dot[1])
            shape[4] |= dot[4]
        else:
            large.append(dot)
    return sorted(((left, right, points) for left, right, _, _, points in large), key=lambda each: each[0] + each[1])


def alone(picture, shape) -> bool:
    """Whether the box around the shape has nothing of its neighbours."""
    left, right, points = shape
    rows = [y for _, y in points]
    near = {(x + i, y + j) for x, y in points for i in (-1, 0, 1) for j in (-1, 0, 1)}
    return all(picture[y][x] <= SOLID or (x, y) in near for y in range(max(0, min(rows) - 1), min(HIGH, max(rows) + 2))
               for x in range(max(0, left - 1), min(WIDE, right + 1)))


def share(word: str, inks, size: int, widths, ratio: float):
    """Which letters of the word each run of ink has, by the letters' widths: [(first letter, how many)], or None."""
    def width(letter):
        own, other = widths.get((letter, size)), widths.get((letter, 1 - size))
        return own or (other * ratio if size else other / ratio) if own or other else None

    best = {0: (0.0, [])}
    for left, right, _ in inks:
        following = {}
        for first, (cost, path) in best.items():
            for count in range(1, min(4, len(word) - first) + 1):
                each = [width(letter) for letter in word[first:first + count]]
                off = (6 if count == 1 else 9) if None in each else abs(right - left - sum(each) + count - 1) + 2 * (count > 1)
                if first + count not in following or cost + off < following[first + count][0]:
                    following[first + count] = cost + off, [*path, (first, count)]
        best = following
    cost, path = best.get(len(word), (None, None))
    return path if path and cost <= 4 * len(word) else None


def find(titles, said, widths, ratio):
    """Letters as {(letter, size): [(width, picture, line, left, points, alone)]}, neighbours as (one, next, size, distance,
    a space between)."""
    letters, neighbours = defaultdict(list), []
    for (number, size), (picture, ink) in titles.items():
        line = said[number].split("|")[size]
        words = line.split(" ")
        wide = sorted(range(1, len(ink)), key=lambda i: ink[i - 1][1] - ink[i][0])[:len(words) - 1]
        cuts = [0, *sorted(wide), len(ink)]
        before = None  # the last letter of the word before, and where it ends
        for word, i, j in zip(words, cuts, cuts[1:]):
            path = [(k, 1) for k in range(len(word))] if j - i == len(word) else share(word, ink[i:j], size, widths, ratio)
            last = None
            for (first, count), shape in zip(path or [], ink[i:j]):
                left, right, points = shape
                if last and last[0] == first - 1:
                    neighbours.append((word[first - 1], word[first], size, left - last[1], False))
                if before and first == 0:
                    neighbours.append((before[0], word[0], size, left - before[1], True))
                if count == 1:
                    letters[word[first], size].append((right - left, number, size, left, points, alone(picture, shape)))
                each = [widths.get((letter, size)) for letter in word[first:first + count]]
                if count == 2 and None not in each:  # what they overlap
                    neighbours.append((word[first], word[first + 1], size, right - left - sum(each), False))
                if count == 1 and each[0] and right - left > each[0] + 2:  # with a part of its neighbour, such as a dot
                    right = left + each[0]
                last = first + count - 1, right
            before = (word[-1], last[1]) if last and last[0] == len(word) - 1 else None
    return letters, neighbours


def distances(neighbours, ratio):
    """What each letter keeps free on its left and right, the width of a space, and what pairs stand apart from that, all
    in points of the large size."""
    left, right, space = defaultdict(float), defaultdict(float), 14.0
    pairs = defaultdict(list)
    for one, following, size, distance, apart in neighbours:
        pairs[one, following, apart].append(distance / (ratio if size else 1))
    pairs = {key: median(values) for key, values in pairs.items()}
    for _ in range(400):
        after, ahead, spaces = defaultdict(list), defaultdict(list), []
        for (one, following, apart), free in pairs.items():
            if apart:
                spaces.append(free - right[one] - left[following])
            after[one].append(free - space * apart - left[following])
            ahead[following].append(free - space * apart - right[one])
        for side, seen in ((right, after), (left, ahead)):
            for letter, values in seen.items():
                side[letter] = (side[letter] + median([*values, 1.0] if len(values) < 3 else values)) / 2
        space = median(spaces)
    apart = {(one, following): free - right[one] - left[following] for (one, following, spaced), free in pairs.items() if not spaced}
    return left, right, space, {pair: value for pair, value in apart.items() if abs(value) >= 1}


def measure(pictured, said, touching):
    titles = {}
    for number, text in said.items():
        found = lines(pictured[number])
        for size, line in enumerate(text.split("|")):
            if line:
                titles[number, size] = pictured[number], shapes(pictured[number], found[size])
    ratio, widths = 0.79, {}
    for _ in range(5):
        letters, neighbours = find(titles, said, widths, ratio)
        # A letter with a part of its neighbour is too wide, never too narrow.
        widths = {key: sorted(each[0] for each in seen)[len(seen) // 4] for key, seen in letters.items()}
        ratio = median(widths[letter, 1] / widths[letter, 0] for letter, size in widths
                       if not size and (letter, 1) in widths and widths[letter, 0] > 18)
    left, right, space, apart = distances(neighbours, ratio)

    stands = defaultdict(list)  # the row the letters stand on, for each line of each picture
    for (letter, _), seen in letters.items():
        for _, number, size, _, points, _ in seen:
            if letter in FLAT:
                stands[number, size].append(max(y for _, y in points) + 1)
    for (letter, _), seen in letters.items():
        for _, number, size, _, points, _ in seen:
            if letter in "UOGaceot" and (number, size) not in stands:  # round ones end a point lower
                stands[number, size] = [max(y for _, y in points)]
    stands = {key: round(median(rows)) for key, rows in stands.items()}
    rows = {}
    for (letter, size), seen in letters.items():
        middle = widths[letter, size]
        fit = [each for each in seen if abs(each[0] - middle) <= 1 and (each[1], size) in stands]
        if not fit:
            continue
        # One point around the shape for its soft edge. Its neighbours may reach into that box: p3d_song_names.c leaves
        # out all but the largest shape, which needs a letter in one part.
        whole = [each for each in fit if each[5]]
        if not whole and letter in "ij!":
            continue
        width, number, _, start, points, _ = min(whole or fit, key=lambda each: (abs(each[0] - middle), each[1]))
        top, bottom = max(0, min(y for _, y in points) - 1), min(HIGH, max(y for _, y in points) + 2)
        edge = min(1, start)
        rows[letter, size] = [number, start - edge, top, width + edge + 1, bottom - top, stands[number, size] - top,
                              round(8 * (left[letter] - edge)), round(8 * (right[letter] - 1))]
    for letter, (number, line, start, width, stand) in touching.items():
        band = lines(pictured[number])[line]
        inked = [y for y in range(*band) if max(pictured[number][y][start:start + width]) > SOLID]
        rows[letter, line] = [number, start, inked[0], width, inked[-1] + 1 - inked[0], stand - inked[0],
                              round(8 * left[letter]), round(8 * right[letter])]
    return rows, ratio, space, apart


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("p3", type=Path)
    parser.add_argument("p5", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    text = ["// Written by tools/dev/title_letters.py: where the letters of the song titles are in the games' pictures.",
            "// Letter, small, picture, left, top, width, height, height above the line, free on its left and right in 1/8 points.", ""]

    def quoted(letter):
        return "'\\''" if letter == "'" else f"'{letter}'"

    def table(kind, name, entries):
        text.append(f"static const {kind} {name}[] = {{")
        line = "   "
        for entry in entries:
            if len(line + entry) > 122:
                text.append(line)
                line = "   "
            line += f" {entry},"
        text.extend([line, "};"])

    sizes = []
    for name, file, said, touching in zip("35", (args.p3, args.p5), SAID, TOUCHING):
        rows, ratio, space, apart = measure(pictures(file), said, touching)
        sizes.append((ratio, space))
        table("SongLetter", f"kLetters{name}", [f"{{{quoted(key[0])}, {key[1]}, {', '.join(map(str, row))}}}" for key, row in sorted(rows.items())])
        text.append("// Pairs that stand closer together or further apart than their letters say, in 1/8 points.")
        table("SongPair", f"kPairs{name}", [f"{{{quoted(one)}, {quoted(following)}, {round(8 * value)}}}" for (one, following), value in sorted(apart.items())])
    text += ["// The small size as a part of the large one, and the width of a space, for Persona 3's and Persona 5's.",
             "static const float kSmall[2] = {%.4ff, %.4ff}, kSpace[2] = {%.2ff, %.2ff};" % (*(s[0] for s in sizes), *(s[1] for s in sizes)), ""]
    args.output.write_text("\n".join(text))


if __name__ == "__main__":
    main()
