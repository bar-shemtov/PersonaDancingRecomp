#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline AMD GCN1.1 (Sea Islands, PS4) shader disassembler for analysis.

Decodes dwords captured from a PS4 shader and prints one instruction per line:
dword index, raw dwords, mnemonic and operands. It never executes code and
never writes game-derived output; inputs are only read.

Provenance (GPL-2.0-or-later):
  Opcode tables (opcode numbers per encoding) and encoding bit layouts were
  adapted from shadPS4 src/shader_recompiler/frontend/{decode.cpp, decode.h,
  instruction.h, opcodes.h}, shadPS4 git revision
  c9018ee9635ee631520c96188c98660c78c1ee53. The tables are regenerated from
  the enum values in opcodes.h; this file therefore carries the same license.

Limits (heuristics, not hardware-verified):
  - Operand widths (32/64-bit SGPR and VGPR tuples) come from mnemonic names.
  - VOP3-only opcodes use a name-based source-count guess (three-source names).
  - MIMG address width depends on the image dimension and is not decoded; the
    address register is printed as "vN..".
  - VOP3 literal constants and VOP3P are rejected (not valid on GCN1.1).

Usage:
  python3 tools/dev/gcn_disasm.py --hex "beeb03ff 0000000b ..."
  python3 tools/dev/gcn_disasm.py --bin FILE [--offset N] [--all]

