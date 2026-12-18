#!/usr/bin/env python3
"""Synthetic AppContent addcont fixture. Builds add-on folders with generated
param.sfo files (no game data) and drives the shims in
runtime/modules/libSceAppContent against them in three modes:

- env:    PS4_ADDCONT_DIR set (it wins over config.toml [dlc] folder, which names
          a missing folder); env folder wins duplicate labels; negative entries
          (non-ac, malformed, bad label, stray file) are rejected with one WARNING each;
          mount fails closed when a param.sfo disappears.
- config: no environment; config.toml [dlc] folder = "../env" (relative to the config
          file) gives the same entries as env mode.
- noenv:  no environment and no [dlc] setting: the default folder (addcont next to
          config.toml) is created; only the default app/addcont and ../addcont/<title>
          folders contribute entries.
- badenv: PS4_ADDCONT_DIR names a missing folder; reported, no entries added.

PS4_CONFIG_PATH always points into the scratch directory, so the player's config is never read.
"""
from pathlib import Path
import os
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / "local/ps4recomp-full/pkg/runtime"
FIXTURE = ROOT / "tests/runtime/appcontent_fixture.c"
OUTPUT = ROOT / "local/p3d/boot/appcontent-fixture"
PREFIX = "UP2611-CUSA12636_00-"  # 20 characters before the entitlement label


def psf(values):
    """Minimal PSF writer: the header, index, and key/data tables the runtime parser reads."""
    keys = sorted(values)
    key_table, data_table, index = bytearray(), bytearray(), []
    for key in keys:
        key_offset = len(key_table)
        key_table += key.encode() + b"\0"
        value = values[key]
        if isinstance(value, int):
            fmt, raw, max_len = 0x0404, struct.pack("<I", value), 4
        else:
            raw = value.encode() + b"\0"
            fmt, max_len = 0x0204, len(raw)
        index.append(struct.pack("<HHIII", key_offset, fmt, len(raw), max_len, len(data_table)))
        data_table += raw.ljust(max_len, b"\0")
    key_table_offset = 20 + 16 * len(keys)
    data_table_offset = key_table_offset + len(key_table)
    header = b"\0PSF" + struct.pack("<IIII", 0x101, key_table_offset, data_table_offset, len(keys))
    return header + b"".join(index) + bytes(key_table) + bytes(data_table)


def addon(path, label, category="ac", nested=True, content_id=None):
    folder = path / "sce_sys" if nested else path
    folder.mkdir(parents=True, exist_ok=True)
    values = {"CATEGORY": category, "CONTENT_ID": content_id or PREFIX + label,
              "TITLE_ID": "CUSA12636", "APP_VER": "01.00", "ATTRIBUTE": 0}
    (folder / "param.sfo").write_bytes(psf(values))


def build_layout(work: Path):
    app = work / "app"
    addon(app, "APPBASE000000000", category="gd", nested=True)  # base app identity
    addon(app / "addcont" / "DEFDLCTEST000003", "DEFDLCTEST000003")
    addon(app / "addcont" / "dupdefault", "DUPDLCTEST000002")  # duplicate label, default root
    addon(work / "addcont" / "CUSA12636" / "TTLDLCTEST000010", "TTLDLCTEST000010")
    env = work / "env"
    addon(env / "ENVDLCTEST000001", "ENVDLCTEST000001")
    addon(env / "DUPDLCTEST000002", "DUPDLCTEST000002")
    addon(env / "toplevel", "ENVDLCTEST000004", nested=False)  # param.sfo at the folder top level
    addon(env / "nonac", "NONACDLCTEST0005", category="gd")
    (env / "malformed" / "sce_sys").mkdir(parents=True)
    (env / "malformed" / "sce_sys" / "param.sfo").write_bytes(b"not a PSF file")
    addon(env / "badlabel", "BADDLC TEST00007")
    (env / "stray.txt").write_text("not a folder\n")
    return env


def run(binary: Path, work: Path, mode: str, env_extra: dict, output: Path):
    env = {k: v for k, v in os.environ.items() if k not in ("PS4_ADDCONT_DIR", "PS4_CONFIG_PATH")}
    env["PS4_CONFIG_PATH"] = str(work / "cfg" / "config.toml")
    env.update(env_extra)
    return subprocess.run([str(binary), str(work), mode], capture_output=True, encoding="utf-8",
                          errors="replace", timeout=60, env=env)


def main():
    OUTPUT.mkdir(parents=True, exist_ok=True)
    includes = ["-I", str(RUNTIME / "core"), "-I", str(RUNTIME / "kernel/vfs"),
                "-I", str(RUNTIME / "modules/libSceAppContent")]
    sources = [RUNTIME / "modules/libSceAppContent/ps4_app_content.c", RUNTIME / "kernel/vfs/ps4_vfs.c",
               RUNTIME / "core/ps4_sfo.c", RUNTIME / "core/ps4_addcont.c", RUNTIME / "core/ps4_config.c",
               RUNTIME / "core/ps4_input_map.c", FIXTURE]
    for optimization in ("-O0", "-O2"):
        binary = OUTPUT / ("appcontent_fixture" + optimization)
        subprocess.run(["clang", "-std=c11", optimization, "-g", "-Wall", "-Wno-unused-function",
                        "-fsanitize=address,undefined", "-pthread", *includes,
                        *map(str, sources), "-o", str(binary)], check=True)
        for mode in ("env", "config", "noenv", "badenv"):
            with tempfile.TemporaryDirectory(prefix="addcont-") as scratch:
                work = Path(scratch)
                build_layout(work)
                cfg = work / "cfg"
                cfg.mkdir()
                config_file = cfg / "config.toml"
                if mode == "env":
                    # The environment wins over the file: the file's folder does not exist.
                    config_file.write_text('[dlc]\nfolder = "../nothere"\n')
                elif mode == "config":
                    config_file.write_text('[dlc]\nfolder = "../env"\n')
                extra = {"env": {"PS4_ADDCONT_DIR": str(work / "env")},
                         "config": {},
                         "noenv": {},
                         "badenv": {"PS4_ADDCONT_DIR": str(work / "missing-addcont")}}[mode]
                result = run(binary, work, mode, extra, OUTPUT)
                default_dlc = cfg / "addcont"
                default_created = default_dlc.is_dir()
            out = result.stdout
            assert result.returncode == 0, (mode, result.returncode, out[-2000:], result.stderr[-2000:])
            assert f"PASS appcontent fixture {mode}" in out, (mode, out[-2000:])
            assert "runtime error:" not in result.stderr, result.stderr
            assert "AddressSanitizer" not in result.stderr, result.stderr
            if mode in ("env", "config"):
                assert "skip" in out and "already present" in out, "duplicate label not reported"
                assert "malformed entitlement label" in out, "bad label not reported"
                assert out.count("WARNING: DLC skipped") >= 4, "invalid entries not each reported"
                assert "not a folder" in out, "stray file not reported"
                assert "CATEGORY is 'gd'" in out, "non-add-on not reported"
            if mode == "env":
                assert "DLC folder:" in out and "(PS4_ADDCONT_DIR)" in out, out
                assert "nothere" not in out, "config.toml folder used although PS4_ADDCONT_DIR is set"
            if mode == "config":
                assert "(config.toml [dlc] folder)" in out, out
            if mode == "noenv":
                assert "created, drop add-on folders" in out, out
                assert default_created, "default DLC folder not created next to config.toml"
            if mode == "badenv":
                assert "PS4_ADDCONT_DIR not readable" in out, out
            print(f"PASS {optimization} appcontent fixture {mode}")


if __name__ == "__main__":
    main()
