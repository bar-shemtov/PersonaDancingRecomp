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

    def test_p5d_hooks_are_ports_of_p3d_hooks(self):
        # docs/dev/p5d-plan.md phase 4: P5D's hooks are counterparts of P3D's in the P5D executable
        # (tools/dev/port_hooks.py); the translator checks each address and instruction against it.
        def hooks(key):
            return json.loads(game_profiles.for_key(key).hooks.read_text())["hooks"]

        p5d = hooks("p5d")
        self.assertTrue(p5d)
        self.assertEqual(len(p5d), len({h["address"] for h in p5d}))
        self.assertLessEqual({h["function"] for h in p5d}, {h["function"] for h in hooks("p3d")})

    def test_unknown_titles_are_refused(self):
        for title in ("CUSA00001", "", None):
            with self.subTest(title=title), self.assertRaisesRegex(ValueError, "not supported"):
                game_profiles.for_title(title)
        with self.assertRaisesRegex(ValueError, "unknown game"):
            game_profiles.for_key("p4d")


if __name__ == "__main__":
    unittest.main()
