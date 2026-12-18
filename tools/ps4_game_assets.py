"""Game-derived app identity (title, icon) read from an extracted PS4 game folder.

The values come from the game's own sce_sys files at build or run time. They are never copied
into tracked paths, test fixtures, patches, or commit messages.
"""

import struct
from pathlib import Path

FALLBACK_TITLE = "PS4Recomp"  # used when param.sfo is missing or has no TITLE


def psf_string(path: Path, key: str) -> str:
    """A string value from a PSF (param.sfo) file, or "" when absent or unreadable."""
    try:
        data = path.read_bytes()
    except OSError:
        return ""
    if data[:4] != b"\0PSF":
        return ""
    key_offset, data_offset, count = struct.unpack_from("<III", data, 8)
    for index in range(count):
        name_at, _fmt, length, _max_len, value_at = struct.unpack_from("<HHIII", data, 20 + 16 * index)
        name_end = data.index(b"\0", key_offset + name_at)
        if data[key_offset + name_at:name_end].decode(errors="replace") == key:
            return data[data_offset + value_at:data_offset + value_at + length].split(b"\0")[0].decode(errors="replace")
    return ""


def param_sfo(app_dir: Path) -> Path:
    return app_dir / "sce_sys/param.sfo"


def icon_file(app_dir: Path) -> Path:
    """The 512x512 PNG icon of the game (sce_sys/icon0.png); may not exist."""
    return app_dir / "sce_sys/icon0.png"


def game_title(app_dir: Path) -> str:
    """The TITLE from the game's param.sfo, or the neutral fallback when it is missing."""
    return psf_string(param_sfo(app_dir), "TITLE").strip() or FALLBACK_TITLE