Offsets are dword indices from the start of the decoded bytes (after --offset).
Decoding stops at the first s_endpgm unless --all is given, and never reads
into an "OrbShdr" header (ASCII 4f 72 62 53 68 64 72), whose dword offset is
printed. An unknown encoding stops decoding with an error (exit status 2);
unknown opcodes print "<unknown ENC op=N>" and decoding continues.
"""

import argparse
import re
import struct
import sys
from collections import namedtuple

ORB_MAGIC = b"OrbShdr"


class DecodeError(Exception):
    """Fatal decode problem: unknown encoding, truncation or unsupported form."""


Res = namedtuple("Res", "name ops mods needs_lit")

# Encoding detection, most specific prefix first (shadPS4 GetInstructionEncoding).
ENCODINGS = (
    ("SOP1", 9, 0x17D), ("SOPP", 9, 0x17F), ("SOPC", 9, 0x17E),
    ("VOP1", 7, 0x3F), ("VOPC", 7, 0x3E),
    ("VOP3", 6, 0x34), ("EXP", 6, 0x3E), ("VINTRP", 6, 0x32), ("VOP3P", 6, 0x33),
    ("DS", 6, 0x36), ("MUBUF", 6, 0x38), ("MTBUF", 6, 0x3A), ("MIMG", 6, 0x3C),
    ("SMRD", 5, 0x18), ("SOPK", 4, 0x0B), ("SOP2", 2, 0x2), ("VOP2", 1, 0x0),
)
ENC64 = {"VOP3", "VOP3P", "EXP", "DS", "MUBUF", "MTBUF", "MIMG"}
UNSUPPORTED_ENC = {"VOP3P"}

_OP_TEXT = {
    "SOP2": """
        s_add_u32 s_sub_u32 s_add_i32 s_sub_i32 s_addc_u32 s_subb_u32 s_min_i32 s_min_u32
        s_max_i32 s_max_u32 s_cselect_b32 s_cselect_b64 - - s_and_b32 s_and_b64 s_or_b32
        s_or_b64 s_xor_b32 s_xor_b64 s_andn2_b32 s_andn2_b64 s_orn2_b32 s_orn2_b64 s_nand_b32
        s_nand_b64 s_nor_b32 s_nor_b64 s_xnor_b32 s_xnor_b64 s_lshl_b32 s_lshl_b64 s_lshr_b32
        s_lshr_b64 s_ashr_i32 s_ashr_i64 s_bfm_b32 s_bfm_b64 s_mul_i32 s_bfe_u32 s_bfe_i32
        s_bfe_u64 s_bfe_i64 s_cbranch_g_fork s_absdiff_i32
    """,
    "SOPK": """
        s_movk_i32 - s_cmovk_i32 s_cmpk_eq_i32 s_cmpk_lg_i32 s_cmpk_gt_i32 s_cmpk_ge_i32
        s_cmpk_lt_i32 s_cmpk_le_i32 s_cmpk_eq_u32 s_cmpk_lg_u32 s_cmpk_gt_u32 s_cmpk_ge_u32
        s_cmpk_lt_u32 s_cmpk_le_u32 s_addk_i32 s_mulk_i32 s_cbranch_i_fork s_getreg_b32
        s_setreg_b32 s_getreg_regrd_b32 s_setreg_imm32_b32
    """,
    "SOP1": """
        - - - s_mov_b32 s_mov_b64 s_cmov_b32 s_cmov_b64 s_not_b32 s_not_b64 s_wqm_b32 s_wqm_b64
        s_brev_b32 s_brev_b64 s_bcnt0_i32_b32 s_bcnt0_i32_b64 s_bcnt1_i32_b32 s_bcnt1_i32_b64
        s_ff0_i32_b32 s_ff0_i32_b64 s_ff1_i32_b32 s_ff1_i32_b64 s_flbit_i32_b32 s_flbit_i32_b64
        s_flbit_i32 s_flbit_i32_i64 s_sext_i32_i8 s_sext_i32_i16 s_bitset0_b32 s_bitset0_b64
        s_bitset1_b32 s_bitset1_b64 s_getpc_b64 s_setpc_b64 s_swappc_b64 s_rfe_b64 -
        s_and_saveexec_b64 s_or_saveexec_b64 s_xor_saveexec_b64 s_andn2_saveexec_b64
        s_orn2_saveexec_b64 s_nand_saveexec_b64 s_nor_saveexec_b64 s_xnor_saveexec_b64
        s_quadmask_b32 s_quadmask_b64 s_movrels_b32 s_movrels_b64 s_movreld_b32 s_movreld_b64
        s_cbranch_join s_mov_regrd_b32 s_abs_i32 s_mov_fed_b32
    """,
    "SOPC": """
        s_cmp_eq_i32 s_cmp_lg_i32 s_cmp_gt_i32 s_cmp_ge_i32 s_cmp_lt_i32 s_cmp_le_i32
        s_cmp_eq_u32 s_cmp_lg_u32 s_cmp_gt_u32 s_cmp_ge_u32 s_cmp_lt_u32 s_cmp_le_u32
        s_bitcmp0_b32 s_bitcmp1_b32 s_bitcmp0_b64 s_bitcmp1_b64 s_setvskip
    """,
    "SOPP": """
        s_nop s_endpgm s_branch - s_cbranch_scc0 s_cbranch_scc1 s_cbranch_vccz s_cbranch_vccnz
        s_cbranch_execz s_cbranch_execnz s_barrier s_setkill s_waitcnt s_sethalt s_sleep
        s_setprio s_sendmsg s_sendmsghalt s_trap s_icache_inv s_incperflevel s_decperflevel
        s_ttracedata s_cbranch_cdbgsys s_cbranch_cdbguser s_cbranch_cdbgsys_or_user
        s_cbranch_cdbgsys_and_user
    """,
    "SMRD": """
        s_load_dword s_load_dwordx2 s_load_dwordx4 s_load_dwordx8 s_load_dwordx16 - - -
        s_buffer_load_dword s_buffer_load_dwordx2 s_buffer_load_dwordx4 s_buffer_load_dwordx8
        s_buffer_load_dwordx16 - - - - - - - - - - - - - - - - s_dcache_inv_vol s_memtime
        s_dcache_inv
    """,
    "VOP2": """
        v_cndmask_b32 v_readlane_b32 v_writelane_b32 v_add_f32 v_sub_f32 v_subrev_f32
        v_mac_legacy_f32 v_mul_legacy_f32 v_mul_f32 v_mul_i32_i24 v_mul_hi_i32_i24 v_mul_u32_u24
        v_mul_hi_u32_u24 v_min_legacy_f32 v_max_legacy_f32 v_min_f32 v_max_f32 v_min_i32
        v_max_i32 v_min_u32 v_max_u32 v_lshr_b32 v_lshrrev_b32 v_ashr_i32 v_ashrrev_i32
        v_lshl_b32 v_lshlrev_b32 v_and_b32 v_or_b32 v_xor_b32 v_bfm_b32 v_mac_f32 v_madmk_f32
        v_madak_f32 v_bcnt_u32_b32 v_mbcnt_lo_u32_b32 v_mbcnt_hi_u32_b32 v_add_i32 v_sub_i32
        v_subrev_i32 v_addc_u32 v_subb_u32 v_subbrev_u32 v_ldexp_f32 v_cvt_pkaccum_u8_f32
        v_cvt_pknorm_i16_f32 v_cvt_pknorm_u16_f32 v_cvt_pkrtz_f16_f32 v_cvt_pk_u16_u32
        v_cvt_pk_i16_i32 v_add_f16 v_sub_f16 v_subrev_f16 v_mul_f16 - - - v_max_f16 v_min_f16
        v_ldexp_f16
    """,
    "VOP1": """
        v_nop v_mov_b32 v_readfirstlane_b32 v_cvt_i32_f64 v_cvt_f64_i32 v_cvt_f32_i32
        v_cvt_f32_u32 v_cvt_u32_f32 v_cvt_i32_f32 v_mov_fed_b32 v_cvt_f16_f32 v_cvt_f32_f16
        v_cvt_rpi_i32_f32 v_cvt_flr_i32_f32 v_cvt_off_f32_i4 v_cvt_f32_f64 v_cvt_f64_f32
        v_cvt_f32_ubyte0 v_cvt_f32_ubyte1 v_cvt_f32_ubyte2 v_cvt_f32_ubyte3 v_cvt_u32_f64
        v_cvt_f64_u32 v_trunc_f64 v_ceil_f64 v_rndne_f64 v_floor_f64 - - - - - v_fract_f32
        v_trunc_f32 v_ceil_f32 v_rndne_f32 v_floor_f32 v_exp_f32 v_log_clamp_f32 v_log_f32
        v_rcp_clamp_f32 v_rcp_legacy_f32 v_rcp_f32 v_rcp_iflag_f32 v_rsq_clamp_f32
        v_rsq_legacy_f32 v_rsq_f32 v_rcp_f64 v_rcp_clamp_f64 v_rsq_f64 v_rsq_clamp_f64
        v_sqrt_f32 v_sqrt_f64 v_sin_f32 v_cos_f32 v_not_b32 v_bfrev_b32 v_ffbh_u32 v_ffbl_b32
        v_ffbh_i32 v_frexp_exp_i32_f64 v_frexp_mant_f64 v_fract_f64 v_frexp_exp_i32_f32
        v_frexp_mant_f32 v_clrexcp v_movreld_b32 v_movrels_b32 v_movrelsd_b32 v_log_legacy_f32
        v_exp_legacy_f32 - - - - - - - - - - - - - v_rcp_f16 v_sqrt_f16
    """,
    "VOPC": """
        v_cmp_f_f32 v_cmp_lt_f32 v_cmp_eq_f32 v_cmp_le_f32 v_cmp_gt_f32 v_cmp_lg_f32
        v_cmp_ge_f32 v_cmp_o_f32 v_cmp_u_f32 v_cmp_nge_f32 v_cmp_nlg_f32 v_cmp_ngt_f32
        v_cmp_nle_f32 v_cmp_neq_f32 v_cmp_nlt_f32 v_cmp_tru_f32 v_cmpx_f_f32 v_cmpx_lt_f32
        v_cmpx_eq_f32 v_cmpx_le_f32 v_cmpx_gt_f32 v_cmpx_lg_f32 v_cmpx_ge_f32 v_cmpx_o_f32
        v_cmpx_u_f32 v_cmpx_nge_f32 v_cmpx_nlg_f32 v_cmpx_ngt_f32 v_cmpx_nle_f32 v_cmpx_neq_f32
        v_cmpx_nlt_f32 v_cmpx_tru_f32 v_cmp_f_f64 v_cmp_lt_f64 v_cmp_eq_f64 v_cmp_le_f64
        v_cmp_gt_f64 v_cmp_lg_f64 v_cmp_ge_f64 v_cmp_o_f64 v_cmp_u_f64 v_cmp_nge_f64
        v_cmp_nlg_f64 v_cmp_ngt_f64 v_cmp_nle_f64 v_cmp_neq_f64 v_cmp_nlt_f64 v_cmp_tru_f64
        v_cmpx_f_f64 v_cmpx_lt_f64 v_cmpx_eq_f64 v_cmpx_le_f64 v_cmpx_gt_f64 v_cmpx_lg_f64
        v_cmpx_ge_f64 v_cmpx_o_f64 v_cmpx_u_f64 v_cmpx_nge_f64 v_cmpx_nlg_f64 v_cmpx_ngt_f64
        v_cmpx_nle_f64 v_cmpx_neq_f64 v_cmpx_nlt_f64 v_cmpx_tru_f64 v_cmps_f_f32 v_cmps_lt_f32
        v_cmps_eq_f32 v_cmps_le_f32 v_cmps_gt_f32 v_cmps_lg_f32 v_cmps_ge_f32 v_cmps_o_f32
        v_cmps_u_f32 v_cmps_nge_f32 v_cmps_nlg_f32 v_cmps_ngt_f32 v_cmps_nle_f32 v_cmps_neq_f32
        v_cmps_nlt_f32 v_cmps_tru_f32 v_cmpsx_f_f32 v_cmpsx_lt_f32 v_cmpsx_eq_f32 v_cmpsx_le_f32
        v_cmpsx_gt_f32 v_cmpsx_lg_f32 v_cmpsx_ge_f32 v_cmpsx_o_f32 v_cmpsx_u_f32 v_cmpsx_nge_f32
        v_cmpsx_nlg_f32 v_cmpsx_ngt_f32 v_cmpsx_nle_f32 v_cmpsx_neq_f32 v_cmpsx_nlt_f32
        v_cmpsx_tru_f32 v_cmps_f_f64 v_cmps_lt_f64 v_cmps_eq_f64 v_cmps_le_f64 v_cmps_gt_f64
        v_cmps_lg_f64 v_cmps_ge_f64 v_cmps_o_f64 v_cmps_u_f64 v_cmps_nge_f64 v_cmps_nlg_f64
        v_cmps_ngt_f64 v_cmps_nle_f64 v_cmps_neq_f64 v_cmps_nlt_f64 v_cmps_tru_f64 v_cmpsx_f_f64
        v_cmpsx_lt_f64 v_cmpsx_eq_f64 v_cmpsx_le_f64 v_cmpsx_gt_f64 v_cmpsx_lg_f64
        v_cmpsx_ge_f64 v_cmpsx_o_f64 v_cmpsx_u_f64 v_cmpsx_nge_f64 v_cmpsx_nlg_f64
        v_cmpsx_ngt_f64 v_cmpsx_nle_f64 v_cmpsx_neq_f64 v_cmpsx_nlt_f64 v_cmpsx_tru_f64
        v_cmp_f_i32 v_cmp_lt_i32 v_cmp_eq_i32 v_cmp_le_i32 v_cmp_gt_i32 v_cmp_lg_i32
        v_cmp_ge_i32 v_cmp_tru_i32 v_cmp_class_f32 v_cmp_lt_i16 v_cmp_eq_i16 v_cmp_le_i16
        v_cmp_gt_i16 v_cmp_ne_i16 v_cmp_ge_i16 - v_cmpx_f_i32 v_cmpx_lt_i32 v_cmpx_eq_i32
        v_cmpx_le_i32 v_cmpx_gt_i32 v_cmpx_lg_i32 v_cmpx_ge_i32 v_cmpx_tru_i32 v_cmpx_class_f32
        - - - - - - - v_cmp_f_i64 v_cmp_lt_i64 v_cmp_eq_i64 v_cmp_le_i64 v_cmp_gt_i64
        v_cmp_lg_i64 v_cmp_ge_i64 v_cmp_tru_i64 v_cmp_class_f64 v_cmp_lt_u16 v_cmp_eq_u16
        v_cmp_le_u16 v_cmp_gt_u16 v_cmp_ne_u16 v_cmp_ge_u16 - v_cmpx_f_i64 v_cmpx_lt_i64
        v_cmpx_eq_i64 v_cmpx_le_i64 v_cmpx_gt_i64 v_cmpx_lg_i64 v_cmpx_ge_i64 v_cmpx_tru_i64
        v_cmpx_class_f64 - - - - - - - v_cmp_f_u32 v_cmp_lt_u32 v_cmp_eq_u32 v_cmp_le_u32
        v_cmp_gt_u32 v_cmp_lg_u32 v_cmp_ge_u32 v_cmp_tru_u32 v_cmp_f_f16 v_cmp_lt_f16
        v_cmp_eq_f16 v_cmp_le_f16 v_cmp_gt_f16 v_cmp_lg_f16 v_cmp_ge_f16 v_cmp_o_f16
        v_cmpx_f_u32 v_cmpx_lt_u32 v_cmpx_eq_u32 v_cmpx_le_u32 v_cmpx_gt_u32 v_cmpx_lg_u32
        v_cmpx_ge_u32 v_cmpx_tru_u32 - - - - - - - - v_cmp_f_u64 v_cmp_lt_u64 v_cmp_eq_u64
        v_cmp_le_u64 v_cmp_gt_u64 v_cmp_lg_u64 v_cmp_ge_u64 v_cmp_tru_u64 - - - - - - - -
        v_cmpx_f_u64 v_cmpx_lt_u64 v_cmpx_eq_u64 v_cmpx_le_u64 v_cmpx_gt_u64 v_cmpx_lg_u64
        v_cmpx_ge_u64 v_cmpx_tru_u64
    """,
    "VINTRP": """
        v_interp_p1_f32 v_interp_p2_f32 v_interp_mov_f32
    """,
    "DS": """
        ds_add_u32 ds_sub_u32 ds_rsub_u32 ds_inc_u32 ds_dec_u32 ds_min_i32 ds_max_i32 ds_min_u32
        ds_max_u32 ds_and_b32 ds_or_b32 ds_xor_b32 ds_mskor_b32 ds_write_b32 ds_write2_b32
        ds_write2st64_b32 ds_cmpst_b32 ds_cmpst_f32 ds_min_f32 ds_max_f32 ds_nop - - -
        ds_gws_sema_release_all ds_gws_init ds_gws_sema_v ds_gws_sema_br ds_gws_sema_p
        ds_gws_barrier ds_write_b8 ds_write_b16 ds_add_rtn_u32 ds_sub_rtn_u32 ds_rsub_rtn_u32
        ds_inc_rtn_u32 ds_dec_rtn_u32 ds_min_rtn_i32 ds_max_rtn_i32 ds_min_rtn_u32
        ds_max_rtn_u32 ds_and_rtn_b32 ds_or_rtn_b32 ds_xor_rtn_b32 ds_mskor_rtn_b32
        ds_wrxchg_rtn_b32 ds_wrxchg2_rtn_b32 ds_wrxchg2st64_rtn_b32 ds_cmpst_rtn_b32
        ds_cmpst_rtn_f32 ds_min_rtn_f32 ds_max_rtn_f32 ds_wrap_rtn_b32 ds_swizzle_b32
        ds_read_b32 ds_read2_b32 ds_read2st64_b32 ds_read_i8 ds_read_u8 ds_read_i16 ds_read_u16
        ds_consume ds_append ds_ordered_count ds_add_u64 ds_sub_u64 ds_rsub_u64 ds_inc_u64
        ds_dec_u64 ds_min_i64 ds_max_i64 ds_min_u64 ds_max_u64 ds_and_b64 ds_or_b64 ds_xor_b64
        ds_mskor_b64 ds_write_b64 ds_write2_b64 ds_write2st64_b64 ds_cmpst_b64 ds_cmpst_f64
        ds_min_f64 ds_max_f64 - - - - - - - - - - - - ds_add_rtn_u64 ds_sub_rtn_u64
        ds_rsub_rtn_u64 ds_inc_rtn_u64 ds_dec_rtn_u64 ds_min_rtn_i64 ds_max_rtn_i64
        ds_min_rtn_u64 ds_max_rtn_u64 ds_and_rtn_b64 ds_or_rtn_b64 ds_xor_rtn_b64
        ds_mskor_rtn_b64 ds_wrxchg_rtn_b64 ds_wrxchg2_rtn_b64 ds_wrxchg2st64_rtn_b64
        ds_cmpst_rtn_b64 ds_cmpst_rtn_f64 ds_min_rtn_f64 ds_max_rtn_f64 - - ds_read_b64
        ds_read2_b64 ds_read2st64_b64 - - - - - ds_condxchg32_rtn_b64 - ds_add_src2_u32
        ds_sub_src2_u32 ds_rsub_src2_u32 ds_inc_src2_u32 ds_dec_src2_u32 ds_min_src2_i32
        ds_max_src2_i32 ds_min_src2_u32 ds_max_src2_u32 ds_and_src2_b32 ds_or_src2_b32
        ds_xor_src2_b32 - ds_write_src2_b32 - - - - ds_min_src2_f32 ds_max_src2_f32 - - - - - -
        - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        ds_add_src2_u64 ds_sub_src2_u64 ds_rsub_src2_u64 ds_inc_src2_u64 ds_dec_src2_u64
        ds_min_src2_i64 ds_max_src2_i64 ds_min_src2_u64 ds_max_src2_u64 ds_and_src2_b64
        ds_or_src2_b64 ds_xor_src2_b64 - ds_write_src2_b64 - - - - ds_min_src2_f64
        ds_max_src2_f64 - - - - - - - - - - ds_write_b96 ds_write_b128 - - - - - - - - - - - - -
        - - - - - - - - - - - - - - - - ds_condxchg32_rtn_b128 ds_read_b96 ds_read_b128
    """,
    "MUBUF": """
        buffer_load_format_x buffer_load_format_xy buffer_load_format_xyz
        buffer_load_format_xyzw buffer_store_format_x buffer_store_format_xy
        buffer_store_format_xyz buffer_store_format_xyzw buffer_load_ubyte buffer_load_sbyte
        buffer_load_ushort buffer_load_sshort buffer_load_dword buffer_load_dwordx2
        buffer_load_dwordx4 buffer_load_dwordx3 - - - - - - - - buffer_store_byte -
        buffer_store_short - buffer_store_dword buffer_store_dwordx2 buffer_store_dwordx4
        buffer_store_dwordx3 - - - - - - - - - - - - - - - - buffer_atomic_swap
        buffer_atomic_cmpswap buffer_atomic_add buffer_atomic_sub - buffer_atomic_smin
        buffer_atomic_umin buffer_atomic_smax buffer_atomic_umax buffer_atomic_and
        buffer_atomic_or buffer_atomic_xor buffer_atomic_inc buffer_atomic_dec
        buffer_atomic_fcmpswap buffer_atomic_fmin buffer_atomic_fmax - - - - - - - - - - - - - -
        - buffer_atomic_swap_x2 buffer_atomic_cmpswap_x2 buffer_atomic_add_x2
        buffer_atomic_sub_x2 - buffer_atomic_smin_x2 buffer_atomic_umin_x2 buffer_atomic_smax_x2
        buffer_atomic_umax_x2 buffer_atomic_and_x2 buffer_atomic_or_x2 buffer_atomic_xor_x2
        buffer_atomic_inc_x2 buffer_atomic_dec_x2 buffer_atomic_fcmpswap_x2
        buffer_atomic_fmin_x2 buffer_atomic_fmax_x2 - - - - - - - - - - - - - - -
        buffer_wbinvl1_sc buffer_wbinvl1
    """,
    "MTBUF": """
        tbuffer_load_format_x tbuffer_load_format_xy tbuffer_load_format_xyz
        tbuffer_load_format_xyzw tbuffer_store_format_x tbuffer_store_format_xy
        tbuffer_store_format_xyz tbuffer_store_format_xyzw
    """,
    "MIMG": """
        image_load image_load_mip image_load_pck image_load_pck_sgn image_load_mip_pck
        image_load_mip_pck_sgn - - image_store image_store_mip image_store_pck
        image_store_mip_pck - - image_get_resinfo image_atomic_swap image_atomic_cmpswap
        image_atomic_add image_atomic_sub - image_atomic_smin image_atomic_umin
        image_atomic_smax image_atomic_umax image_atomic_and image_atomic_or image_atomic_xor
        image_atomic_inc image_atomic_dec image_atomic_fcmpswap image_atomic_fmin
        image_atomic_fmax image_sample image_sample_cl image_sample_d image_sample_d_cl
        image_sample_l image_sample_b image_sample_b_cl image_sample_lz image_sample_c
        image_sample_c_cl image_sample_c_d image_sample_c_d_cl image_sample_c_l image_sample_c_b
        image_sample_c_b_cl image_sample_c_lz image_sample_o image_sample_cl_o image_sample_d_o
        image_sample_d_cl_o image_sample_l_o image_sample_b_o image_sample_b_cl_o
        image_sample_lz_o image_sample_c_o image_sample_c_cl_o image_sample_c_d_o
        image_sample_c_d_cl_o image_sample_c_l_o image_sample_c_b_o image_sample_c_b_cl_o
        image_sample_c_lz_o image_gather4 image_gather4_cl - - image_gather4_l image_gather4_b
        image_gather4_b_cl image_gather4_lz image_gather4_c image_gather4_c_cl - -
        image_gather4_c_l image_gather4_c_b image_gather4_c_b_cl image_gather4_c_lz
        image_gather4_o image_gather4_cl_o - - image_gather4_l_o image_gather4_b_o
        image_gather4_b_cl_o image_gather4_lz_o image_gather4_c_o image_gather4_c_cl_o - -
        image_gather4_c_l_o image_gather4_c_b_o image_gather4_c_b_cl_o image_gather4_c_lz_o
        image_get_lod - - - - - - - image_sample_cd image_sample_cd_cl image_sample_c_cd
        image_sample_c_cd_cl image_sample_cd_o image_sample_cd_cl_o image_sample_c_cd_o
        image_sample_c_cd_cl_o
    """,
    "VOP3": """
        v_cmp_f_f32 v_cmp_lt_f32 v_cmp_eq_f32 v_cmp_le_f32 v_cmp_gt_f32 v_cmp_lg_f32
        v_cmp_ge_f32 v_cmp_o_f32 v_cmp_u_f32 v_cmp_nge_f32 v_cmp_nlg_f32 v_cmp_ngt_f32
        v_cmp_nle_f32 v_cmp_neq_f32 v_cmp_nlt_f32 v_cmp_tru_f32 v_cmpx_f_f32 v_cmpx_lt_f32
        v_cmpx_eq_f32 v_cmpx_le_f32 v_cmpx_gt_f32 v_cmpx_lg_f32 v_cmpx_ge_f32 v_cmpx_o_f32
        v_cmpx_u_f32 v_cmpx_nge_f32 v_cmpx_nlg_f32 v_cmpx_ngt_f32 v_cmpx_nle_f32 v_cmpx_neq_f32
        v_cmpx_nlt_f32 v_cmpx_tru_f32 v_cmp_f_f64 v_cmp_lt_f64 v_cmp_eq_f64 v_cmp_le_f64
        v_cmp_gt_f64 v_cmp_lg_f64 v_cmp_ge_f64 v_cmp_o_f64 v_cmp_u_f64 v_cmp_nge_f64
        v_cmp_nlg_f64 v_cmp_ngt_f64 v_cmp_nle_f64 v_cmp_neq_f64 v_cmp_nlt_f64 v_cmp_tru_f64
        v_cmpx_f_f64 v_cmpx_lt_f64 v_cmpx_eq_f64 v_cmpx_le_f64 v_cmpx_gt_f64 v_cmpx_lg_f64
        v_cmpx_ge_f64 v_cmpx_o_f64 v_cmpx_u_f64 v_cmpx_nge_f64 v_cmpx_nlg_f64 v_cmpx_ngt_f64
        v_cmpx_nle_f64 v_cmpx_neq_f64 v_cmpx_nlt_f64 v_cmpx_tru_f64 v_cmps_f_f32 v_cmps_lt_f32
        v_cmps_eq_f32 v_cmps_le_f32 v_cmps_gt_f32 v_cmps_lg_f32 v_cmps_ge_f32 v_cmps_o_f32
        v_cmps_u_f32 v_cmps_nge_f32 v_cmps_nlg_f32 v_cmps_ngt_f32 v_cmps_nle_f32 v_cmps_neq_f32
        v_cmps_nlt_f32 v_cmps_tru_f32 v_cmpsx_f_f32 v_cmpsx_lt_f32 v_cmpsx_eq_f32 v_cmpsx_le_f32
        v_cmpsx_gt_f32 v_cmpsx_lg_f32 v_cmpsx_ge_f32 v_cmpsx_o_f32 v_cmpsx_u_f32 v_cmpsx_nge_f32
        v_cmpsx_nlg_f32 v_cmpsx_ngt_f32 v_cmpsx_nle_f32 v_cmpsx_neq_f32 v_cmpsx_nlt_f32
        v_cmpsx_tru_f32 v_cmps_f_f64 v_cmps_lt_f64 v_cmps_eq_f64 v_cmps_le_f64 v_cmps_gt_f64
        v_cmps_lg_f64 v_cmps_ge_f64 v_cmps_o_f64 v_cmps_u_f64 v_cmps_nge_f64 v_cmps_nlg_f64
        v_cmps_ngt_f64 v_cmps_nle_f64 v_cmps_neq_f64 v_cmps_nlt_f64 v_cmps_tru_f64 v_cmpsx_f_f64
        v_cmpsx_lt_f64 v_cmpsx_eq_f64 v_cmpsx_le_f64 v_cmpsx_gt_f64 v_cmpsx_lg_f64
        v_cmpsx_ge_f64 v_cmpsx_o_f64 v_cmpsx_u_f64 v_cmpsx_nge_f64 v_cmpsx_nlg_f64
        v_cmpsx_ngt_f64 v_cmpsx_nle_f64 v_cmpsx_neq_f64 v_cmpsx_nlt_f64 v_cmpsx_tru_f64
        v_cmp_f_i32 v_cmp_lt_i32 v_cmp_eq_i32 v_cmp_le_i32 v_cmp_gt_i32 v_cmp_lg_i32
        v_cmp_ge_i32 v_cmp_tru_i32 v_cmp_class_f32 v_cmp_lt_i16 v_cmp_eq_i16 v_cmp_le_i16
        v_cmp_gt_i16 v_cmp_ne_i16 v_cmp_ge_i16 - v_cmpx_f_i32 v_cmpx_lt_i32 v_cmpx_eq_i32
        v_cmpx_le_i32 v_cmpx_gt_i32 v_cmpx_lg_i32 v_cmpx_ge_i32 v_cmpx_tru_i32 v_cmpx_class_f32
        - - - - - - - v_cmp_f_i64 v_cmp_lt_i64 v_cmp_eq_i64 v_cmp_le_i64 v_cmp_gt_i64
        v_cmp_lg_i64 v_cmp_ge_i64 v_cmp_tru_i64 v_cmp_class_f64 v_cmp_lt_u16 v_cmp_eq_u16
        v_cmp_le_u16 v_cmp_gt_u16 v_cmp_ne_u16 v_cmp_ge_u16 - v_cmpx_f_i64 v_cmpx_lt_i64
        v_cmpx_eq_i64 v_cmpx_le_i64 v_cmpx_gt_i64 v_cmpx_lg_i64 v_cmpx_ge_i64 v_cmpx_tru_i64
        v_cmpx_class_f64 - - - - - - - v_cmp_f_u32 v_cmp_lt_u32 v_cmp_eq_u32 v_cmp_le_u32
        v_cmp_gt_u32 v_cmp_lg_u32 v_cmp_ge_u32 v_cmp_tru_u32 v_cmp_f_f16 v_cmp_lt_f16
        v_cmp_eq_f16 v_cmp_le_f16 v_cmp_gt_f16 v_cmp_lg_f16 v_cmp_ge_f16 v_cmp_o_f16
        v_cmpx_f_u32 v_cmpx_lt_u32 v_cmpx_eq_u32 v_cmpx_le_u32 v_cmpx_gt_u32 v_cmpx_lg_u32
        v_cmpx_ge_u32 v_cmpx_tru_u32 - - - - - - - - v_cmp_f_u64 v_cmp_lt_u64 v_cmp_eq_u64
        v_cmp_le_u64 v_cmp_gt_u64 v_cmp_lg_u64 v_cmp_ge_u64 v_cmp_tru_u64 - - - - - - - -
        v_cmpx_f_u64 v_cmpx_lt_u64 v_cmpx_eq_u64 v_cmpx_le_u64 v_cmpx_gt_u64 v_cmpx_lg_u64
        v_cmpx_ge_u64 v_cmpx_tru_u64 - - - - - - - - v_cndmask_b32 v_readlane_b32
        v_writelane_b32 v_add_f32 v_sub_f32 v_subrev_f32 v_mac_legacy_f32 v_mul_legacy_f32
        v_mul_f32 v_mul_i32_i24 v_mul_hi_i32_i24 v_mul_u32_u24 v_mul_hi_u32_u24 v_min_legacy_f32
        v_max_legacy_f32 v_min_f32 v_max_f32 v_min_i32 v_max_i32 v_min_u32 v_max_u32 v_lshr_b32
        v_lshrrev_b32 v_ashr_i32 v_ashrrev_i32 v_lshl_b32 v_lshlrev_b32 v_and_b32 v_or_b32
        v_xor_b32 v_bfm_b32 v_mac_f32 v_madmk_f32 v_madak_f32 v_bcnt_u32_b32 v_mbcnt_lo_u32_b32
        v_mbcnt_hi_u32_b32 v_add_i32 v_sub_i32 v_subrev_i32 v_addc_u32 v_subb_u32 v_subbrev_u32
        v_ldexp_f32 v_cvt_pkaccum_u8_f32 v_cvt_pknorm_i16_f32 v_cvt_pknorm_u16_f32
        v_cvt_pkrtz_f16_f32 v_cvt_pk_u16_u32 v_cvt_pk_i16_i32 v_add_f16 v_sub_f16 v_subrev_f16
        v_mul_f16 - - - v_max_f16 v_min_f16 v_ldexp_f16 - - - - v_mad_legacy_f32 v_mad_f32
        v_mad_i32_i24 v_mad_u32_u24 v_cubeid_f32 v_cubesc_f32 v_cubetc_f32 v_cubema_f32
        v_bfe_u32 v_bfe_i32 v_bfi_b32 v_fma_f32 v_fma_f64 v_lerp_u8 v_alignbit_b32
        v_alignbyte_b32 v_mullit_f32 v_min3_f32 v_min3_i32 v_min3_u32 v_max3_f32 v_max3_i32
        v_max3_u32 v_med3_f32 v_med3_i32 v_med3_u32 v_sad_u8 v_sad_hi_u8 v_sad_u16 v_sad_u32
        v_cvt_pk_u8_f32 v_div_fixup_f32 v_div_fixup_f64 v_lshl_b64 v_lshr_b64 v_ashr_i64
        v_add_f64 v_mul_f64 v_min_f64 v_max_f64 v_ldexp_f64 v_mul_lo_u32 v_mul_hi_u32
        v_mul_lo_i32 v_mul_hi_i32 v_div_scale_f32 v_div_scale_f64 v_div_fmas_f32 v_div_fmas_f64
        v_msad_u8 v_qsad_u8 v_mqsad_u8 v_trig_preop_f64 v_mqsad_u32_u8 v_mad_u64_u32
        v_mad_i64_i32 - - - - - - - - v_nop v_mov_b32 v_readfirstlane_b32 v_cvt_i32_f64
        v_cvt_f64_i32 v_cvt_f32_i32 v_cvt_f32_u32 v_cvt_u32_f32 v_cvt_i32_f32 v_mov_fed_b32
        v_cvt_f16_f32 v_cvt_f32_f16 v_cvt_rpi_i32_f32 v_cvt_flr_i32_f32 v_cvt_off_f32_i4
        v_cvt_f32_f64 v_cvt_f64_f32 v_cvt_f32_ubyte0 v_cvt_f32_ubyte1 v_cvt_f32_ubyte2
        v_cvt_f32_ubyte3 v_cvt_u32_f64 v_cvt_f64_u32 v_trunc_f64 v_ceil_f64 v_rndne_f64
        v_floor_f64 - - - - - v_fract_f32 v_trunc_f32 v_ceil_f32 v_rndne_f32 v_floor_f32
        v_exp_f32 v_log_clamp_f32 v_log_f32 v_rcp_clamp_f32 v_rcp_legacy_f32 v_rcp_f32
        v_rcp_iflag_f32 v_rsq_clamp_f32 v_rsq_legacy_f32 v_rsq_f32 v_rcp_f64 v_rcp_clamp_f64
        v_rsq_f64 v_rsq_clamp_f64 v_sqrt_f32 v_sqrt_f64 v_sin_f32 v_cos_f32 v_not_b32
        v_bfrev_b32 v_ffbh_u32 v_ffbl_b32 v_ffbh_i32 v_frexp_exp_i32_f64 v_frexp_mant_f64
        v_fract_f64 v_frexp_exp_i32_f32 v_frexp_mant_f32 v_clrexcp v_movreld_b32 v_movrels_b32
        v_movrelsd_b32 v_log_legacy_f32 v_exp_legacy_f32 - - - - - - - - - - - - - v_rcp_f16
        v_sqrt_f16 - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        v_add_nc_u16 - - - v_lshrrev_b16 v_ashrrev_i16 - - - - v_add_nc_i16 v_sub_nc_i16 -
        v_sub_co_u32 - - - v_lshlrev_b16 - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        - - - - - - - - - - - - - - - - v_mad_f16 - - - - v_lshl_add_u32 v_add_lshl_u32 - - - -
        - - - - - v_min3_f16 - - v_max3_f16 - - v_med3_f16 - - - - - - v_mad_i16 - - - - - - - -
        - - - - - - v_add3_u32 - v_lshl_or_b32 - v_and_or_b32 v_or3_b32
    """,
}


def _load(text):
    return [None if tok == "-" else tok for tok in text.split()]


OPS = {enc: _load(text) for enc, text in _OP_TEXT.items()}
OPS["EXP"] = ["exp"]


def op_name(enc, op):
    table = OPS.get(enc, [])
    if 0 <= op < len(table):
        return table[op]
    return None


def bits(value, hi, lo):
    return (value >> lo) & ((1 << (hi - lo + 1)) - 1)


def classify(word):
    for enc, width, value in ENCODINGS:
        if (word >> (32 - width)) == value:
            return enc
    return None


FLOAT_CONSTS = {240: "0.5", 241: "-0.5", 242: "1.0", 243: "-1.0", 244: "2.0",
                245: "-2.0", 246: "4.0", 247: "-4.0", 248: "0.15915494"}
SPECIAL_SGPR = {104: "flat_scratch_lo", 105: "flat_scratch_hi", 106: "vcc_lo",
                107: "vcc_hi", 108: "tba_lo", 109: "tba_hi", 110: "tma_lo", 111: "tma_hi",
                124: "m0", 126: "exec_lo", 127: "exec_hi", 251: "vccz", 252: "execz",
                253: "scc", 254: "lds_direct"}
PAIR_NAMES = {104: "flat_scratch", 106: "vcc", 108: "tba", 110: "tma", 126: "exec"}


def reg_range(prefix, first, width):
    if width == 1:
        return f"{prefix}{first}"
    return f"{prefix}[{first}:{first + width - 1}]"


def sgpr(code, width=1):
    if width == 2 and code in PAIR_NAMES:
        return PAIR_NAMES[code]
    if width == 1 and code in SPECIAL_SGPR:
        return SPECIAL_SGPR[code]
    if 112 <= code <= 123:
        return reg_range("ttmp", code - 112, width)
    if code < 104:
        return reg_range("s", code, width)
    return f"<reserved {code}>"


def vgpr(index, width=1):
    return reg_range("v", index, width)


def lit_text(lit):
    return "<literal>" if lit is None else f"0x{lit:x}"


def scalar_src(code, width=1, lit=None):
    """Scalar source field (SSRC, 8 bits): SGPR, special, inline constant, literal."""
    if code == 255:
        return lit_text(lit)
    if 128 <= code <= 192:
        return str(code - 128)
    if 193 <= code <= 208:
        return str(-(code - 192))
    if code in FLOAT_CONSTS:
        return FLOAT_CONSTS[code]
    return sgpr(code, width)


def vop_src(code, width=1, lit=None):
    """Source field of a VOP encoding (9 bits): VGPR at 256+, else scalar form."""
    if code >= 256:
        return vgpr(code - 256, width)
    return scalar_src(code, width, lit)


def scalar_widths(name, nsrc):
    """(dst_width, [src widths]) in dwords for SOP ops, from the mnemonic."""
    wide = 2 if re.search(r"_(b|i|u)64$", name) else 1
    dst, srcs = wide, [wide] * nsrc
    if nsrc == 2 and re.search(r"lshl|lshr|ashr|bfe|bitcmp|bfm", name):
        srcs[1] = 1
    if re.search(r"(bcnt[01]|ff[01]|flbit)_i32", name):
        dst = 1
    return dst, srcs


def _w(token):
    return 2 if token.endswith("64") else 1


def vec_widths(name, nsrc):
    """(dst_width, [src widths]) in dwords for VOP ops, from the mnemonic."""
    m = re.match(r"v_cvt_([a-z0-9]+)_([a-z0-9]+)$", name)
    if m:
        return _w(m.group(1)), [_w(m.group(2))] * nsrc
    dst = _w(name.rsplit("_", 1)[-1])
    srcs = [dst] * nsrc
    if re.search(r"ldexp|preop|class", name) and nsrc >= 2:
        srcs[1:] = [1] * (nsrc - 1)
    if "frexp_exp_i32_f64" in name:
        dst = 1
    if re.search(r"_[iu]64_[iu]32$", name):
        dst, srcs = 2, [1, 1, 2][:nsrc]
    return dst, srcs


THREE_SRC = re.compile(
    r"mad|fma|div_fixup|bfe_|bfi|alignbit|alignbyte|lerp|sad|med3|min3|max3|or3|xor3"
    r"|cube|mullit|cndmask|addc|subb|subbrev|div_scale")
VOP3B_NAMES = {"v_add_i32", "v_addc_u32", "v_sub_i32", "v_subb_u32", "v_subrev_i32",
               "v_subbrev_u32", "v_div_scale_f32", "v_div_scale_f64", "v_mad_u64_u32",
               "v_mad_i64_i32"}
SIMM_SOPP = {"s_nop", "s_sleep", "s_setprio", "s_sendmsg", "s_sendmsghalt", "s_trap",
             "s_sethalt", "s_setkill", "s_incperflevel", "s_decperflevel", "s_ttracedata"}
MODS_VOP3_OMOD = {1: "mul:2", 2: "mul:4", 3: "div:2"}


def _unknown(enc, op, needs_lit=False):
    return Res(f"<unknown {enc} op={op}>", [], [], needs_lit)


def _apply_mods(text, neg, absolute):
    if absolute:
        text = f"|{text}|"
    if neg:
        text = "-" + text
    return text


def _sop1(w, lit, pc):
    s0, op, sdst = bits(w, 7, 0), bits(w, 15, 8), bits(w, 22, 16)
    needs = s0 == 255
    name = op_name("SOP1", op)
    if name is None:
        return _unknown("SOP1", op, needs)
    dst_w, src_w = scalar_widths(name, 1)
    if name == "s_getpc_b64":
        return Res(name, [sgpr(sdst, 2)], [], False)
    return Res(name, [scalar_src(sdst, dst_w), scalar_src(s0, src_w[0], lit)], [], needs)


def _sop2(w, lit, pc):
    s0, s1, sdst, op = bits(w, 7, 0), bits(w, 15, 8), bits(w, 22, 16), bits(w, 29, 23)
    needs = 255 in (s0, s1)
    name = op_name("SOP2", op)
    if name is None:
        return _unknown("SOP2", op, needs)
    dst_w, src_w = scalar_widths(name, 2)
    ops = [scalar_src(sdst, dst_w), scalar_src(s0, src_w[0], lit),
           scalar_src(s1, src_w[1], lit)]
    return Res(name, ops, [], needs)


def _sopk(w, lit, pc):
    sdst, op, simm = bits(w, 22, 16), bits(w, 27, 23), bits(w, 15, 0)
    name = op_name("SOPK", op)
    if name is None:
        return _unknown("SOPK", op)
    signed = simm - 0x10000 if simm & 0x8000 else simm
    if name == "s_setreg_imm32_b32":
        return Res(name, [f"hwreg(0x{simm:x})", lit_text(lit)], [], True)
    if name.startswith("s_cmpk"):
        return Res(name, [scalar_src(sdst), str(signed)], [], False)
    if name.startswith(("s_movk", "s_cmovk", "s_addk", "s_mulk")):
        return Res(name, [sgpr(sdst), str(signed)], [], False)
    return Res(name, [sgpr(sdst), f"0x{simm:x}"], [], False)


def _sopc(w, lit, pc):
    s0, s1, op = bits(w, 7, 0), bits(w, 15, 8), bits(w, 22, 16)
    needs = 255 in (s0, s1)
    name = op_name("SOPC", op)
    if name is None:
        return _unknown("SOPC", op, needs)
    _, src_w = scalar_widths(name, 2)
    return Res(name, [scalar_src(s0, src_w[0], lit), scalar_src(s1, src_w[1], lit)], [], needs)


def _waitcnt_text(simm):
    vmcnt = (simm & 0xF) | ((simm >> 10) & 0x30)
    expcnt = (simm >> 4) & 0x7
    lgkmcnt = (simm >> 8) & 0xF
    return f"vmcnt({vmcnt}) expcnt({expcnt}) lgkmcnt({lgkmcnt})"


def _sopp(w, lit, pc):
    simm, op = bits(w, 15, 0), bits(w, 22, 16)
    name = op_name("SOPP", op)
    if name is None:
        return _unknown("SOPP", op)
    if name == "s_waitcnt":
        return Res(name, [_waitcnt_text(simm)], [], False)
    if name.startswith(("s_branch", "s_cbranch")):
        delta = simm - 0x10000 if simm & 0x8000 else simm
        return Res(name, [f"dw{pc + 1 + delta}"], [f"; simm16={delta:+d}"], False)
    if name in SIMM_SOPP:
        return Res(name, [f"0x{simm:x}"], [], False)
    return Res(name, [], [], False)


def _smrd(w, lit, pc):
    sbase, sdst, op = bits(w, 14, 9), bits(w, 21, 15), bits(w, 26, 22)
    imm, offset = bits(w, 8, 8), bits(w, 7, 0)
    name = op_name("SMRD", op)
    if name is None:
        return _unknown("SMRD", op)
    if name.startswith("s_dcache"):
        return Res(name, [], [], False)
    if name in ("s_memtime", "s_memrealtime"):
        return Res(name, [sgpr(sdst, 2)], [], False)
    m = re.search(r"dwordx(\d+)$", name)
    count = int(m.group(1)) if m else 1
    base_w = 4 if "buffer" in name else 2
    off_text = f"0x{offset:x}" if imm else scalar_src(offset)
    return Res(name, [sgpr(sdst, count), sgpr(sbase * 2, base_w), off_text], [], False)


def _vintrp(w, lit, pc):
    vsrc, chan, attr, op, vdst = bits(w, 7, 0), bits(w, 9, 8), bits(w, 15, 10), \
        bits(w, 17, 16), bits(w, 25, 18)
    name = op_name("VINTRP", op)
    if name is None:
        return _unknown("VINTRP", op)
    attr_text = f"attr{attr}.{'xyzw'[chan]}"
    if name == "v_interp_mov_f32":
        sel = {0: "p10", 1: "p20", 2: "p0"}.get(vsrc, f"<reserved {vsrc}>")
        return Res(name, [vgpr(vdst), sel, attr_text], [], False)
    return Res(name, [vgpr(vdst), vgpr(vsrc), attr_text], [], False)


def _vop1(w, lit, pc):
    s0, op, vdst = bits(w, 8, 0), bits(w, 16, 9), bits(w, 24, 17)
    needs = s0 == 255
    name = op_name("VOP1", op)
    if name is None:
        return _unknown("VOP1", op, needs)
    if name == "v_nop":
        return Res(name, [], [], False)
    dst_w, src_w = vec_widths(name, 1)
    if name == "v_readfirstlane_b32":
        dst = sgpr(vdst)
    else:
        dst = vgpr(vdst, dst_w)
    return Res(name, [dst, vop_src(s0, src_w[0], lit)], [], needs)


def _vopc(w, lit, pc):
    s0, vsrc1, op = bits(w, 8, 0), bits(w, 16, 9), bits(w, 24, 17)
    needs = s0 == 255
    name = op_name("VOPC", op)
    if name is None:
        return _unknown("VOPC", op, needs)
    _, src_w = vec_widths(name, 2)
    dst = "exec" if "cmpx" in name else "vcc"
    return Res(name, [dst, vop_src(s0, src_w[0], lit), vgpr(vsrc1, src_w[1])], [], needs)


def _vop2(w, lit, pc):
    s0, vsrc1, vdst, op = bits(w, 8, 0), bits(w, 16, 9), bits(w, 24, 17), bits(w, 30, 25)
    name = op_name("VOP2", op)
    needs = s0 == 255
    if name is None:
        return _unknown("VOP2", op, needs)
    if name == "v_readlane_b32":
        return Res(name, [sgpr(vdst), vop_src(s0), scalar_src(vsrc1)], [], needs)
    if name == "v_writelane_b32":
        return Res(name, [vgpr(vdst), vop_src(s0, 1, lit), scalar_src(vsrc1)], [], needs)
    if name in ("v_madmk_f32", "v_madak_f32"):
        if s0 == 255:
            raise DecodeError(f"{name} at dword {pc}: src0 literal plus K literal")
        return Res(name, [vgpr(vdst), vop_src(s0, 1, lit), vgpr(vsrc1), lit_text(lit)],
                   [], True)
    if name in ("v_add_i32", "v_sub_i32", "v_subrev_i32"):
        return Res(name, [vgpr(vdst), "vcc", vop_src(s0, 1, lit), vgpr(vsrc1)], [], needs)
    if name in ("v_addc_u32", "v_subb_u32", "v_subbrev_u32"):
        return Res(name, [vgpr(vdst), "vcc", vop_src(s0, 1, lit), vgpr(vsrc1), "vcc"],
                   [], needs)
    if name == "v_cndmask_b32":
        return Res(name, [vgpr(vdst), vop_src(s0, 1, lit), vgpr(vsrc1), "vcc"], [], needs)
    dst_w, src_w = vec_widths(name, 2)
    return Res(name, [vgpr(vdst, dst_w), vop_src(s0, src_w[0], lit),
                      vgpr(vsrc1, src_w[1])], [], needs)


def _vop3_arity(op, name):
    if 384 <= op < 384 + len(OPS["VOP1"]):
        return 1
    return 3 if THREE_SRC.search(name) else 2


def _vop3(w, lit, pc):
    vdst, absm, clamp, sdst = bits(w, 7, 0), bits(w, 10, 8), bits(w, 11, 11), bits(w, 14, 8)
    op = bits(w, 25, 17) | (bits(w, 16, 16) << 9)
    srcs_raw = [bits(w, 40, 32), bits(w, 49, 41), bits(w, 58, 50)]
    omod, neg = bits(w, 60, 59), bits(w, 63, 61)
    name = op_name("VOP3", op)
    if name is None:
        return _unknown("VOP3", op)
    n = _vop3_arity(op, name)
    if 255 in srcs_raw[:n]:
        raise DecodeError(f"{name} at dword {pc}: literal constant in VOP3 encoding "
                          "(no literal dword exists on GCN1.1)")
    dst_w, src_w = vec_widths(name, n)
    if op < 256:
        dst = "exec" if "cmpx" in name else sgpr(vdst, 2)
        ops = [dst]
    elif name in VOP3B_NAMES:
        ops = [vgpr(vdst, dst_w), sgpr(sdst, 2)]
    elif name in ("v_readlane_b32", "v_readfirstlane_b32"):
        ops = [sgpr(vdst)]
    else:
        ops = [vgpr(vdst, dst_w)]
    for i in range(n):
        text = vop_src(srcs_raw[i], src_w[i])
        ops.append(_apply_mods(text, (neg >> i) & 1, (absm >> i) & 1))
    mods = []
    if clamp:
        mods.append("clamp")
    if omod:
        mods.append(MODS_VOP3_OMOD[omod])
    return Res(name, ops, mods, False)


def _ds(w, lit, pc):
    off0, off1, gds = bits(w, 7, 0), bits(w, 15, 8), bits(w, 17, 17)
    op, addr, data0 = bits(w, 25, 18), bits(w, 39, 32), bits(w, 47, 40)
    data1, vdst = bits(w, 55, 48), bits(w, 63, 56)
    name = op_name("DS", op)
    if name is None:
        return _unknown("DS", op)
    width = next((n for tok, n in (("b128", 4), ("b96", 3), ("b64", 2), ("u64", 2),
                                   ("i64", 2), ("f64", 2)) if tok in name), 1)
    dual = bool(re.search(r"(read|write|wrxchg)2", name))
    ops = []
    if "read" in name or "rtn" in name:
        ops.append(vgpr(vdst, width * (2 if dual and "read" in name else 1)))
    ops.append(vgpr(addr))
    if "read" not in name:
        ops.append(vgpr(data0, width))
        if dual or "cmpst" in name:
            ops.append(vgpr(data1, width))
    mods = []
    if dual:
        mods += [f"offset0:{off0}", f"offset1:{off1}"]
    elif off0 | (off1 << 8):
        mods.append(f"offset:{off0 | (off1 << 8)}")
    if gds:
        mods.append("gds")
    return Res(name, ops, mods, False)


def _data_dwords(name):
    m = re.search(r"dwordx(\d+)$", name) or re.search(r"_x(\d)$", name)
    if m:
        return int(m.group(1))
    for suffix, n in (("xyzw", 4), ("xyz", 3), ("xy", 2)):
        if name.endswith(suffix):
            return n
    if name.endswith("_b64") or name.endswith("_u64") or name.endswith("_i64"):
        return 2
    return 1


def _buffer_ops(enc, w, name):
    offset, offen, idxen = bits(w, 11, 0), bits(w, 12, 12), bits(w, 13, 13)
    glc, addr64, lds = bits(w, 14, 14), bits(w, 15, 15), bits(w, 16, 16)
    vaddr, vdata, srsrc = bits(w, 39, 32), bits(w, 47, 40), bits(w, 52, 48)
    slc, tfe, soffset = bits(w, 54, 54), bits(w, 55, 55), bits(w, 63, 56)
    n_addr = 2 * addr64 + offen + idxen
    addr_text = vgpr(vaddr, n_addr) if n_addr else "off"
    ops = [vgpr(vdata, _data_dwords(name)), addr_text, sgpr(srsrc * 4, 4),
           scalar_src(soffset)]
    mods = []
    if offen:
        mods.append("offen")
    if idxen:
        mods.append("idxen")
    if offset:
        mods.append(f"offset:{offset}")
    for flag, text in ((addr64, "addr64"), (glc, "glc"), (slc, "slc"), (tfe, "tfe"),
                       (lds, "lds")):
        if flag:
            mods.append(text)
    return ops, mods


def _mubuf(w, lit, pc):
    op = bits(w, 24, 18)
    name = op_name("MUBUF", op)
    if name is None:
        return _unknown("MUBUF", op)
    ops, mods = _buffer_ops("MUBUF", w, name)
    return Res(name, ops, mods, False)


def _mtbuf(w, lit, pc):
    op, dfmt, nfmt = bits(w, 18, 16), bits(w, 22, 19), bits(w, 25, 23)
    name = op_name("MTBUF", op)
    if name is None:
        return _unknown("MTBUF", op)
    ops, mods = _buffer_ops("MTBUF", w, name)
    mods = [f"dfmt:{dfmt}", f"nfmt:{nfmt}"] + mods
    return Res(name, ops, mods, False)


def _mimg(w, lit, pc):
    dmask, op = bits(w, 11, 8), bits(w, 24, 18)
    vaddr, vdata, srsrc, ssamp = bits(w, 39, 32), bits(w, 47, 40), bits(w, 52, 48), \
        bits(w, 57, 53)
    name = op_name("MIMG", op)
    if name is None:
        return _unknown("MIMG", op)
    count = max(1, bin(dmask).count("1"))
    ops = [vgpr(vdata, count), f"v{vaddr}..", sgpr(srsrc * 4, 8)]
    if "sample" in name or "gather" in name:
        ops.append(sgpr(ssamp * 4, 4))
    mods = [f"dmask:0x{dmask:x}"]
    for flag, text in ((bits(w, 12, 12), "unorm"), (bits(w, 13, 13), "glc"),
                       (bits(w, 14, 14), "da"), (bits(w, 15, 15), "r128"),
                       (bits(w, 16, 16), "tfe"), (bits(w, 17, 17), "lwe"),
                       (bits(w, 25, 25), "slc")):
        if flag:
            mods.append(text)
    return Res(name, ops, mods, False)


def _exp_target(target):
    if target <= 7:
        return f"mrt{target}"
    if target == 8:
        return "mrtz"
    if target == 9:
        return "null"
    if 12 <= target <= 15:
        return f"pos{target - 12}"
    if 32 <= target <= 63:
        return f"param{target - 32}"
    return f"<reserved target {target}>"


def _exp(w, lit, pc):
    en, target = bits(w, 3, 0), bits(w, 9, 4)
    compr, done, vm = bits(w, 10, 10), bits(w, 11, 11), bits(w, 12, 12)
    srcs = [bits(w, 39, 32), bits(w, 47, 40), bits(w, 55, 48), bits(w, 63, 56)]
    ops = []
    if compr:
        ops.append(vgpr(srcs[0]) if en & 0x3 else "off")
        ops.append(vgpr(srcs[1]) if en & 0xC else "off")
    else:
        ops += [vgpr(srcs[i]) if (en >> i) & 1 else "off" for i in range(4)]
    mods = []
    if compr:
        mods.append("compr")
    if done:
        mods.append("done")
    if vm:
        mods.append("vm")
    return Res(f"exp {_exp_target(target)}", ops, mods, False)


def _decoder(enc):
    return {
        "SOP1": _sop1, "SOP2": _sop2, "SOPK": _sopk, "SOPC": _sopc, "SOPP": _sopp,
        "SMRD": _smrd, "VOP1": _vop1, "VOPC": _vopc, "VOP2": _vop2, "VOP3": _vop3,
        "VINTRP": _vintrp, "DS": _ds, "MUBUF": _mubuf, "MTBUF": _mtbuf, "MIMG": _mimg,
        "EXP": _exp,
    }[enc]


def decode_at(words, i):
    """Decode the instruction at dword i. Returns (enc, Res, dword_count)."""
    w0 = words[i]
    enc = classify(w0)
    if enc is None:
        raise DecodeError(f"dword {i}: unknown encoding word 0x{w0:08x}")
    if enc in UNSUPPORTED_ENC:
        raise DecodeError(f"dword {i}: encoding {enc} is not a GCN1.1 encoding")
    if enc in ENC64:
        if i + 1 >= len(words):
            raise DecodeError(f"dword {i}: truncated 64-bit {enc} instruction")
        w, count = w0 | (words[i + 1] << 32), 2
    else:
        w, count = w0, 1
    decode = _decoder(enc)
    res = decode(w, None, i)
    if res.needs_lit:
        if i + count >= len(words):
            raise DecodeError(f"dword {i}: literal constant dword missing at end of input")
        res = decode(w, words[i + count], i)
        count += 1
    return enc, res, count


def format_insn(res):
    text = res.name
    if res.ops:
        text += " " + ", ".join(res.ops)
    if res.mods:
        text += " " + " ".join(res.mods)
    return text


def disassemble(words, all_code=False):
    """Yield (dword_index, raw_words, Res) until s_endpgm (unless all_code)."""
    i = 0
    while i < len(words):
        _, res, count = decode_at(words, i)
        yield i, words[i:i + count], res
        i += count
        if res.name == "s_endpgm" and not all_code:
            return


def parse_hex_dwords(text):
    words = []
    for tok in text.split():
        if not re.fullmatch(r"(0x)?[0-9a-fA-F]{1,8}", tok):
            raise ValueError(f"not a 32-bit hex dword: {tok!r}")
        words.append(int(tok, 16) & 0xFFFFFFFF)
    if not words:
        raise ValueError("--hex is empty")
    return words


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--hex", help='space-separated little-endian dwords, e.g. "beeb03ff 0000000b"')
    source.add_argument("--bin", metavar="FILE", help="raw little-endian shader bytes")
    parser.add_argument("--offset", type=int, default=0, help="byte offset into --bin (default 0)")
    parser.add_argument("--all", action="store_true",
                        help="decode past s_endpgm to the end of input or OrbShdr")
    args = parser.parse_args(argv)

    try:
        if args.hex is not None:
            data = b"".join(struct.pack("<I", w) for w in parse_hex_dwords(args.hex))
        else:
            if args.offset < 0:
                raise ValueError("--offset must be non-negative")
            with open(args.bin, "rb") as fh:
                fh.seek(args.offset)
                data = fh.read()
    except (OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    header = data.find(ORB_MAGIC)
    code = data if header < 0 else data[:header]
    if len(code) % 4:
        print(f"warning: {len(code) % 4} trailing byte(s) ignored (not a whole dword)",
              file=sys.stderr)
    words = list(struct.unpack("<%dI" % (len(code) // 4), code[:len(code) // 4 * 4]))

    status = 0
    try:
        for index, raw, res in disassemble(words, args.all):
            raw_text = " ".join(f"{w:08x}" for w in raw)
            print(f"{index:5d}: {raw_text:<17}  {format_insn(res)}")
    except DecodeError as exc:
        print(f"error: {exc}", file=sys.stderr)
        status = 2
    if header >= 0:
        print(f"OrbShdr header at dword offset {header // 4} (byte {header})")
    return status


if __name__ == "__main__":
    sys.exit(main())
