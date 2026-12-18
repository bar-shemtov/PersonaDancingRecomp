#!/usr/bin/env python3
"""Sign, install and run a built P3DRecomp.app on a paired iOS device, then fetch its log.

One bounded device run of an app built by tools/ios_build.py (docs/decisions/0005-ios-port.md):

  sign      a scratch copy of the app under local/ios-signing/signed/: the provisioning profile is
            embedded, nested Mach-O files (Frameworks/) are signed first, then the app with the
            entitlements (taken from the profile unless a file is given); codesign verifies it
  install   `xcrun devicectl device install app` (same bundle id: the app's data container stays)
  image     optional: copies guest_image.bin into the app's Documents when its SHA-256 differs
            from the one this tool copied last (recorded in local/ios-signing/device-state.json)
  launch    `xcrun devicectl device process launch --terminate-existing`; the device must be unlocked
  cycle     optional (--background AT+FOR, repeatable): AT seconds after the launch another app
            (--background-app, default the Settings app) is launched, which sends the game to the
            background; FOR seconds later the game is launched again without terminating it, which
            brings the same process back. The tool reports whether the process id is unchanged
  log       after --seconds the app is stopped (unless --keep-running) and
            Documents/logs/ps4-recomp.log is copied to local/ios-signing/device-logs/<name>.log;
            --pull copies further files or folders of the data container next to it

Identity, profile and device are never stored in this file. They come from the command line or from
an ignored JSON file (default local/ios-signing/device.json) with the keys
  device, identity, profile, bundle_id and optionally entitlements.
The tool refuses an app whose bundle id differs from the configured one, never uninstalls anything
and never removes files from the device.

Exit status: 0 the run completed and the log was fetched (the log decides whether the game worked);
2 usage or local signing problem; 3 the device refused the launch (for example because it is locked);
4 another devicectl step failed.
"""
from pathlib import Path
import argparse
import fcntl
import hashlib
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
SIGNING = ROOT / "local/ios-signing"
# One device run at a time from this machine: several sessions share the device, and an install
# replaces the app another run is still measuring. Held from before the install until the log
# has been fetched; waits when another run holds it.
DEVICE_LOCK = ROOT / "local/.ios-device.lock"
LOG_ON_DEVICE = "Documents/logs/ps4-recomp.log"
IMAGE_ON_DEVICE = "Documents/guest_image.bin"


def fail(code, message):
    print(f"ios_device_run: {message}", file=sys.stderr)
    raise SystemExit(code)


def run(command, **kwargs):
    return subprocess.run([str(part) for part in command], capture_output=True, text=True, **kwargs)


def checked(code, command, what):
    result = run(command)
    if result.returncode:
        fail(code, f"{what} failed (exit {result.returncode}):\n{result.stdout[-2000:]}{result.stderr[-2000:]}")
    return result


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def acquire_device_lock():
    DEVICE_LOCK.parent.mkdir(parents=True, exist_ok=True)
    handle = open(DEVICE_LOCK, "a+")
    try:
        fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        handle.seek(0)
        print(f"waiting for the device lock {DEVICE_LOCK.relative_to(ROOT)} (held by: {handle.read().strip() or 'unknown'})",
              flush=True)
        fcntl.flock(handle, fcntl.LOCK_EX)
    handle.seek(0)
    handle.truncate()
    handle.write(f"pid {os.getpid()}, {' '.join(sys.argv[1:])[:200]}\n")
    handle.flush()
    return handle


def is_mach_o(path):
    with open(path, "rb") as stream:
        return stream.read(4) in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf")


def profile_plist(profile):
    result = run(["security", "cms", "-D", "-i", profile])
    if result.returncode:
        fail(2, f"cannot decode provisioning profile {profile}: {result.stderr.strip()}")
    return plistlib.loads(result.stdout.encode())


