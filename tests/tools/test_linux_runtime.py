"""linux_runtime kit mode (decision 0012): the game links the AppImage kit's libraries, not the system's.

A synthetic checkout-shaped root with a kit/ and a translator-like build.ninja; nothing is compiled.
"""

import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import linux_runtime  # noqa: E402

GRAPH = """cflags = -O2
build main.c.o: cc main.c
build ps4_app: link main.c.o
  ldflags = -lcrypto -o ps4_app
"""


class KitConfigureTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name) / "root"
        kit = self.root / "kit"
        (kit / "lib").mkdir(parents=True)
        (kit / "kit.json").write_text(json.dumps({"source": "test"}))
        for name in ("libps4gpu.so", "libSDL3.so.0"):
            (kit / "lib" / name).write_bytes(b"")
        (kit / "codecs/libatrac9/C/src").mkdir(parents=True)
        (kit / "codecs/libatrac9/C/src/decoder.c").write_text("")
        (kit / "codecs/minimp3").mkdir(parents=True)
        (kit / "codecs/minimp3/minimp3.h").write_text("")
        (self.root / "runtime/linux").mkdir(parents=True)
        for name in ("linux_host.h", "linux_host.c", "pad.c", "dialogs.c", "audio.c", "settings_menu.c", "web.c"):
            (self.root / "runtime/linux" / name).write_text("")
        (self.root / "runtime/gpu/ps4gpu").mkdir(parents=True)
        self.out = Path(temporary.name) / "translated"
        (self.out / "runtime/linux").mkdir(parents=True)
        (self.out / "runtime/games/p3d").mkdir(parents=True)
        (self.out / "runtime/games/p3d/new_file.c").write_text("")

    def configure(self):
        with mock.patch.object(linux_runtime, "ROOT", self.root):
            linux_runtime.configure(self.out, GRAPH)
        return (self.out / "build.ninja").read_text()

    def test_links_the_kit(self):
        graph = self.configure()
        link = next(line for line in graph.splitlines() if "-o ps4_app" in line)
        self.assertIn("kit/static/libcrypto.a", link)
        self.assertNotIn("-lcrypto", link)
        for library in ("kit/static/libavcodec.a", "kit/static/libfreetype.a", "-l:libps4gpu.so", "-l:libSDL3.so.0",
                        "-rpath,'$$ORIGIN/lib'"):
            self.assertIn(library, link)
        self.assertNotIn("-lstdc++", graph)
        self.assertNotIn("/usr/include", graph)
        self.assertIn("-Ikit/include", graph)
        self.assertIn("build runtime/games/p3d/new_file.c.o: cc runtime/games/p3d/new_file.c", graph)
        self.assertIn(" runtime/games/p3d/new_file.c.o ", graph)
        self.assertIn("build libatrac9/C/src/decoder.c.o: cc libatrac9/C/src/decoder.c", graph)

    def test_shared_libraries_travel_with_the_game(self):
        self.configure()
        self.assertTrue((self.out / "lib/libps4gpu.so").is_file())
        self.assertTrue((self.out / "lib/libSDL3.so.0").is_file())
        self.assertEqual((self.out / "kit").resolve(), (self.root / "kit").resolve())

    def test_unexpected_link_line_is_rejected(self):
        with mock.patch.object(linux_runtime, "ROOT", self.root), self.assertRaises(ValueError):
            linux_runtime.configure(self.out, GRAPH.replace("-lcrypto ", ""))


if __name__ == "__main__":
    unittest.main()
