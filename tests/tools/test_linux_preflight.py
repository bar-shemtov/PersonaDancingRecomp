"""linux_preflight: each stage's failures stay in that stage.

Host facts, tool lookup and commands are faked, so the tests run on any host. One extra
test compiles the real fixture probe and runs only on Linux x86-64 with a C compiler.
"""

from contextlib import redirect_stderr, redirect_stdout
import io
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import linux_preflight as preflight

X86_CPUINFO = "processor\t: 0\nvendor_id\t: AuthenticAMD\n"
ARM_CPUINFO = "processor\t: 0\nCPU implementer\t: 0x41\n"
TOOLS = ("cc", "gcc", "go", "ninja", "clang", "clang++", "glslangValidator", "pkg-config")


class PreflightTest(unittest.TestCase):
    def setUp(self):
        self.facts = ("Linux", "x86_64", 4096, X86_CPUINFO)
        self.tools = set(TOOLS)
        self.go = "go version go1.27.1 linux/amd64"
        self.failing = {}  # text found in a command line or probe source -> diagnostic
        self.socket = True
        self.vulkan = "libvulkan.so.1"  # what ctypes.util.find_library reports (kit mode)
        self.commands = []
        self.environment = {"XDG_RUNTIME_DIR": "/run/user/1000"}

    def fake_run(self, command, source=None, env=None):
        self.commands.append((command, source, env))
        text = " ".join(command) + "\n" + (source or "")
        for needle, diagnostic in self.failing.items():
            if needle in text:
                return False, diagnostic
        if command[1:] == ["version"]:
            return True, self.go
        if "--cflags" in command:
            return True, "-l" + command[-1]
        return True, "1.0"

    def run_stage(self, stage):
        output = io.StringIO()
        with mock.patch.object(preflight, "host_facts", lambda: self.facts), \
                mock.patch.object(preflight, "run", self.fake_run), \
                mock.patch.object(preflight.shutil, "which",
                                  lambda name: f"/bin/{name}" if name in self.tools else None), \
                mock.patch.object(preflight.Path, "is_socket", lambda path: self.socket), \
                mock.patch.object(preflight.ctypes.util, "find_library", lambda name: self.vulkan), \
                mock.patch.dict(preflight.os.environ, self.environment, clear=True), \
                redirect_stdout(output):
            code = preflight.main(["--stage", stage])
        return code, output.getvalue()

    def assert_only_fails(self, *failing):
        for stage in preflight.STAGES:
            code, output = self.run_stage(stage)
            self.assertEqual(code, int(stage in failing), f"{stage}:\n{output}")

    def test_everything_present(self):
        self.assert_only_fails()
        code, output = self.run_stage("fixtures")
        self.assertIn("[fixtures] (requested)", output)
        self.assertNotIn("MISSING", output)

    def test_default_stage_is_fixtures(self):
        self.tools = {"cc"}
        with mock.patch.object(preflight, "collect", return_value=[("translator", False, "Go", "not found")]), \
                redirect_stdout(io.StringIO()) as output:
            self.assertEqual(preflight.main([]), 0)
        self.assertIn("fixtures stage: prerequisites found", output.getvalue())

    def test_unknown_stage_is_a_usage_error(self):
        with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as raised:
            preflight.main(["--stage", "game"])
        self.assertEqual(raised.exception.code, 2)

    def test_other_hosts_fail_every_stage_without_probing(self):
        for facts in (("Darwin", "arm64", 16384, ""), ("Linux", "aarch64", 4096, ARM_CPUINFO),
                      ("Linux", "x86_64", 4096, ARM_CPUINFO), ("Linux", "x86_64", 4096, "")):
            with self.subTest(facts=facts):
                self.facts, self.commands = facts, []
                self.assert_only_fails(*preflight.STAGES)
                self.assertEqual(self.commands, [])
                self.assertIn("native Linux x86-64", self.run_stage("audio")[1])

    def test_page_size_concerns_cpu_stages(self):
        self.facts = ("Linux", "x86_64", 65536, X86_CPUINFO)
        self.assert_only_fails("fixtures", "aot", "translator")
        self.assertIn("must divide 16384", self.run_stage("fixtures")[1])

    def test_no_c_compiler(self):
        self.tools -= {"cc", "gcc", "clang"}
        self.assert_only_fails(*preflight.STAGES)
        self.assertIn("cc, gcc and clang not found", self.run_stage("fixtures")[1])

    def test_gcc_serves_the_linux_cpu_target(self):
        self.tools -= {"clang", "clang++"}
        self.assert_only_fails()

    def make_kit(self, translator=True):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        kit = Path(temporary.name) / "kit"
        (kit / "translator").mkdir(parents=True)
        (kit / "kit.json").write_text("{}")
        if translator:
            (kit / "translator/ps4-recomp").write_text("")
            (kit / "translator/ps4-recomp").chmod(0o755)
        return kit

    def test_kit_replaces_go_ninja_and_openssl(self):
        # The AppImage (decision 0012): only the C compiler comes from the system.
        kit = self.make_kit()
        self.tools -= {"go", "ninja"}
        with mock.patch.object(preflight, "KIT", kit):
            self.assert_only_fails()
            output = self.run_stage("translator")[1]
        self.assertIn("prebuilt in the AppImage", output)
        probe = [command for command, source, _ in self.commands if source and "openssl/evp.h" in source][-1]
        archive = probe.index(str(kit / "static/libcrypto.a"))
        self.assertNotIn("-lcrypto", probe)
        # The archive follows "-x none"; after "-x c" the compiler would read it as C source.
        self.assertEqual(probe[probe.index("none") - 1], "-x")
        self.assertLess(probe.index("none"), archive)

    def test_kit_needs_vulkan_loader_and_sound_session(self):
        kit = self.make_kit()
        with mock.patch.object(preflight, "KIT", kit):
            self.vulkan = None
            self.assert_only_fails("graphics")
            self.vulkan, self.socket = "libvulkan.so.1", False
            self.assert_only_fails("audio")
            self.assertIn("pulse/native", self.run_stage("audio")[1])

    def test_kit_without_its_translator(self):
        kit = self.make_kit(translator=False)
        with mock.patch.object(preflight, "KIT", kit):
            self.assert_only_fails("aot", "translator")

    def test_translator_needs_crypto_headers_and_library(self):
        for needle in ("openssl/evp.h", "-lcrypto"):
            with self.subTest(needle=needle):
                self.failing = {needle: "missing crypto dependency"}
                self.assert_only_fails("translator")
                self.assertIn("missing crypto dependency", self.run_stage("translator")[1])

    def test_missing_explicit_cc_is_not_replaced(self):
        self.environment["CC"] = "no-such-cc"
        code, output = self.run_stage("fixtures")
        self.assertEqual(code, 1)
        self.assertIn("CC='no-such-cc' not found", output)

    def test_explicit_cc_keeps_its_arguments(self):
        self.environment["CC"] = "gcc -m64"
        self.assertEqual(self.run_stage("fixtures")[0], 0)
        self.assertIn(["/bin/gcc", "-m64"], [command[:2] for command, _, _ in self.commands])

    def test_fixture_probe_failure_reports_the_compiler_error(self):
        self.failing["memfd_create"] = "In function 'main':\nprobe.c:1: error: memfd_create undeclared"
        self.assert_only_fails("fixtures", "aot", "translator")
        self.assertIn("error: memfd_create undeclared", self.run_stage("fixtures")[1])

    def test_go_version(self):
        for text, ready in (("go version go1.27.1 linux/amd64", True), ("go version go1.28 linux/amd64", True),
                            ("go version go1.27.0 linux/amd64", False), ("go version go1.27rc1 linux/amd64", False),
                            ("go version go1.26.6 linux/amd64", False), ("go version go1.27.2 linux/386", False),
                            ("go version devel +abc linux/amd64", False)):
            with self.subTest(text=text):
                self.go = text
                self.assertEqual(self.run_stage("translator")[0], int(not ready))
                self.assertEqual(self.run_stage("fixtures")[0], 0)

    def test_go_never_switches_toolchain(self):
        self.environment["GOTOOLCHAIN"] = "auto"
        self.run_stage("translator")
        environments = [env for command, _, env in self.commands if command[0] == "/bin/go"]
        self.assertTrue(environments)
        self.assertEqual({env["GOTOOLCHAIN"] for env in environments}, {"local"})

    def test_missing_translator_tools(self):
        for name in ("go", "ninja"):
            with self.subTest(name=name):
                self.tools = set(TOOLS) - {name}
                expected = ("translator", "aot") if name == "go" else ("translator",)
                self.assert_only_fails(*expected)

    def test_vulkan_concerns_graphics_only(self):
        self.failing["vulkan/vulkan.h"] = "probe.c: fatal error: vulkan/vulkan.h: No such file or directory"
        self.assert_only_fails("graphics")
        self.assertIn("vulkan/vulkan.h: No such file", self.run_stage("graphics")[1])

    def test_sdl3_concerns_graphics_and_audio(self):
        self.failing["SDL3/SDL.h"] = "fatal error: SDL3/SDL.h: No such file or directory"
        self.assert_only_fails("graphics", "audio")

    def test_glslang(self):
        self.tools.remove("glslangValidator")
        self.assert_only_fails("graphics")
        self.tools.add("glslang")
        self.assert_only_fails()

    def test_libraries_link_without_pkg_config(self):
        self.tools.remove("pkg-config")
        self.run_stage("graphics")
        flags = [command[-1] for command, _, _ in self.commands]
        self.assertIn("-lvulkan", flags)
        self.assertIn("-lSDL3", flags)

    def test_pipewire_concerns_audio_only(self):
        self.socket = False
        self.assert_only_fails("audio")
        self.socket = True
        self.vulkan = "libvulkan.so.1"  # what ctypes.util.find_library reports (kit mode)
        del self.environment["XDG_RUNTIME_DIR"]
        self.assert_only_fails("audio")

    def test_compilers_write_no_output_file(self):
        self.run_stage("fixtures")
        compiles = [command for command, source, _ in self.commands if source]
        self.assertTrue(compiles)
        for command in compiles:
            self.assertEqual(command[command.index("-o") + 1], os.devnull)


class RunTest(unittest.TestCase):
    def test_unrunnable_and_hung_commands_are_failures(self):
        for error in (PermissionError("denied"), subprocess.TimeoutExpired("cc", 60)):
            with self.subTest(error=error), mock.patch.object(preflight.subprocess, "run", side_effect=error):
                self.assertFalse(preflight.run(["cc"])[0])


@unittest.skipUnless(sys.platform == "linux" and platform.machine() == "x86_64" and shutil.which("cc"),
                     "needs Linux x86-64 with cc")
class RealProbeTest(unittest.TestCase):
    def test_fixture_probe_compiles_and_links(self):
        ok, detail = preflight.compile_probe([shutil.which("cc")], "c", "-std=c11", preflight.FIXTURE_PROBE)
        self.assertTrue(ok, detail)


if __name__ == "__main__":
    unittest.main()
