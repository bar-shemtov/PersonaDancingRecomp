#!/usr/bin/env python3
"""Run a developer build with commands for the game, then report what happened (docs/dev/testing.md).

    python3 tools/dev/drive_game.py --build generated/p3d/my-build --game /path/to/CUSA12636 \\
        --other-game /path/to/CUSA12380 --output local/probes/finale --shots 4 "play 218 hard perfect"

Each argument after the options is one command of the development control (PS4_DEV_CONTROL), in order.
The game runs through tools/boot_probe.py: one instance at a time, a copy of the test saves, its own
settings file. After --seconds it is closed. Prints the game's answers and the frame rate after the last
command; exits with 1 when a command failed or got no answer, or when the game stopped by itself.
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
ANSWER = re.compile(r"^\[dev\] (ok|failed): (.*)$")
FPS = re.compile(r"flips/s=(\d+)")


def report(log: str, commands: list[str]) -> tuple[list[str], list[int], bool]:
    """(lines to show, frame rate each second after the last answer, success) for a finished run's log."""
    shown, fps, answers, failed = [], [], 0, False
    for line in log.splitlines():
        if match := ANSWER.match(line):
            answers += 1
            failed |= match[1] == "failed"
            fps = []
        elif match := FPS.search(line):
            fps.append(int(match[1]))
        if line.startswith("[dev] ") or line.startswith("FATAL"):
            shown.append(line)
            failed |= line.startswith("FATAL")
    if answers < len(commands) and not failed:
        shown.append(f"no answer to: {commands[answers]}")
        failed = True
    return shown, fps, not failed


def settings(height: int, cap: int, menus: str) -> str:
    return (f"[system]\nskipIntro = true\n\n[display]\nframeRateCap = {cap}\nrenderHeight = {height}\n"
            f"menuLook = \"{menus}\"\n")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, required=True, help="output folder of tools/full_boot_build.py")
    parser.add_argument("--game", type=Path, required=True, help="extracted folder of the game that was built")
    parser.add_argument("--other-game", type=Path, help="extracted folder of the other game, for its songs")
    parser.add_argument("--dlc", type=Path, help="add-on folder of the game (an empty one: no add-ons)")
    parser.add_argument("--saves", type=Path, help="save folder; the game writes to it, so give a copy")
    parser.add_argument("--env", action="append", default=[], metavar="NAME=VALUE",
                        help="environment variable for the game, for example PS4_FRAME_TIME_TRACE=1")
    parser.add_argument("--output", type=Path, required=True, help="new folder under local/ for the log and pictures")
    parser.add_argument("--seconds", type=int, default=45, help="run time including the start (default 45)")
    parser.add_argument("--height", type=int, default=720, help="render height (default 720)")
    parser.add_argument("--cap", type=int, default=60, help="frame rate cap (default 60)")
    parser.add_argument("--menus", choices=("auto", "p3", "p5"), default="auto", help="whose menus (default: the game's own)")
    parser.add_argument("--shots", type=float, metavar="SECONDS",
                        help="macOS: a picture of the window this often, after the first answer")
    parser.add_argument("commands", nargs="+", metavar="COMMAND")
    args = parser.parse_args()
    if args.output.exists():
        parser.error(f"{args.output} exists; use a new name for each run")
    binary = args.build / "ps4_app"
    for path in filter(None, (binary, args.game, args.other_game, args.dlc, args.saves)):
        if not path.exists():
            parser.error(f"{path} does not exist")

    work = args.output.with_name(args.output.name + "-input")
    work.mkdir(parents=True, exist_ok=True)
    (work / "config.toml").write_text(settings(args.height, args.cap, args.menus))
    (work / "commands").write_text("".join(command + "\n" for command in args.commands))
    env = {key: value for key, value in os.environ.items() if not key.startswith("PS4_")}
    env |= dict(item.split("=", 1) for item in args.env)
    env |= {"PS4_CONFIG_PATH": str((work / "config.toml").resolve()), "PS4_DEV_CONTROL": str((work / "commands").resolve())}
    for name, path in (("PS4_OTHER_GAME_DIR", args.other_game), ("PS4_ADDCONT_DIR", args.dlc),
                       ("PS4_SAVEDATA_DIR", args.saves)):
        if path:
            env[name] = str(path.resolve())
    started = time.monotonic()
    probe = subprocess.Popen([sys.executable, str(ROOT / "tools/boot_probe.py"), "--binary", str(binary), "--app-dir",
                              str(args.game), "--output", str(args.output), "--timeout", str(args.seconds)],
                             env=env, stdout=subprocess.DEVNULL)
    log = args.output / "launch.log"
    if args.shots:
        while probe.poll() is None and not (log.exists() and "[dev] ok" in log.read_text(errors="replace")):
            time.sleep(0.5)
        if probe.poll() is None:
            # Its --duration counts from the start of the game.
            subprocess.run([sys.executable, str(ROOT / "tools/oracle/capture_window.py"), "--out",
                            str(args.output / "shots"), "--owner", "ps4_app", "--duration", str(args.seconds - 2),
                            "--interval", str(args.shots)])
    result = probe.wait()
    if not log.exists():
        print("the game did not start", file=sys.stderr)
        return 1
    shown, fps, success = report(log.read_text(errors="replace"), args.commands)
    print("\n".join(shown))
    if fps:
        print(f"frames per second after the last command: lowest {min(fps)}, {' '.join(map(str, fps))}")
    if result != 2:  # boot_probe: 2 = still running when the time was over
        print(f"the game stopped by itself (boot_probe {result}) after {time.monotonic() - started:.0f} s")
        success = False
    print(f"log: {log}")
    return 0 if success else 1


if __name__ == "__main__":
    raise SystemExit(main())