def sign(args, config, name):
    source = Path(args.app).resolve()
    info_path = source / "Info.plist"
    if not info_path.is_file():
        fail(2, f"{source} is not an app bundle (no Info.plist)")
    info = plistlib.loads(info_path.read_bytes())
    bundle_id = info.get("CFBundleIdentifier")
    if bundle_id != config["bundle_id"]:
        fail(2, f"the app's bundle id {bundle_id!r} is not the configured {config['bundle_id']!r}; refusing "
                "(a different id would use another slot of the free-profile app limit)")
    executable = source / info["CFBundleExecutable"]
    profile = Path(config["profile"]).expanduser()
    if not profile.is_file():
        fail(2, f"provisioning profile not found: {profile}")
    granted = profile_plist(profile)
    entitlements = granted.get("Entitlements", {})
    application = entitlements.get("application-identifier", "")
    if application.split(".", 1)[-1] not in (bundle_id, "*"):
        fail(2, f"the profile is for {application!r}, not for {bundle_id!r}")
    expires = granted.get("ExpirationDate")
    print(f"profile: {granted.get('Name')!r}, expires {expires}, "
          f"increased-memory-limit={entitlements.get('com.apple.developer.kernel.increased-memory-limit', False)}")
    signed_root = SIGNING / "signed"
    signed_root.mkdir(parents=True, exist_ok=True)
    target = signed_root / f"{name}.app"
    if target.exists():
        shutil.rmtree(target)
    shutil.copytree(source, target, symlinks=True)
    signature = target / "_CodeSignature"
    if signature.exists():
        shutil.rmtree(signature)
    shutil.copyfile(profile, target / "embedded.mobileprovision")
    if config.get("entitlements"):
        entitlements_path = Path(config["entitlements"]).expanduser()
        if not entitlements_path.is_absolute():
            entitlements_path = ROOT / entitlements_path
    else:
        entitlements_path = signed_root / f"{name}.entitlements.plist"
        entitlements_path.write_bytes(plistlib.dumps(entitlements))
    main_binary = target / executable.name
    nested = sorted(path for path in target.rglob("*")
                    if path.is_file() and not path.is_symlink() and path != main_binary and is_mach_o(path))
    for path in nested:  # nested code first: the app's seal covers it
        checked(2, ["codesign", "-f", "-s", config["identity"], "--timestamp=none", path], f"codesign {path.name}")
    checked(2, ["codesign", "-f", "-s", config["identity"], "--timestamp=none",
                "--entitlements", entitlements_path, target], "codesign app")
    checked(2, ["codesign", "--verify", "--deep", "--strict", target], "codesign --verify")
    print(f"signed: {target.relative_to(ROOT)} ({len(nested)} nested Mach-O), executable sha256 "
          f"{sha256(executable)[:16]} (unsigned source)")
    return target, bundle_id


def container(bundle_id):
    return ["--domain-type", "appDataContainer", "--domain-identifier", bundle_id]


