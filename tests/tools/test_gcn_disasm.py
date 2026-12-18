"""Synthetic GCN1.1 encoding tests for tools/dev/gcn_disasm.py; no game bytes.

Each word is built from the documented field layout (shadPS4 bit positions) so the
expected text can be checked independently of the decoder tables.
"""

from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/dev"))
import gcn_disasm as gcn


def dwords_to_bytes(words):
    return b"".join(struct.pack("<I", w) for w in words)


def decode(words, all_code=False):
    return [(i, gcn.format_insn(res)) for i, _, res in gcn.disassemble(list(words), all_code)]


def run_cli(args):
    out, err = StringIO(), StringIO()
    with redirect_stdout(out), redirect_stderr(err):
        status = gcn.main(args)
    return status, out.getvalue(), err.getvalue()


def vop2(op, vdst, vsrc1, src0):
    return (op << 25) | (vdst << 17) | (vsrc1 << 9) | src0


def smrd(op, sdst, sbase, imm, offset):
    return (0x18 << 27) | (op << 22) | (sdst << 15) | (sbase << 9) | (imm << 8) | offset


def mubuf(op, vaddr, vdata, srsrc, soffset, offset=0, offen=0, glc=0, idxen=0):
    lo = 0xE0000000 | (op << 18) | (offen << 12) | (idxen << 13) | (glc << 14) | offset
    hi = vaddr | (vdata << 8) | (srsrc << 16) | (soffset << 24)
    return [lo, hi]


def exp_word(target, en, done=0, vm=0, srcs=(0, 1, 2, 3)):
    lo = 0xF8000000 | (target << 4) | en | (done << 11) | (vm << 12)
    hi = srcs[0] | (srcs[1] << 8) | (srcs[2] << 16) | (srcs[3] << 24)
    return [lo, hi]


class EncodingTests(unittest.TestCase):
    def test_s_mov_b32_literal_is_two_dwords(self):
        words = [0xBEEB03FF, 0x0000000B]
        self.assertEqual(decode(words), [(0, "s_mov_b32 vcc_hi, 0xb")])
        _, res, count = gcn.decode_at(words, 0)
        self.assertEqual(count, 2)

    def test_s_endpgm_stops_stream(self):
        words = [0xBF810000, 0xBF810000]
        self.assertEqual(decode(words), [(0, "s_endpgm")])
        self.assertEqual(decode(words, all_code=True), [(0, "s_endpgm"), (1, "s_endpgm")])

    def test_s_waitcnt_fields(self):
        # simm16 = 0x007f: vmcnt[3:0]=15, expcnt[6:4]=7, lgkmcnt[11:8]=0.
        self.assertEqual(decode([0xBF8C007F]),
                         [(0, "s_waitcnt vmcnt(15) expcnt(7) lgkmcnt(0)")])
        # simm16 = 0x0f72: vmcnt=2, expcnt=7, lgkmcnt=15.
        self.assertEqual(decode([0xBF8C0F72]),
                         [(0, "s_waitcnt vmcnt(2) expcnt(7) lgkmcnt(15)")])

    def test_s_cbranch_target_is_relative_to_next_instruction(self):
        # s_cbranch_execz with simm16 = +7 at dword 0 targets dword 8.
        words = [0xBF880007, 0xBF810000] + [0xBF810000] * 7 + [0xBF810000]
        self.assertEqual(decode(words)[0], (0, "s_cbranch_execz dw8 ; simm16=+7"))

    def test_sop2_s_mul_i32_with_inline_constant(self):
        # SOP2 op 38 (s_mul_i32) sdst=s8 ssrc0=s8 ssrc1=inline 192 (= 64).
        word = (0x2 << 30) | (38 << 23) | (8 << 16) | (0xC0 << 8) | 8
        self.assertEqual(decode([word]), [(0, "s_mul_i32 s8, s8, 64")])

    def test_sop1_special_and_negative_inline_constant(self):
        # s_mov_b64 (SOP1 op 4) exec, -1: ssrc0 = 193 is inline constant -1.
        word = (0x17D << 23) | (4 << 8) | (126 << 16) | 193
        self.assertEqual(decode([word]), [(0, "s_mov_b64 exec, -1")])

    def test_sopk_movk_signed(self):
        # s_movk_i32 s3, -2 : SOPK op 0, sdst 3, simm16 0xfffe.
        word = (0xB << 28) | (0 << 23) | (3 << 16) | 0xFFFE
        self.assertEqual(decode([word]), [(0, "s_movk_i32 s3, -2")])

    def test_sopc_s_cmp_eq_i32(self):
        word = (0x17E << 23) | (0 << 16) | (4 << 8) | 5
        self.assertEqual(decode([word]), [(0, "s_cmp_eq_i32 s5, s4")])

    def test_vop2_v_add_f32(self):
        # v_add_f32 v2, v4, v6 : VOP2 op 3, src0 = VGPR 4 (code 260).
        word = vop2(3, 2, 6, 260)
        self.assertEqual(decode([word]), [(0, "v_add_f32 v2, v4, v6")])

    def test_vop2_literal_source(self):
        word = vop2(3, 0, 1, 255)
        self.assertEqual(decode([word, 0x3F800000]), [(0, "v_add_f32 v0, 0x3f800000, v1")])

    def test_vop1_v_mov_b32_sgpr_source(self):
        word = (0x3F << 25) | (1 << 9) | (1 << 17) | 4
        self.assertEqual(decode([word]), [(0, "v_mov_b32 v1, s4")])

    def test_vop3_v_add_f32_modifiers_and_clamp(self):
        # VOP3 op 259 (= VOP2 op 3 + 256); dst v1; src0 = -v2; src1 = |v3|; clamp.
        lo = (0x34 << 26) | (259 << 17) | 1 | (0b010 << 8) | (1 << 11)
        hi = (256 + 2) | ((256 + 3) << 9) | (0b001 << 29)
        words = [lo, hi]
        self.assertEqual(decode(words), [(0, "v_add_f32 v1, -v2, |v3| clamp")])

    def test_smrd_s_load_dwordx4(self):
        word = smrd(2, 8, 0, 1, 4)  # s_load_dwordx4 s[8:11], s[0:1], imm 0x4
        self.assertEqual(decode([word]), [(0, "s_load_dwordx4 s[8:11], s[0:1], 0x4")])

    def test_smrd_s_buffer_load_dword_sgpr_offset(self):
        word = smrd(8, 5, 2, 0, 2)  # s_buffer_load_dword s5, s[4:7], s2
        self.assertEqual(decode([word]), [(0, "s_buffer_load_dword s5, s[4:7], s2")])

    def test_mubuf_buffer_load_format_xyzw(self):
        words = mubuf(3, vaddr=0, vdata=4, srsrc=4, soffset=128, offset=16, offen=1, glc=1)
        self.assertEqual(decode(words), [
            (0, "buffer_load_format_xyzw v[4:7], v0, s[16:19], 0 offen offset:16 glc")])

    def test_mtbuf_tbuffer_load_format_x(self):
        # MTBUF op 0 = tbuffer_load_format_x; dfmt=4 (bits 22:19), nfmt=7 (bits 25:23).
        lo = 0xE8000000 | (4 << 19) | (7 << 23)
        hi = (1 << 8) | (2 << 16) | (128 << 24)  # vdata v1, srsrc s[8:11]; offen=0
        self.assertEqual(decode([lo, hi]), [
            (0, "tbuffer_load_format_x v1, off, s[8:11], 0 dfmt:4 nfmt:7")])

    def test_exp_pos0_done_vm(self):
        words = exp_word(target=12, en=0xF, done=1, vm=1)
        self.assertEqual(decode(words), [(0, "exp pos0 v0, v1, v2, v3 done vm")])

    def test_exp_param0_partial_mask(self):
        words = exp_word(target=32, en=0x3, srcs=(5, 6, 0, 0))
        self.assertEqual(decode(words), [(0, "exp param0 v5, v6, off, off")])

    def test_exp_mrt0_done(self):
        words = exp_word(target=0, en=0xF, done=1)
        self.assertEqual(decode(words), [(0, "exp mrt0 v0, v1, v2, v3 done")])


