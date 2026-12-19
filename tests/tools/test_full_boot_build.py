"""full_boot_build.prepare_game: the prepared executable of an extracted game folder (--game).

Synthetic folders and executables only (the fixtures of test_ps4_intake); no game bytes.
"""

import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import full_boot_build as full
import game_profiles
import ps4_intake as intake
from test_ps4_intake import elf_fixture, self_fixture


def sfo(title_id: str) -> bytes:
    value = title_id.encode() + b"\0"
    image = bytearray(48 + len(value))
    struct.pack_into("<4sIIII", image, 0, b"\0PSF", 0x101, 36, 48, 1)
    struct.pack_into("<HHIII", image, 20, 0, 0x204, len(value), len(value), 0)
    image[36:45] = b"TITLE_ID\0"
    image[48:] = value
    return bytes(image)


class PrepareGameTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.game = self.root / "game"
        (self.game / "sce_sys").mkdir(parents=True)
        (self.game / "sce_sys/param.sfo").write_bytes(sfo("CUSA12636"))
        self.hooks = self.root / "hooks.json"

    def tearDown(self):
        self.temp.cleanup()

    def pin(self, image: bytes) -> None:
        self.hooks.write_text(json.dumps({"executable_sha256": hashlib.sha256(image).hexdigest(), "hooks": []}))

    def test_self_is_rebuilt_like_intake(self):
        (self.game / "eboot.bin").write_bytes(self_fixture())
        expected, _ = intake.plaintext_image(self_fixture())
        self.pin(expected)
        elf, record = full.prepare_game(self.game, self.root / "out", self.hooks)
        self.assertEqual(elf.read_bytes(), expected)
        self.assertEqual(record["elf_sha256"], hashlib.sha256(expected).hexdigest())
        self.assertTrue((self.root / "out/preparation.json").is_file())

    def test_encrypted_executable_is_refused(self):
        (self.game / "eboot.bin").write_bytes(self_fixture(flags=0x802))
        self.pin(b"")
        with self.assertRaisesRegex(ValueError, "encrypted"):
            full.prepare_game(self.game, self.root / "out", self.hooks)
        self.assertFalse((self.root / "out/eboot.elf").exists())

    def test_other_executable_version_is_refused(self):
        (self.game / "eboot.bin").write_bytes(elf_fixture())
        self.pin(b"another executable")
        with self.assertRaisesRegex(ValueError, "only Persona 3: Dancing in Moonlight 01.00"):
            full.prepare_game(self.game, self.root / "out", self.hooks)

    def test_other_title_is_refused(self):
        (self.game / "eboot.bin").write_bytes(elf_fixture())
        (self.game / "sce_sys/param.sfo").write_bytes(sfo("CUSA00001"))
        self.pin(elf_fixture())
        with self.assertRaisesRegex(ValueError, "CUSA00001"):
            full.prepare_game(self.game, self.root / "out", self.hooks)

    def test_title_selects_its_profile(self):
        # Without explicit hooks the folder's title picks the profile; each profile pins its own executable.
        (self.game / "eboot.bin").write_bytes(elf_fixture())
        for title, key in (("CUSA12636", "p3d"), ("CUSA12380", "p5d")):
            with self.subTest(title=title):
                (self.game / "sce_sys/param.sfo").write_bytes(sfo(title))
                profile = game_profiles.for_title(title)
                with self.assertRaisesRegex(ValueError, profile.hooks.name):
                    full.prepare_game(self.game, self.root / key)  # the fixture is not the pinned executable
                self.pin(elf_fixture())
                _, record = full.prepare_game(self.game, self.root / key, self.hooks)
                self.assertEqual((record["game"], record["title_id"], record["hooks"]), (key, title, str(self.hooks)))

    def test_folder_without_eboot_is_refused(self):
        self.pin(b"")
        with self.assertRaisesRegex(ValueError, "eboot.bin is missing"):
            full.prepare_game(self.game, self.root / "out", self.hooks)


if __name__ == "__main__":
    unittest.main()