def copy_image(args, config, bundle_id):
    image = Path(args.guest_image).resolve()
    if not image.is_file():
        fail(2, f"guest image not found: {image}")
    digest = sha256(image)
    state_path = SIGNING / "device-state.json"
    state = json.loads(state_path.read_text()) if state_path.is_file() else {}
    key = f"{config['device']}/{bundle_id}/guest_image_sha256"
    if state.get(key) == digest and not args.force_image:
        print(f"guest image: unchanged since the last copy ({digest[:16]}), not copied")
        return
    result = run(["xcrun", "devicectl", "device", "copy", "to", "--device", config["device"],
                  *container(bundle_id), "--source", image, "--destination", IMAGE_ON_DEVICE])
    if result.returncode:
        fail(4, f"copying the guest image failed:\n{result.stdout[-1500:]}{result.stderr[-1500:]}")
    state[key] = digest
    state_path.write_text(json.dumps(state, indent=2, sort_keys=True) + "\n")
    print(f"guest image: copied {image.stat().st_size} bytes, sha256 {digest[:16]}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--app", required=True, help="built P3DRecomp.app (generated/ios/<build>/P3DRecomp.app)")
    parser.add_argument("--name", required=True, help="run name: device-logs/<name>.log and signed/<name>.app")
    parser.add_argument("--config", default=str(SIGNING / "device.json"), help="ignored JSON file with the local values")
    parser.add_argument("--device", help="devicectl device identifier (overrides the config file)")
    parser.add_argument("--identity", help="codesign identity (overrides the config file)")
    parser.add_argument("--profile", help="provisioning profile path (overrides the config file)")
    parser.add_argument("--entitlements", help="entitlements plist (default: the profile's entitlements)")
    parser.add_argument("--bundle-id", help="expected bundle id (overrides the config file)")
    parser.add_argument("--guest-image", help="guest_image.bin of the build; copied when it changed")
    parser.add_argument("--force-image", action="store_true", help="copy the guest image even when its hash is unchanged")
    parser.add_argument("--seconds", type=float, default=30, help="run time before the log is fetched (default 30)")
    parser.add_argument("--env", action="append", default=[], metavar="KEY=VALUE", help="environment for the app (repeatable)")
    parser.add_argument("--pull", action="append", default=[], metavar="PATH",
                        help="also copy this file or folder of the app's data container (for example "
                             "Documents/dumps) to device-logs/<name>/ (repeatable)")
    parser.add_argument("--background", action="append", default=[], metavar="AT+FOR",
                        help="life-cycle check: AT seconds after the launch send the game to the background by "
                             "launching --background-app, bring it back FOR seconds later (repeatable, in order)")
    parser.add_argument("--background-app", default="com.apple.Preferences",
                        help="bundle id of the app launched to push the game to the background")
    parser.add_argument("--keep-running", action="store_true", help="do not stop the app after fetching the log")
    parser.add_argument("--no-install", action="store_true", help="only sign")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9._-]+", args.name):
        fail(2, "--name may contain only letters, digits, '.', '_' and '-'")
    config_path = Path(args.config)
    config = json.loads(config_path.read_text()) if config_path.is_file() else {}
    for key in ("device", "identity", "profile", "entitlements", "bundle_id"):
        value = getattr(args, key)
        if value:
            config[key] = value
    missing = [key for key in ("device", "identity", "profile", "bundle_id") if not config.get(key)]
    if missing:
        fail(2, f"missing {', '.join(missing)}: pass them as options or put them in {config_path}")
    environment = {}
    for item in args.env:
        if "=" not in item:
            fail(2, f"--env needs KEY=VALUE, got {item!r}")
        key, value = item.split("=", 1)
        environment[key] = value

    cycles = []
    for item in args.background:
        match = re.fullmatch(r"(\d+(?:\.\d+)?)\+(\d+(?:\.\d+)?)", item)
        if not match:
            fail(2, f"--background needs AT+FOR in seconds, got {item!r}")
        cycles.append((float(match.group(1)), float(match.group(2))))
    if any(later[0] < earlier[0] + earlier[1] for earlier, later in zip(cycles, cycles[1:])) or \
            (cycles and cycles[-1][0] + cycles[-1][1] > args.seconds):
        fail(2, "--background cycles must be in order, not overlap, and end within --seconds")

    app, bundle_id = sign(args, config, args.name)
    if args.no_install:
        return 0
    lock = acquire_device_lock()  # released when the process exits
    device = ["--device", config["device"]]
    result = run(["xcrun", "devicectl", "device", "install", "app", *device, app])
    if result.returncode:
        fail(4, f"install failed:\n{result.stdout[-2000:]}{result.stderr[-2000:]}")
    print("installed")
    if args.guest_image:
        copy_image(args, config, bundle_id)

    logs = SIGNING / "device-logs"
    logs.mkdir(parents=True, exist_ok=True)
    launch_json = logs / f"{args.name}.launch.json"
    command = ["xcrun", "devicectl", "device", "process", "launch", *device, "--terminate-existing",
               "--json-output", launch_json]
    if environment:
        command += ["--environment-variables", json.dumps(environment)]
    result = run(command + [bundle_id])
    if result.returncode:
        text = result.stdout + result.stderr
        locked = re.search(r"locked|unlock", text, re.IGNORECASE)
        fail(3, ("launch refused, the device looks locked: unlock it and run again" if locked else "launch failed")
             + f"\n{text[-2000:]}")
    pid = None
    try:
        pid = json.loads(launch_json.read_text())["result"]["process"]["processIdentifier"]
    except (OSError, KeyError, ValueError):
        pass
    print(f"launched (pid {pid}); waiting {args.seconds:g} s")
    started = time.monotonic()

    def sleep_until(offset):
        remaining = started + offset - time.monotonic()
        if remaining > 0:
            time.sleep(remaining)

    for at, length in cycles:
        sleep_until(at)
        result = run(["xcrun", "devicectl", "device", "process", "launch", *device, args.background_app])
        if result.returncode:
            print(f"background cycle at {at:g} s: launching {args.background_app} failed, the game stays in front:\n"
                  f"{(result.stdout + result.stderr)[-600:]}")
            continue
        print(f"background cycle at {at:g} s: {args.background_app} launched, the game is in the background", flush=True)
        sleep_until(at + length)
        again_json = logs / f"{args.name}.relaunch.json"
        again_json.unlink(missing_ok=True)
        result = run(["xcrun", "devicectl", "device", "process", "launch", *device, "--json-output", again_json,
                      bundle_id])
        again = None
        try:
            again = json.loads(again_json.read_text())["result"]["process"]["processIdentifier"]
        except (OSError, KeyError, ValueError):
            pass
        if result.returncode:
            print(f"background cycle: bringing the game back failed:\n{(result.stdout + result.stderr)[-600:]}")
        else:
            verdict = "same process" if again == pid else "DIFFERENT PROCESS: the game did not survive the background"
            print(f"background cycle: game in front again after {length:g} s, pid {again} ({verdict})", flush=True)
            if again is not None:
                pid = again  # the process to check and stop below
    sleep_until(args.seconds)

    alive = None
    if pid is not None:
        listing = logs / f"{args.name}.processes.json"
        result = run(["xcrun", "devicectl", "device", "info", "processes", *device, "--json-output", listing])
        if not result.returncode:
            try:
                running = json.loads(listing.read_text())["result"]["runningProcesses"]
                alive = any(process.get("processIdentifier") == pid for process in running)
            except (OSError, KeyError, ValueError):
                pass
            listing.unlink(missing_ok=True)
    print(f"process after {args.seconds:g} s: " + {True: "still running", False: "exited", None: "unknown"}[alive])
    if alive and not args.keep_running:
        result = run(["xcrun", "devicectl", "device", "process", "signal", *device, "--pid", pid, "--signal", "SIGKILL"])
        print("stopped the app" if not result.returncode else f"could not stop the app: {result.stderr.strip()[-300:]}")

    destination = logs / f"{args.name}.log"
    destination.unlink(missing_ok=True)
    result = run(["xcrun", "devicectl", "device", "copy", "from", *device, *container(bundle_id),
                  "--source", LOG_ON_DEVICE, "--destination", destination])
    if result.returncode or not destination.is_file():
        fail(4, f"fetching {LOG_ON_DEVICE} failed:\n{result.stdout[-1500:]}{result.stderr[-1500:]}")
    for item in args.pull:
        if item.startswith("/") or ".." in Path(item).parts:
            fail(2, f"--pull takes a path inside the app's data container, got {item!r}")
        local = logs / args.name / Path(item).name
        local.parent.mkdir(parents=True, exist_ok=True)
        pulled = run(["xcrun", "devicectl", "device", "copy", "from", *device, *container(bundle_id),
                      "--source", item, "--destination", local])
        print(f"pulled {item} -> {local.relative_to(ROOT)}" if not pulled.returncode
              else f"could not pull {item}: {(pulled.stdout + pulled.stderr).strip()[-300:]}")
    lines = destination.read_text(errors="replace").splitlines()
    fatal = [line for line in lines if "FATAL" in line]
    print(f"log: {destination.relative_to(ROOT)} ({len(lines)} lines, {len(fatal)} FATAL)")
    for line in fatal[:5]:
        print("  " + line[:300])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
