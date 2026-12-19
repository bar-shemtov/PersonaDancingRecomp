"""p3d_hook_index: overlay definitions are resolved, contracts extracted, stale output detected.

Uses a synthetic profile and overlay patch (no game data); one test runs --check on the
tracked index.
"""

from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "dev"))
import p3d_hook_index as index

PATCH = """\
diff --git a/pkg/runtime/games/p3d/demo.c b/pkg/runtime/games/p3d/demo.c
new file mode 100644
--- /dev/null
+++ b/pkg/runtime/games/p3d/demo.c
@@ -0,0 +1,14 @@
+#include "demo.h"
+void p3d_hook_boot_demo(GuestContext *ctx) {
+    (void)ctx;
+}
+#define STEP_DRAG(id, title, pitch)                 \\
+    void ps4_hook_p3d_##id##_up(GuestContext *ctx) {   \\
+    }                                               \\
+    void ps4_hook_p3d_##id##_down(GuestContext *ctx) { \\
+    }
+#define STEP(id, title) STEP_DRAG(id, title, 0.f)
+STEP(ms_demo, "demo menu")
+void p3d_flag_get(GuestContext *ctx) {
+}
+void ps4_hook_p3d_removed(GuestContext *ctx);
diff --git a/pkg/runtime/games/p3d/old.c b/pkg/runtime/games/p3d/old.c
--- a/pkg/runtime/games/p3d/old.c
+++ b/pkg/runtime/games/p3d/old.c
@@ -10,3 +10,3 @@
 int unchanged;
-void ps4_hook_p3d_removed(GuestContext *ctx) {
+void ps4_hook_p3d_kept(GuestContext *ctx) {
 }
"""


def hook(address, function, reason, kind=None):
    h = {"address": address, "function": function, "expect": "synthetic", "reason": reason}
    if kind:
        h["kind"] = kind
    return h


HOOKS = [
    hook("0x100", "p3d_hook_boot_demo", "boot: al = skip flag; r15 = work"),
    hook("0x200", "ps4_hook_p3d_ms_demo_up", "demo Up test (r12 = work object, +0x10 == 1)"),
    hook("0x210", "ps4_hook_p3d_ms_demo_down", "demo Down test"),
    hook("0x300", "p3d_flag_get", "flag get (edi = id)", kind="replace"),
    hook("0x400", "ps4_hook_p3d_kept", "float [rbp-0x34] = x cursor"),
]


class HookIndexTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self.patch = self.dir / "overlay.patch"
        self.patch.write_text(PATCH)
        self.tests = self.dir / "tests"
        self.tests.mkdir()
        (self.tests / "fixture.c").write_text("void t(void) {\n  ps4_hook_p3d_kept(&g_ctx);\n}\n")

    def tearDown(self):
        self.tmp.cleanup()

    def profile(self, hooks):
        path = self.dir / "hooks.json"
        path.write_text(json.dumps({"executable_sha256": "ab" * 32, "hooks": hooks}))
        return path

    def test_definitions_direct_macro_and_modified_hunk(self):
        defs = index.parse_overlay(self.patch)
        self.assertEqual(defs["p3d_hook_boot_demo"], [("pkg/runtime/games/p3d/demo.c", 2, 7)])
        self.assertEqual(defs["ps4_hook_p3d_ms_demo_up"], [("pkg/runtime/games/p3d/demo.c", 11, 16)])
        self.assertEqual(defs["ps4_hook_p3d_ms_demo_down"][0][1], 11)
        self.assertEqual(defs["ps4_hook_p3d_kept"], [("pkg/runtime/games/p3d/old.c", 11, 26)])
        self.assertNotIn("ps4_hook_p3d_removed", defs)  # removed line and prototype only

    def test_index_groups_links_and_omits_expected_instruction(self):
        text, unclassified = index.build(self.profile(HOOKS), self.patch, self.tests)
        self.assertEqual(unclassified, [])
        self.assertIn("## Music select", text)
        self.assertIn("## Config menu integration (PORT tab)", text)
        self.assertIn("overlay.patch#L16)<br>`pkg/runtime/games/p3d/demo.c:11`", text)
        self.assertIn("| `0x300` | replace |", text)
        self.assertIn("fixture: [fixture.c:2]", text)
        self.assertIn("`r12 = work object`", text)
        self.assertIn("`float [rbp-0x34] = x cursor`", text)
        self.assertNotIn("+0x10 == 1`", text)
        self.assertNotIn("synthetic", text)
        self.assertIn("5 (4 instruction, 1 replace)", text)

    def test_missing_or_prototype_only_definition_fails(self):
        with self.assertRaisesRegex(index.HookIndexError, r"0x500 ps4_hook_p3d_removed: 0 overlay"):
            index.build(self.profile(HOOKS + [hook("0x500", "ps4_hook_p3d_removed", "x")]),
                        self.patch, self.tests)

    def test_profile_validation(self):
        for bad in ([hook("0x100", "a", "x"), hook("0x100", "b", "y")],
                    [hook("100", "a", "x")],
                    [hook("0x10000000000000000", "a", "x")],
                    [hook("0x100", "not-c", "x")],
                    [hook("0x100", "a", "x", kind="after")],
                    [hook("0x100", "a", "")]):
            with self.assertRaises(index.HookIndexError):
                index.load_profile(self.profile(bad))

    def test_unclassified_hook_warns_and_fails_check(self):
        out = self.dir / "index.md"
        hooks = HOOKS + [hook("0x600", "p3d_hook_unknown", "x")]
        patch = PATCH.replace("@@ -0,0 +1,14 @@", "@@ -0,0 +1,15 @@").replace(
            "+void ps4_hook_p3d_removed(GuestContext *ctx);\n",
            "+void ps4_hook_p3d_removed(GuestContext *ctx);\n+void p3d_hook_unknown(GuestContext *ctx) {}\n")
        self.patch.write_text(patch)
        args = ["--profile", str(self.profile(hooks)), "--patch", str(self.patch),
                "--output", str(out), "--tests", str(self.tests)]
        err = io.StringIO()
        with redirect_stdout(io.StringIO()), redirect_stderr(err):
            self.assertEqual(index.main(args), 0)
            self.assertIn("## Unclassified", out.read_text())
            self.assertEqual(index.main(args + ["--check"]), 1)
        self.assertIn("p3d_hook_unknown has no subsystem group", err.getvalue())

    def test_check_detects_stale_output(self):
        out = self.dir / "index.md"
        args = ["--profile", str(self.profile(HOOKS)), "--patch", str(self.patch),
                "--output", str(out), "--tests", str(self.tests)]
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            self.assertEqual(index.main(args + ["--check"]), 1)  # missing
            self.assertEqual(index.main(args), 0)
            self.assertEqual(index.main(args + ["--check"]), 0)
            out.write_text(out.read_text() + "edit\n")
            self.assertEqual(index.main(args + ["--check"]), 1)

    def test_tracked_index_is_current(self):
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()) as err:
            self.assertEqual(index.main(["--check"]), 0, err.getvalue())


if __name__ == "__main__":
    unittest.main()
