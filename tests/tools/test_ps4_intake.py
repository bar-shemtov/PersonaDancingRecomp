"""Project-owned synthetic format fixtures; no game bytes or semantic claims."""

from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import ps4_intake as intake


def elf_fixture() -> bytes:
    image = bytearray(0x101)
    ident = b"\x7fELF\x02\x01\x01" + bytes(9)
    struct.pack_into("<16sHHIQQQIHHHHHH", image, 0, ident, 0xfe10, 62, 1,
                     0x1000, 64, 0, 0, 64, 56, 1, 0, 0, 0)
    struct.pack_into("<IIQQQQQQ", image, 64, 1, 5, 0x100, 0x1000, 0, 1, 1, 1)
    image[0x100] = 0xc3  # Synthetic RET for structural validation only.
    return bytes(image)


def self_fixture(flags: int = 0x800) -> bytes:
    image = bytearray(0x181)
    image[:4] = b"O\x15=\x1d"
    image[6] = 1
    struct.pack_into("<QH", image, 16, len(image), 1)
    struct.pack_into("<QQQQ", image, 32, flags, 0x180, 1, 1)
    image[64:184] = elf_fixture()[:120]
    image[0x180] = 0xc3
    return bytes(image)


def sfo_fixture() -> bytes:
    image = bytearray(48)
    struct.pack_into("<4sIIII", image, 0, b"\0PSF", 0x101, 36, 44, 1)
    struct.pack_into("<HHIII", image, 20, 0, 0x204, 4, 4, 0)
    image[36:42] = b"TITLE\0"
    image[44:48] = b"ABC\0"
    return bytes(image)


def pkg_fixture() -> bytes:
    sfo = bytearray(58)
    struct.pack_into("<4sIIII", sfo, 0, b"\0PSF", 0x101, 36, 48, 1)
    struct.pack_into("<HHIII", sfo, 20, 0, 0x204, 10, 10, 0)
    sfo[36:45] = b"TITLE_ID\0"
    sfo[48:58] = b"CUSA00001\0"
    image = bytearray(0x2000)
    image[:4] = b"\x7fCNT"
    struct.pack_into(">I", image, 0x10, 1)
    struct.pack_into(">I", image, 0x18, 0x1000)
    image[0x40:0x64] = b"UP0000-CUSA00001_00-PROJECTFIXTURE00"
    struct.pack_into(">Q", image, 0x430, len(image))
    struct.pack_into(">IIIIIIQ", image, 0x1000, 0x1000, 0, 0, 0, 0x1100, len(sfo), 0)
    image[0x1100:0x1100 + len(sfo)] = sfo
    return bytes(image)


def inspect_fixture(data: bytes) -> dict:
    (intake.ROOT / "local").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=intake.ROOT / "local") as directory:
        path = Path(directory) / "fixture.pkg"
        path.write_bytes(data)
        return intake.inspect_pkg(path)