class ErrorPathTests(unittest.TestCase):
    def test_unknown_encoding_raises(self):
        # Top six bits 111111 match no GCN1.1 encoding.
        with self.assertRaises(gcn.DecodeError):
            list(gcn.disassemble([0xFC000000]))

    def test_unknown_encoding_cli_reports_error(self):
        status, out, err = run_cli(["--hex", "bf8c007f fc000000 bf810000"])
        self.assertEqual(status, 2)
        self.assertEqual(out.splitlines(), ["    0: bf8c007f           s_waitcnt vmcnt(15) expcnt(7) lgkmcnt(0)"])
        self.assertIn("unknown encoding word 0xfc000000", err)

    def test_unknown_opcode_marker_keeps_sizing(self):
        # SOP2 op 45 has no table entry; it must print a marker and still be one dword.
        unknown = (0x2 << 30) | (45 << 23)
        self.assertEqual(decode([unknown, 0xBF810000]),
                         [(0, "<unknown SOP2 op=45>"), (1, "s_endpgm")])

    def test_unknown_opcode_with_literal_is_two_dwords(self):
        unknown = (0x2 << 30) | (45 << 23) | 255
        self.assertEqual(decode([unknown, 0x12345678, 0xBF810000]),
                         [(0, "<unknown SOP2 op=45>"), (2, "s_endpgm")])

    def test_truncated_literal_raises(self):
        with self.assertRaises(gcn.DecodeError):
            list(gcn.disassemble([0xBEEB03FF]))

    def test_truncated_64bit_raises(self):
        with self.assertRaises(gcn.DecodeError):
            list(gcn.disassemble([0xE0702000]))

    def test_vop3_literal_is_rejected(self):
        lo = (0x34 << 26) | (259 << 17)
        hi = 255
        with self.assertRaises(gcn.DecodeError):
            list(gcn.disassemble([lo, hi]))

    def test_bad_hex_token_is_rejected(self):
        with self.assertRaises(ValueError):
            gcn.parse_hex_dwords("beeb03ff zz")


class CliTests(unittest.TestCase):
    def test_hex_cli_output(self):
        status, out, _ = run_cli(["--hex", "beeb03ff 0000000b bf810000"])
        self.assertEqual(status, 0)
        self.assertEqual(out.splitlines(), [
            "    0: beeb03ff 0000000b  s_mov_b32 vcc_hi, 0xb",
            "    2: bf810000           s_endpgm",
        ])

    def test_bin_offset_and_orbshdr_boundary(self):
        code = dwords_to_bytes([0xBF810000])
        blob = b"\x00\x00\x00\x00" + code + b"OrbShdr" + b"\x00" * 9
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "synthetic.bin"
            path.write_bytes(blob)
            status, out, _ = run_cli(["--bin", str(path), "--offset", "4"])
        self.assertEqual(status, 0)
        self.assertIn("0: bf810000           s_endpgm", out)
        self.assertIn("OrbShdr header at dword offset 1 (byte 4)", out)

    def test_all_flag_decodes_past_endpgm(self):
        status, out, _ = run_cli(["--hex", "bf810000 bf810000", "--all"])
        self.assertEqual(status, 0)
        self.assertEqual(len(out.splitlines()), 2)


if __name__ == "__main__":
    unittest.main()
