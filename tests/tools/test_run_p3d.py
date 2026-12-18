"""run_p3d.title_bundle: the title-named wrapper keeps the GPU files beside the executable.

Synthetic files only; nothing is run.
"""

from pathlib import Path
import plistlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import run_p3d


class TitleBundleTest(unittest.TestCase):
    def test_wrapper_links_vulkan_loader_and_icd(self):
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            for name in ("ps4_app", "libvulkan.1.dylib", "libvulkan_kosmickrisp.dylib",
                         "kosmickrisp_mesa_icd.json", "build-provenance.json", "gpu-backend.json",
                         "guest_image.bin", "main.c"):
                (build / name).write_bytes(name.encode())
            executable = run_p3d.title_bundle(build / "ps4_app", "Some: Title")
            macos = executable.parent
            self.assertEqual(macos, build / "Some- Title.app/Contents/MacOS")
            self.assertEqual(sorted(path.name for path in macos.iterdir()),
                             ["kosmickrisp_mesa_icd.json", "libvulkan.1.dylib",
                              "libvulkan_kosmickrisp.dylib", "ps4_app"])
            for path in macos.iterdir():
                self.assertEqual(path.read_bytes(), (build / path.name).read_bytes())
            with open(build / "Some- Title.app/Contents/Info.plist", "rb") as handle:
                info = plistlib.load(handle)
            self.assertEqual(info["CFBundleName"], "Some: Title")
            self.assertEqual(info["CFBundleExecutable"], "ps4_app")

    def test_wrapper_is_rebuilt(self):
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            (build / "ps4_app").write_bytes(b"one")
            (build / "libvulkan.1.dylib").write_bytes(b"loader")
            run_p3d.title_bundle(build / "ps4_app", "T")
            (build / "libvulkan.1.dylib").unlink()
            (build / "ps4_app").unlink()
            (build / "ps4_app").write_bytes(b"two")
            executable = run_p3d.title_bundle(build / "ps4_app", "T")
            self.assertEqual(executable.read_bytes(), b"two")
            self.assertFalse((executable.parent / "libvulkan.1.dylib").exists())


if __name__ == "__main__":
    unittest.main()
