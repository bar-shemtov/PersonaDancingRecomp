#!/usr/bin/env python3
"""Compile and run the directory save-data shims against guest-addressed fixtures.

Three runs per optimization level: the save root from PS4_SAVEDATA_DIR; the root from config.toml
[saves] folder (relative, resolved against the config file's folder, PS4_SAVEDATA_DIR unset); and a
configured root that cannot be created, which must fail the mount with a warning and create nothing.
"""
from pathlib import Path
import os
import subprocess
import tempfile


def main():
    root = Path(__file__).resolve().parents[2]
    output = root / "local/p3d/boot/savedata-fixture"
    output.mkdir(parents=True, exist_ok=True)
    runtime = root / "local/ps4recomp-full/pkg/runtime"
    includes = ["-I", str(runtime / "core"), "-I", str(runtime / "kernel/vfs"),
                "-I", str(runtime / "modules/libSceSaveData")]
    sources = [runtime / "modules/libSceSaveData/ps4_savedata.c", runtime / "kernel/vfs/ps4_vfs.c",
               runtime / "core/ps4_sfo.c", runtime / "core/ps4_config.c", runtime / "core/ps4_input_map.c",
               root / "tests/runtime/savedata_fixture.c"]
    environment = {key: value for key, value in os.environ.items() if key != "PS4_SAVEDATA_DIR"}
    for optimization in ("-O0", "-O2"):
        binary = output / ("savedata_fixture" + optimization)
        subprocess.run(["clang", "-std=c11", optimization, "-g", "-Wall", "-Wno-unused-function",
                        "-fsanitize=address,undefined", "-pthread", *includes,
                        *map(str, sources), "-o", str(binary)], check=True)
        with tempfile.TemporaryDirectory(prefix="saves-", dir=output) as saves:
            result = subprocess.run([str(binary), saves], capture_output=True, text=True, timeout=30,
                                    env=dict(environment, HOME=saves, PS4_SAVEDATA_DIR=saves))
            assert result.returncode == 0 and "PASS" in result.stdout, (result.returncode, result.stderr)
            assert "runtime error:" not in result.stderr, result.stderr
            created = [path for path in Path(saves).rglob("recomp_param.bin") if "cross-save-backups" not in path.parts]
            assert len(created) == 3, created
            assert not list(Path(saves).rglob("escape")), "dirName traversal created a directory"
        print(f"PASS {optimization} savedata fixture (PS4_SAVEDATA_DIR)")

        with tempfile.TemporaryDirectory(prefix="config-saves-", dir=output) as tmp:
            home = Path(tmp) / "home"
            config = Path(tmp) / "settings" / "config.toml"
            config.parent.mkdir(parents=True)
            config.write_text('[saves]\nfolder = "roots/mine"\n')
            vfs = Path(tmp) / "vfs"
            vfs.mkdir()
            result = subprocess.run([str(binary), str(vfs), "config"], capture_output=True, text=True, timeout=30,
                                    env=dict(environment, HOME=str(home), PS4_CONFIG_PATH=str(config)))
            assert result.returncode == 0 and "PASS" in result.stdout, (result.returncode, result.stderr)
            assert "runtime error:" not in result.stderr, result.stderr
            expected_root = config.parent / "roots" / "mine"
            created = [path for path in Path(tmp).rglob("recomp_param.bin") if "cross-save-backups" not in path.parts]
            assert len(created) == 3, created
            assert all(expected_root in path.parents for path in created), (created, expected_root)
            assert not (home / "Library").exists(), "the default save root was used"
        print(f"PASS {optimization} savedata fixture (config [saves] folder)")

        with tempfile.TemporaryDirectory(prefix="blocked-saves-", dir=output) as tmp:
            blocker = Path(tmp) / "blocker"
            blocker.write_text("a file, not a folder")
            config = Path(tmp) / "config.toml"
            config.write_text('[saves]\nfolder = "blocker/saves"\n')
            vfs = Path(tmp) / "vfs"
            vfs.mkdir()
            result = subprocess.run([str(binary), str(vfs), "blocked"], capture_output=True, text=True, timeout=30,
                                    env=dict(environment, HOME=tmp, PS4_CONFIG_PATH=str(config)))
            assert result.returncode == 0 and "PASS blocked" in result.stdout, (result.returncode, result.stderr)
            assert "runtime error:" not in result.stderr, result.stderr
            assert "WARNING" in result.stderr and "[saves] folder" in result.stderr, result.stderr
            assert not list(Path(tmp).rglob("recomp_param.bin")), "a save was written despite the failed root"
            assert not (Path(tmp) / "Library").exists(), "a fallback save root was used"
        print(f"PASS {optimization} savedata fixture (unwritable configured root fails the mount)")


if __name__ == "__main__":
    main()