class IntakeChecks(unittest.TestCase):
    def test_pkg_metadata_identity_without_plaintext_claim(self):
        report = inspect_fixture(pkg_fixture())
        self.assertEqual(report["title_id"], "CUSA00001")
        self.assertEqual(report["payload_plaintext_status"], "not-established-by-metadata")
        self.assertIsNone(report["sha256"])

    def test_pkg_truncation_rejected(self):
        with self.assertRaisesRegex(intake.FormatError, "truncated"):
            inspect_fixture(pkg_fixture()[:32])

    def test_pkg_bad_table_range(self):
        image = bytearray(pkg_fixture())
        struct.pack_into(">I", image, 0x18, len(image) - 16)
        with self.assertRaisesRegex(intake.FormatError, "entry table"):
            inspect_fixture(bytes(image))

    def test_pkg_bad_payload_range(self):
        image = bytearray(pkg_fixture())
        struct.pack_into(">I", image, 0x1010, len(image))
        with self.assertRaisesRegex(intake.FormatError, "PKG entry"):
            inspect_fixture(bytes(image))

    def test_pkg_sfo_identity_mismatch(self):
        image = bytearray(pkg_fixture())
        image[0x1100 + 48:0x1100 + 58] = b"CUSA00002\0"
        with self.assertRaisesRegex(intake.FormatError, "disagree"):
            inspect_fixture(bytes(image))

    def test_sfo_text(self):
        self.assertEqual(intake.parse_sfo(sfo_fixture()), {"TITLE": "ABC"})

    def test_sfo_capacity_beyond_file(self):
        image = bytearray(sfo_fixture())
        struct.pack_into("<I", image, 28, 8)
        with self.assertRaisesRegex(intake.FormatError, "capacity"):
            intake.parse_sfo(bytes(image))

    def test_sfo_missing_key_terminator(self):
        image = bytearray(sfo_fixture())
        image[36:44] = b"ABCDEFGH"
        with self.assertRaisesRegex(intake.FormatError, "unterminated"):
            intake.parse_sfo(bytes(image))

    def test_elf_and_self_have_same_plaintext(self):
        elf, elf_report = intake.plaintext_image(elf_fixture())
        reconstructed, self_report = intake.plaintext_image(self_fixture())
        self.assertEqual(reconstructed, elf)
        self.assertEqual(elf_report["header"]["entry"], 0x1000)
        self.assertEqual(self_report["self_segments"][0]["offset"], 0x180)
        self.assertEqual(self_report["instruction_semantics"], "not-checked")

    def test_encrypted_self_never_returns_plaintext(self):
        with self.assertRaisesRegex(intake.FormatError, "encrypted"):
            intake.plaintext_image(self_fixture(0x802))

    def test_self_trailer_recorded_but_not_mapped(self):
        image, report = intake.plaintext_image(self_fixture() + b"project-owned trailer")
        self.assertEqual(image, elf_fixture())
        self.assertEqual(report["self_layout"]["trailer_bytes"], 21)
        self.assertEqual(report["self_layout"]["declared_size"], len(self_fixture()))

    def test_self_cannot_map_trailer_as_plaintext(self):
        data = bytearray(self_fixture() + b"project-owned trailer")
        struct.pack_into("<Q", data, 40, len(self_fixture()))
        with self.assertRaisesRegex(intake.FormatError, "payload"):
            intake.plaintext_image(bytes(data))

    def test_self_exact_nonruntime_libversion_trailer(self):
        data = bytearray(self_fixture())
        struct.pack_into("<H", data, 64 + 56, 2)
        struct.pack_into("<IIQQQQQQ", data, 64 + 120, 0x6fffff01, 0,
                         0x110, 0, 0, 3, 0, 1)
        reconstructed, report = intake.plaintext_image(bytes(data) + b"ABC")
        self.assertEqual(reconstructed[0x110:0x113], b"ABC")
        self.assertEqual(report["self_layout"]["trailer_mapping"]["source_offset"], len(data))

    def test_libversion_trailer_length_must_match(self):
        data = bytearray(self_fixture())
        struct.pack_into("<H", data, 64 + 56, 2)
        struct.pack_into("<IIQQQQQQ", data, 64 + 120, 0x6fffff01, 0,
                         0x110, 0, 0, 3, 0, 1)
        with self.assertRaisesRegex(intake.FormatError, "not backed"):
            intake.plaintext_image(bytes(data) + b"ABCD")

    def test_self_declared_size_cannot_exceed_file(self):
        data = bytearray(self_fixture())
        struct.pack_into("<Q", data, 16, len(data) + 1)
        with self.assertRaisesRegex(intake.FormatError, "declared size"):
            intake.plaintext_image(bytes(data))

    def test_compressed_self_rejected(self):
        with self.assertRaisesRegex(intake.FormatError, "compressed"):
            intake.plaintext_image(self_fixture(0x808))

    def test_unbacked_self_segment_rejected(self):
        with self.assertRaisesRegex(intake.FormatError, "not backed"):
            intake.plaintext_image(self_fixture(0))

    def test_self_out_of_bounds_source(self):
        image = bytearray(self_fixture())
        struct.pack_into("<Q", image, 40, len(image))
        with self.assertRaisesRegex(intake.FormatError, "payload"):
            intake.plaintext_image(bytes(image))

    def test_huge_elf_rejected_before_allocation(self):
        image = bytearray(elf_fixture())
        struct.pack_into("<Q", image, 72, 1 << 63)
        with self.assertRaisesRegex(intake.FormatError, "budget"):
            intake.plaintext_image(bytes(image))

    def test_entry_outside_code(self):
        image = bytearray(elf_fixture())
        struct.pack_into("<Q", image, 24, 0x2000)
        with self.assertRaisesRegex(intake.FormatError, "entry point"):
            intake.plaintext_image(bytes(image))

    def test_truncated_program_table(self):
        with self.assertRaisesRegex(intake.FormatError, "program headers"):
            intake.plaintext_image(elf_fixture()[:80])

    def test_wrong_architecture(self):
        image = bytearray(elf_fixture())
        struct.pack_into("<H", image, 18, 183)
        with self.assertRaisesRegex(intake.FormatError, "AMD64"):
            intake.plaintext_image(bytes(image))

    def test_output_cannot_target_original_packages(self):
        with self.assertRaisesRegex(intake.FormatError, "local/"):
            intake.local_output(intake.ROOT / "game-files/output.json")

    def test_negative_and_overflowing_ranges(self):
        for offset, size in ((-1, 1), (0, -1), (1 << 64, 1), (8, 3)):
            with self.subTest(offset=offset, size=size), self.assertRaises(intake.FormatError):
                intake.checked_range(offset, size, 10, "fixture")


    def prepare_fixture(self, title: bytes) -> tuple[int, dict | None]:
        """Run `prepare` on a synthetic extracted folder without a package."""
        sfo = bytearray(58)
        struct.pack_into("<4sIIII", sfo, 0, b"\0PSF", 0x101, 36, 48, 1)
        struct.pack_into("<HHIII", sfo, 20, 0, 0x204, 10, 10, 0)
        sfo[36:45] = b"TITLE_ID\0"
        sfo[48:58] = title + b"\0"
        (intake.ROOT / "local").mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=intake.ROOT / "local") as directory:
            folder = Path(directory) / "game"
            (folder / "sce_sys").mkdir(parents=True)
            (folder / "sce_sys/param.sfo").write_bytes(bytes(sfo))
            (folder / "eboot.bin").write_bytes(self_fixture())
            manifest = Path(directory) / "manifest.json"
            args = type("Args", (), {"extracted": folder, "package": None,
                                     "elf_dir": Path(directory) / "elf", "manifest": manifest})()
            code = intake.prepare(args)
            return code, (intake.json.loads(manifest.read_text()) if manifest.exists() else None)

    def test_prepare_works_from_extracted_folder_without_package(self):
        code, manifest = self.prepare_fixture(b"CUSA12636")
        self.assertEqual(code, 0)
        self.assertIsNone(manifest["package"])
        self.assertTrue(manifest["translation_ready"])

    def test_prepare_rejects_unexpected_title(self):
        with self.assertRaisesRegex(intake.FormatError, "TITLE_ID"):
            self.prepare_fixture(b"CUSA00001")

if __name__ == "__main__":
    unittest.main()
