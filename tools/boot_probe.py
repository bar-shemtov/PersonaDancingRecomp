"""Capture a bounded full-game launch without treating a timeout as success."""

import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import time

import game_profiles
import ps4_intake

ROOT = Path(__file__).resolve().parents[1]
# One game instance at a time on this machine: every probe holds this lock while the
# game runs, and a second probe waits for it instead of overloading the computer.
GAME_LOCK = ROOT / "local/.game-instance.lock"
# The runtime's data root: Application Support on macOS, the XDG data directory on Linux.
if sys.platform == "linux":
    DATA_ROOT = Path(os.environ.get("XDG_DATA_HOME") or Path.home() / ".local/share") / "PS4Recomp"
else:
    DATA_ROOT = Path.home() / "Library/Application Support/PS4Recomp"
PLAYER_SAVES = DATA_ROOT / "saves"


def game_folders(app: Path) -> tuple[Path, Path, Path]:
    """(test saves, staged add-ons, player add-ons) of the game in app, chosen by its title: the shared
    test save (everything unlocked) under local/<game>/saves/unlocked, staged add-ons (content-ID-named
    entries) under local/<game>/dlc-1/addcont, else the player's <data>/<TITLE_ID>/addcont. One game's
    saves or add-ons are never handed to another."""
    title = ps4_intake.parse_sfo((app / "sce_sys/param.sfo").read_bytes()).get("TITLE_ID")
    profile = game_profiles.for_title(title)
    return (ROOT / "local" / profile.key / "saves/unlocked", ROOT / "local" / profile.key / "dlc-1/addcont",
            DATA_ROOT / profile.title_id / "addcont")


def acquire_game_lock():
    GAME_LOCK.parent.mkdir(parents=True, exist_ok=True)
    handle = GAME_LOCK.open("a+")
    try:
        fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        handle.seek(0)
        print(f"Another game instance is running ({handle.read().strip() or 'unknown'}); waiting",
              file=sys.stderr, flush=True)
        fcntl.flock(handle, fcntl.LOCK_EX)
    handle.seek(0)
    handle.truncate()
    handle.write(f"pid {os.getpid()} started {time.strftime('%H:%M:%S')}\n")
    handle.flush()
    return handle


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--app-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=30)
    parser.add_argument("--lldb", action="store_true")
    parser.add_argument("--graphics-capture", action="store_true")
    args = parser.parse_args()
    try:
        binary = args.binary.resolve()
        app = args.app_dir.resolve()
        output = args.output.resolve()
        if not output.is_relative_to(ROOT / "local") or output.exists():
            raise ValueError("Choose a fresh ignored local/ evidence directory")
        if args.timeout < 1:
            raise ValueError("Timeout must be positive")
        test_saves, dlc_staging, player_dlc = game_folders(app)
        lock = acquire_game_lock()
        output.mkdir(parents=True)
        command = [str(binary)]
        if args.lldb:
            command = ["xcrun", "lldb", "--batch", "-o", "breakpoint set -n abort",
                       "-o", "run", "-o", "thread backtrace all", "-o", "quit", str(binary)]
        environment = dict(os.environ, PS4_APP_DIR=str(app))
        # Probes never read or write the user's per-title settings file: each run gets its own
        # (absent unless the caller provides one) in the evidence directory.
        environment.setdefault("PS4_CONFIG_PATH", str(output / "config.toml"))
        # Probes keep the process name ps4_app (window owner) that the capture tools match on.
        environment.setdefault("PS4_KEEP_PROCESS_NAME", "1")
        # Likewise for save data: each run works on a copy of the shared test save (or of the
        # player's saves), never on the original.
        if not environment.get("PS4_SAVEDATA_DIR"):
            saves = output / "saves"
            source = test_saves if test_saves.is_dir() else PLAYER_SAVES
            if source.is_dir():
                shutil.copytree(source, saves, symlinks=True)
            environment["PS4_SAVEDATA_DIR"] = str(saves)
        if not environment.get("PS4_ADDCONT_DIR"):
            dlc = dlc_staging if dlc_staging.is_dir() else player_dlc
            if dlc.is_dir():
                environment["PS4_ADDCONT_DIR"] = str(dlc)
        if args.graphics_capture:
            capture = output / "graphics"
            capture.mkdir()
            environment["PS4_GRAPHICS_CAPTURE_DIR"] = str(capture)
        start = time.monotonic()
        timed_out = False
        with (output / "launch.log").open("x") as log:
            process = subprocess.Popen(command, cwd=binary.parent, env=environment,
                                       stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
            try:
                code = process.wait(timeout=args.timeout)
            except subprocess.TimeoutExpired:
                timed_out = True
                os.killpg(process.pid, signal.SIGTERM)
                try:
                    code = process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    os.killpg(process.pid, signal.SIGKILL)
                    code = process.wait()
        report = {"binary": str(binary), "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
                  "command": command, "app_dir": str(app), "cwd": str(binary.parent),
                  "config_path": environment["PS4_CONFIG_PATH"],
                  "savedata_dir": environment["PS4_SAVEDATA_DIR"],
                  "addcont_dir": environment.get("PS4_ADDCONT_DIR", ""),
                  "timeout_seconds": args.timeout, "timed_out": timed_out, "exit_code": code,
                  "elapsed_seconds": time.monotonic() - start,
                  "debugger_run": args.lldb,
                  "acceptance": "not inferred from process lifetime or exit code",
                  "project_revision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()}
        lock.close()
        (output / "launch.json").write_text(json.dumps(report, indent=2) + "\n")
        print(f"Launch exit={code}, timeout={timed_out}; evidence: {output}")
        return 2 if timed_out or code else 0
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print(f"Boot probe failed: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
