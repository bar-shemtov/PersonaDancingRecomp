"""The supported games, one profile per title (docs/dev/p5d-plan.md, phase 1).

A profile names the title ID read from the game folder's sce_sys/param.sfo and the hooks file. The hooks
file pins the one prepared executable (SHA-256) the profile supports and lists its instruction and
function hooks. Builds choose the profile from the folder and refuse other titles and executables;
nothing about one game is assumed for another.
"""

from __future__ import annotations

from dataclasses import dataclass
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


@dataclass(frozen=True)
class GameProfile:
    key: str          # short name used in paths and logs: "p3d", "p5d"
    title_id: str     # TITLE_ID in param.sfo
    name: str         # display name
    hooks: Path       # hooks file: executable_sha256 + hooks (runtime/boot/README of the overlay)

    def executable_sha256(self) -> str:
        text = json.loads(self.hooks.read_text())
        return text.get("executable_sha256") or text["from_executable_sha256"]


PROFILES = (
    GameProfile("p3d", "CUSA12636", "Persona 3: Dancing in Moonlight",
                ROOT / "runtime/boot/p3d-cusa12636-hooks.json"),
    # Phase 1 of the P5D plan: the prepared 01.00 executable without hooks. Every P5D hook needs
    # its own evidence before it is added here.
    GameProfile("p5d", "CUSA12380", "Persona 5: Dancing in Starlight",
                ROOT / "runtime/boot/p5d-cusa12380-hooks.json"),
)

# Not a game this project builds by itself: P3D plays its songs and copies its screen wipes. The one supported
# executable is named by the graft profile.
PERSONA4 = GameProfile("p4d", "CUSA12112", "Persona 4: Dancing All Night", ROOT / "runtime/boot/graft-p4d-into-p3d.json")


def graft(source: GameProfile, target: GameProfile) -> Path:
    """Which functions of source's executable a build of target can copy (tools/dev/graft_profile.py)."""
    return ROOT / f"runtime/boot/graft-{source.key}-into-{target.key}.json"


def for_title(title_id: str | None) -> GameProfile:
    for profile in PROFILES:
        if profile.title_id == title_id:
            return profile
    supported = ", ".join(f"{p.title_id} ({p.name})" for p in PROFILES)
    raise ValueError(f"title {title_id!r} is not supported; supported titles: {supported}")


def for_key(key: str) -> GameProfile:
    for profile in PROFILES:
        if profile.key == key:
            return profile
    raise ValueError(f"unknown game {key!r}; known: {', '.join(p.key for p in PROFILES)}")
