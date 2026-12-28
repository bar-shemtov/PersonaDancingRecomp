"""tools/game_profiles.py: one profile per supported title, each with its own pinned hooks file."""

import json
from pathlib import Path
import re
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

    def test_every_hook_in_persona4_is_copied(self):
        # A hook that a graft does not name is left out without a word: its modifier would do nothing in a song.
        wanted = {hook["function"] for hook in json.loads(game_profiles.PERSONA4.hooks.read_text())["hooks"]}
        for target in game_profiles.PROFILES:
            path = game_profiles.graft(game_profiles.PERSONA4, target)
            with self.subTest(graft=path.name):
                self.assertEqual(wanted, set(json.loads(path.read_text())["hooks"]))

    def test_persona4s_addresses_are_known_in_persona5(self):
        # One that is missing stops Persona 5 when a song of Persona 4 gets there.
        patch = (Path(__file__).resolve().parents[2] / "runtime/boot/p3d-boot.patch").read_text()

        def added(name):
            body = patch.split(f"+++ b/pkg/runtime/games/p3d/{name}\n", 1)[1].split("\n--- ", 1)[0]
            return "\n".join(line[1:] for line in body.splitlines() if line.startswith("+"))

        parts = ("", "_disc", "_files", "_menus", "_outfits", "_save", "_song")
        code = "\n".join([added("p3d_persona4_parts.h"), *(added(f"p3d_persona4{part}.c") for part in parts)])
        known = set(re.findall(r"\{(0x[0-9a-f]+), 0x[0-9a-f]+\}", added("p3d_persona4_places.h")))
        constants = dict(re.findall(r"\b([A-Z][A-Z0-9_]+)(?: =)? (0x[0-9a-f]+)", code))
        used = {constants.get(at, at) for at in re.findall(r"\bAT\(([A-Z][A-Z0-9_]+|0x[0-9a-f]+)\)", code)}
        self.assertGreater(len(used), 40)
        self.assertEqual(set(), used - known)

    def test_unknown_titles_are_refused(self):
        for title in ("CUSA00001", "", None):
            with self.subTest(title=title), self.assertRaisesRegex(ValueError, "not supported"):
                game_profiles.for_title(title)
        with self.assertRaisesRegex(ValueError, "unknown game"):
            game_profiles.for_key("p4d")

    def test_the_launcher_has_no_title_ids_in_its_programs(self):
        # The nightly's bundle-scan refuses an app with one outside its profiles, long after the merge. Swift keeps a
        # literal of up to 15 bytes inside its instructions, so one that is only the ID does not reach the program's strings.
        root = Path(__file__).resolve().parents[2]
        title_id = r"CUSA\d{5}"
        builder = root / "tools/recomp_builder/cmd/recomp-builder"
        sources = [path for path in builder.glob("*.go") if not path.name.endswith("_test.go")]
        launcher = list((root / "apps/macos-launcher").glob("*.swift"))
        self.assertTrue(sources and launcher)
        for path in sources + launcher:
            text = path.read_text()
            if path in launcher:
                text = re.sub(f'"{title_id}"', "", text)
            with self.subTest(file=path.name):
                self.assertIsNone(re.search(title_id, text))


if __name__ == "__main__":
    unittest.main()
