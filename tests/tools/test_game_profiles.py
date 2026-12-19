"""tools/game_profiles.py: one profile per supported title, each with its own pinned hooks file."""

import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import game_profiles


class GameProfilesTest(unittest.TestCase):
    def test_profiles_are_distinct_and_pinned(self):
        profiles = game_profiles.PROFILES
        for field in ("key", "title_id", "hooks"):
            values = [getattr(p, field) for p in profiles]
            self.assertEqual(len(values), len(set(values)), field)
        pins = set()
        for profile in profiles:
            with self.subTest(game=profile.key):
                data = json.loads(profile.hooks.read_text())
                self.assertRegex(data["executable_sha256"], r"^[0-9a-f]{64}$")
                self.assertIsInstance(data["hooks"], list)
                pins.add(data["executable_sha256"])
                self.assertIs(game_profiles.for_title(profile.title_id), profile)
                self.assertIs(game_profiles.for_key(profile.key), profile)
        self.assertEqual(len(pins), len(profiles))

    def test_p5d_starts_without_hooks(self):
        # Phase 1 of docs/dev/p5d-plan.md: P5D hooks need P5D evidence before they are added.
        p5d = game_profiles.for_title("CUSA12380")
        self.assertEqual(json.loads(p5d.hooks.read_text())["hooks"], [])
        self.assertTrue(json.loads(game_profiles.for_key("p3d").hooks.read_text())["hooks"])

    def test_unknown_titles_are_refused(self):
        for title in ("CUSA00001", "", None):
            with self.subTest(title=title), self.assertRaisesRegex(ValueError, "not supported"):
                game_profiles.for_title(title)
        with self.assertRaisesRegex(ValueError, "unknown game"):
            game_profiles.for_key("p4d")


if __name__ == "__main__":
    unittest.main()
