#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the mouse in the game's own menus without launching the game.

Builds core/ps4_game_mouse.c and modules/libScePad/ps4_p3d_menu_mouse.c from the local runtime
sources with game_mouse_fixture.c (config access replaced by a stub, a fake clock, synthetic guest
memory) and runs it.

Checks: window -> 960x540 layout mapping (16:9, pillarbox, letterbox, outside, round trip with the
inverse used by PS4_MOUSE_SCRIPT); hit testing; PS4_MOUSE_SCRIPT parsing (every step kind and
malformed scripts) and timed replay through the window-event path; per-site event counting (moves,
presses on the button-down edge, wheel fractions, right presses, letterbox bars, stale sites start
fresh, [input] mouse off); the list state ports (cursor steps with margins, set row); the shared list
hook and the pad virtual-button hook on synthetic guest state (main menu with its cursor-dependent
rows, song list hover/wheel/click, config and CUSTOM option lists with OK and value controls, the
choice window over the result screen, unknown callers untouched, mouse off, unexpected state disables
a menu without writes); the own-cursor music select menus (stepping through the game's Up/Down tests,
click then Cross, wheel, skipped rows, right click); the Yes/No choice; the result screen; the SORT menu
and the notice window; the button legend (entries recorded from the game's draw walk act as buttons: one
press per tap, held while the pointer is down, halves of two-direction entries, hidden entries, other
hooks not seeing a legend press, mouse off, unexpected state); the fallback of the pad hook (Cross / Circle
on screens no hook owns, off while a menu hook polls, on a legend entry and while note input is judged);
touch: the gesture state machine (tap on lift, slop, drag with axis lock and no jump at the slop, coasting after a
flick with UIScrollView's decay, a new touch or a list end stopping it, swipes, cancelled and consumed touches,
stale sites, [input] mouse off, back to mouse mode), the touch script steps (tap, tdown, tmove, tup, drag) and
their replay, the list scroll port (cursor stays on its item, pushed by the window edges, never before an option
list's first item), lists under a finger (rows per finger distance from the row pitch, silent scrolling with one
reported move when the finger rests or the scroll ends, flick travel, tap-selects / tap-confirms on preview lists,
unchanged mouse clicks, difficulty swipes, drags beside a list, config rows), the song list's sub-row draw offset
hooks (rows and band follow the finger, no jump when the list steps, settle, only while the list updates, bad
values disable it), the legend under a finger (press on touch-down, hold, consumed lift) and own-cursor menus
(tap = step and confirm; a long character list moved by a drag); the menus of the second pass (TUTORIAL rows and
tabs, SOCIAL's character list yielding to its event list, COLLECTION's lists, the viewer menu's separator, tap-select
on the outfit list, the score list's difficulty arrows, the 3-entry choice window, SYSTEM -> CROSS-SAVE Save / Load,
GAME MODE, the staff roll, and the dance scene / replay markers that switch the fallback off and on); note buttons
under fingers while a song is played (the nearest of the six drawn targets inside the left and right bands, the
slanted border between two targets, scratch between the bands, a finger in a side bar (wide phone pillarbox) scratches on its side and never presses a
note, pause; hold until the finger lifts, a tap shorter
than a frame, one finger per button, a lift that is no scratch, the button following a sliding finger with a margin,
swipe = scratch by the game's rule (slow slide: none; 30 units in a frame: one; the same movement: no second; a
turn: the next; a flick shorter than a frame), the L1/R1 option test answered only in a scratch frame, two
scratches in consecutive updates, nothing without a running song / for a finger that was down before it / in a
top or bottom bar / with the mouse off, release when the song stops or the pointer leaves, the measured touch-to-pad
latency, the script's finger); the settings-menu gestures and the song screen's pause button (runtime/gpu/ps4gpu/
menu_gesture.h: the hold behind L3+R3 fires once after 1 s and not for a short press; the pause button off on macOS
by default, shown only during note input, tap = OPTIONS on the lift, a sub-frame tap, no second OPTIONS right
after, long press = the settings menu at 800 ms with drawn progress, sliding off cancels, mouse click and hold,
hidden while paused and with the mouse off; two fingers held still outside songs open the menu after 1 s, moving
fingers cancel, three fingers / one finger / two fingers holding notes in a song open nothing); fingers
held while the image moves or resizes (no scratch, slide, drag or lost tap) and the pause button beside
the fold of the book posture. A second run has Persona 5's menus: a tap on their lists, tabs, dancers and partners.

Usage: python3 tests/runtime/game_mouse_test.py [--build-dir DIR]
"""
import argparse
import shlex
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
RUNTIME = REPO / "local/ps4recomp-full/pkg/runtime"
TOOLS = REPO / "tests/runtime"
DEFAULT_BUILD = REPO / "local/game-mouse-test-build"


def run(command, **kwargs):
    print("+", shlex.join(str(c) for c in command), flush=True)
    return subprocess.run(command, cwd=REPO, capture_output=True, text=True, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD)
    args = parser.parse_args()
    args.build_dir.mkdir(parents=True, exist_ok=True)
    fixture = args.build_dir / "game_mouse_fixture"
    build = run(["clang", "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror",
                 *(["-DPS4_LINUX_CPU", f"-I{REPO / 'runtime/linux'}"] if sys.platform == "linux" else []),
                 f"-I{RUNTIME / 'core'}", f"-I{RUNTIME / 'games/p3d'}", f"-I{RUNTIME / 'modules/libScePad'}",
                 f"-I{RUNTIME / 'modules/libSceVideoOut'}", f"-I{REPO / 'runtime/gpu/ps4gpu'}",
                 "-DPS4_PAUSE_BUTTON_TEST=1", "-o", str(fixture),
                 str(TOOLS / "game_mouse_fixture.c"), str(RUNTIME / "core/ps4_game_mouse.c"),
                 str(RUNTIME / "modules/libScePad/ps4_p3d_menu_mouse.c"), str(RUNTIME / "core/ps4_game.c"),
                 str(RUNTIME / "games/p3d/p3d_dev_control.c"), "-lm"])
    if build.returncode != 0:
        sys.exit(f"fixture build failed:\n{build.stderr}")
    for look in ([], ["p5"]):
        result = run([str(fixture), *look])
        sys.stdout.write(result.stdout)
        sys.stdout.write(result.stderr)
        if result.returncode != 0:
            sys.exit("game mouse checks failed")
        print("game mouse checks passed:", result.stdout.strip().splitlines()[-1])


if __name__ == "__main__":
    main()
