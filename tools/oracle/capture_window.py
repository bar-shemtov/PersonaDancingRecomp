#!/usr/bin/env python3
"""Dev-only oracle: periodically capture the window of a running process.

Captures PNG frames of the window owned by a process (found through
tools/oracle/window_id.swift, compiled to a helper binary) every --interval
seconds for --duration seconds. Each frame is named with its time relative to
process start and logged to index.tsv in the output directory.

Optionally launches the target itself (--launch), so t=0 is the launch moment.
Otherwise t=0 is the process start derived from `ps -o etime`.

Requires Screen Recording permission for the terminal app running this script.
If screencapture fails, the script stops and reports it; it does not retry
around the permission check.

Usage:
  capture_window.py --out DIR --owner shadps4 --duration 200 --interval 1.5 \
      [--launch -- ./shadps4 -i /path/eboot.bin] [--helper PATH] [--pid PID]
"""
import argparse
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
DEFAULT_HELPER = os.path.join(REPO, "local", "p3d", "oracle", "bin", "window_id")


def find_window(helper, owner, pid_filter=None):
    """Return (window_id, pid, title) for the largest on-screen window of owner (of pid_filter if set)."""
    out = subprocess.run([helper, owner], capture_output=True, text=True)
    if out.returncode != 0:
        return None
    best = None
    for line in out.stdout.splitlines():
        parts = line.split(" ", 2)
        if len(parts) < 3:
            continue
        wid, pid = int(parts[0]), int(parts[1])
        if pid_filter is not None and pid != pid_filter:
            continue
        size = parts[2].split(" ", 1)[0]
        w, h = (int(v) for v in size.split("x")) if "x" in size else (0, 0)
        if best is None or w * h > best[3]:
            title = line.split(" name=", 1)[-1]
            best = (wid, pid, title, w * h)
    return best[:3] if best else None


def process_start_epoch(pid):
    """Process start in epoch seconds, from ps elapsed time (1 s resolution)."""
    out = subprocess.run(["ps", "-o", "etime=", "-p", str(pid)],
                         capture_output=True, text=True).stdout.strip()
    days = 0
    if "-" in out:
        d, out = out.split("-", 1)
        days = int(d)
    parts = [int(p) for p in out.split(":")]
    secs = 0
    for p in parts:
        secs = secs * 60 + p
    return time.time() - (days * 86400 + secs)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", required=True)
    ap.add_argument("--owner", default="shadps4")
    ap.add_argument("--duration", type=float, default=200.0)
    ap.add_argument("--interval", type=float, default=1.5)
    ap.add_argument("--helper", default=DEFAULT_HELPER)
    ap.add_argument("--pid", type=int, help="only windows of this process (several instances may run)")
    ap.add_argument("--launch", nargs=argparse.REMAINDER, help="command to start; capture from its launch time")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    proc = None
    if args.launch:
        cmd = args.launch[1:] if args.launch and args.launch[0] == "--" else args.launch
        log = open(os.path.join(args.out, "launch-stdout-stderr.log"), "wb")
        t0 = time.time()
        proc = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, cwd=os.path.dirname(cmd[0]) or None)
        start_epoch = t0
        print(f"launched pid={proc.pid} at {t0:.3f}", flush=True)
    else:
        win = find_window(args.helper, args.owner, args.pid)
        if not win:
            print("no window found for owner", args.owner, file=sys.stderr)
            sys.exit(1)
        start_epoch = process_start_epoch(win[1])

    index_path = os.path.join(args.out, "index.tsv")
    with open(index_path, "w") as idx:
        idx.write("frame\tt_since_start_s\twindow_id\tpid\twindow_title\tbytes\tstatus\n")
        n = 0
        deadline = start_epoch + args.duration
        while time.time() < deadline:
            tick = time.time()
            t_rel = tick - start_epoch
            win = find_window(args.helper, args.owner, args.pid)
            if not win:
                idx.write(f"-\t{t_rel:.2f}\t-\t-\t-\t0\tno-window\n")
                idx.flush()
            else:
                wid, pid, title = win
                name = f"frame-{n:04d}-t{int(round(t_rel)):04d}s.png"
                path = os.path.join(args.out, name)
                r = subprocess.run(["screencapture", "-x", "-o", "-l", str(wid), path],
                                   capture_output=True, text=True)
                size = os.path.getsize(path) if os.path.exists(path) else 0
                status = "ok" if r.returncode == 0 and size > 0 else f"fail:{r.returncode}:{r.stderr.strip()}"
                idx.write(f"{name}\t{t_rel:.2f}\t{wid}\t{pid}\t{title}\t{size}\t{status}\n")
                idx.flush()
                if r.returncode != 0 or size == 0:
                    print(f"screencapture failed at t={t_rel:.2f}s: {status}", file=sys.stderr)
                    print("Check Screen Recording permission for the terminal app.", file=sys.stderr)
                    sys.exit(3)
                n += 1
            time.sleep(max(0.0, args.interval - (time.time() - tick)))
    print(f"captured {n} frames into {args.out}", flush=True)


if __name__ == "__main__":
    main()
