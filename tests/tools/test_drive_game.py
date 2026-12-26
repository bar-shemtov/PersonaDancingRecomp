import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/dev"))
import drive_game  # noqa: E402

OK = "[dev] ok: play 218 (6000 ms)\n"


class ReportTest(unittest.TestCase):
    def test_success_counts_frames_after_the_last_answer(self):
        log = "[videoout] flips/s=12 last_flip=1\n[dev] song: dance 61\n" + OK + "[videoout] flips/s=60 x\n[videoout] flips/s=58 x\n"
        shown, fps, success = drive_game.report(log, ["play 218"])
        self.assertEqual((shown, fps, success), (["[dev] song: dance 61", OK.strip()], [60, 58], True))

    def test_failures(self):
        for log, commands in ((OK, ["play 218", "wait song list"]), (OK + "FATAL: x\n", ["play 218"]),
                              ("[dev] failed: nonsense: unknown command\n", ["nonsense"]), ("", ["state"])):
            with self.subTest(log=log):
                self.assertFalse(drive_game.report(log, commands)[2])

    def test_missing_answer_is_named(self):
        self.assertIn("no answer to: wait song list", drive_game.report(OK, ["play 218", "wait song list"])[0])


if __name__ == "__main__":
    unittest.main()
