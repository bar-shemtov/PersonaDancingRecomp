#!/usr/bin/env python3
"""Run a command while holding the machine-wide game-instance lock.

Use for anything that runs the game or a heavy GPU workload outside
tools/boot_probe.py (shadPS4 reference runs, replay benchmarks), so only one
such instance runs at a time:

    python3 tools/with_game_lock.py -- ./shadps4 -i path/to/eboot.bin
"""
import subprocess
import sys

from boot_probe import acquire_game_lock


def main() -> int:
    args = sys.argv[1:]
    if args[:1] == ["--"]:
        args = args[1:]
    if not args:
        print(__doc__, file=sys.stderr)
        return 2
    lock = acquire_game_lock()
    try:
        return subprocess.call(args)
    finally:
        lock.close()


if __name__ == "__main__":
    raise SystemExit(main())
