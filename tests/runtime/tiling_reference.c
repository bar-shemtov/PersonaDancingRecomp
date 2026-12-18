// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 Persona Dancing Recomp contributors
// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Development-only reference for the PS4 surface address math, used by
 * tiling_fixture.c to cross-check ps4_gpu_tiling.c. Not part of any shipped target.
 *
 * Provenance: written for this project from shadPS4 sources only (GPL-2.0-or-later),
 * https://github.com/shadps4-emu/shadPS4 at revision
 * c9018ee9635ee631520c96188c98660c78c1ee53:
 *
 *   src/video_core/host_shaders/tiling.comp
 *       ComputePixelIndexWithinMicroTile, ComputeSurfaceAddrFromCoordMicroTiled,
 *       ComputePipeFromCoord, ComputeBankFromCoord,
 *       ComputeSurfaceAddrFromCoordMacroTiled (slice 0, sample 0, bank swizzle 0);
 *   src/video_core/amdgpu/tiling.h, tiling.cpp
 *       GetArrayMode, GetMicroTileMode, GetPipeConfig, GetSampleSplit, GetTileSplitHw,
 *       GetBankWidth/GetBankHeight/GetNumBanks/GetMacrotileAspect,
 *       CalculateTileSplit, CalculateMacrotileMode;
 *   src/video_core/texture_cache/tile_manager.cpp
 *       GetTilingPipeline (which parameters feed the shader);
 *   src/video_core/texture_cache/tile.h
 *       ImageSizeLinearAligned, ImageSizeMicroTiled, ImageSizeMacroTiled and the
 *       macro_tile_extents_x1 table (rows used here only).
 *
 * The macro tile extents are taken twice, from the tile.h table and from the
 * tiling.cpp formulas; tiling_reference_size() reports an inconsistency if they
 * disagree. The code does not read ps4_gpu_tiling.c or its tables. Covered tile
 * modes: 0-4 (Depth2DThin64 .. Depth2DThin1K), 8 (DisplayLinearAligned),
 * 10 (Display2DThin), 13 (Thin1DThin), 14 (Thin2DThin), one sample, mip 0, slice 0.
 * Anything else returns TILING_REFERENCE_UNCOVERED.
 */

#include <stdint.h>

#define TILING_REFERENCE_UNCOVERED UINT64_MAX
#define TILING_REFERENCE_INCONSISTENT (UINT64_MAX - 1u)

enum { REF_ARRAY_LINEAR_ALIGNED = 1, REF_ARRAY_1D_THIN1 = 2, REF_ARRAY_2D_THIN1 = 4 };
enum { REF_MICRO_DISPLAY = 0, REF_MICRO_THIN = 1, REF_MICRO_DEPTH = 2 };

typedef struct {
    uint32_t array_mode;
    uint32_t micro_mode;
    uint32_t sample_split;
    uint32_t tile_split_hw;
} RefTileMode;

typedef struct {
    uint32_t bank_width;
    uint32_t bank_height;
    uint32_t num_banks;
    uint32_t aspect;
    uint32_t tile_split_bytes;
    uint32_t mtm_index;
} RefMacro;

/* tiling.h GetArrayMode/GetMicroTileMode, tiling.cpp GetSampleSplit/GetTileSplitHw. All
 * covered modes use pipe config P8_32x32_16x16 (GetPipeConfig): 8 pipes, 3 pipe bits. */
static int ref_tile_mode(uint32_t tile_mode, RefTileMode *out) {
    switch (tile_mode) {
    case 0: case 1: case 2: case 3: case 4: /* Depth2DThin64 .. Depth2DThin1K */
        out->array_mode = REF_ARRAY_2D_THIN1;
        out->micro_mode = REF_MICRO_DEPTH;
        out->sample_split = 1;
        out->tile_split_hw = 64u << tile_mode;
        return 1;
    case 8: /* DisplayLinearAligned */
        out->array_mode = REF_ARRAY_LINEAR_ALIGNED;
        out->micro_mode = REF_MICRO_DISPLAY;
        out->sample_split = 1;
        out->tile_split_hw = 64;
        return 1;
    case 10: /* Display2DThin */
        out->array_mode = REF_ARRAY_2D_THIN1;
        out->micro_mode = REF_MICRO_DISPLAY;
        out->sample_split = 2;
        out->tile_split_hw = 64;
        return 1;
    case 13: /* Thin1DThin */
        out->array_mode = REF_ARRAY_1D_THIN1;
        out->micro_mode = REF_MICRO_THIN;
        out->sample_split = 1;
        out->tile_split_hw = 64;
        return 1;
    case 14: /* Thin2DThin */
        out->array_mode = REF_ARRAY_2D_THIN1;
        out->micro_mode = REF_MICRO_THIN;
        out->sample_split = 2;
        out->tile_split_hw = 64;
        return 1;
    default:
        return 0;
    }
}

static int ref_bpp_ok(uint32_t bpp) {
    return bpp == 8 || bpp == 16 || bpp == 32 || bpp == 64 || bpp == 128;
}

static uint32_t ref_log2(uint32_t v) {
    uint32_t n = 0;
    while (v > 1u) {
        v >>= 1;
        n++;
    }
    return n;
}

/* tiling.cpp CalculateTileSplit and CalculateMacrotileMode (one sample, thin), then the
 * MacroTileMode lookups for indices 0-4 (Mode_1x4_16, Mode_1x2_16, Mode_1x1_16,
 * Mode_1x1_16_Dup, Mode_1x1_8). */
static int ref_macro(const RefTileMode *tm, uint32_t bpp, RefMacro *out) {
    const uint32_t tile_bytes_1x = (bpp * 8u * 8u + 7u) / 8u;
    uint32_t split;
    uint32_t tile_bytes;

    if (tm->micro_mode == REF_MICRO_DEPTH) {
        split = tm->tile_split_hw;
    } else {
        split = tm->sample_split * tile_bytes_1x;
        if (split < 256u) {
            split = 256u;
        }
    }
    if (split > 1024u) { /* DRAM_ROW_SIZE */
        split = 1024u;
    }
    out->tile_split_bytes = split;
    tile_bytes = split < tile_bytes_1x ? split : tile_bytes_1x;
    out->mtm_index = ref_log2(tile_bytes / 64u);
    out->bank_width = 1;
    switch (out->mtm_index) {
    case 0: out->bank_height = 4; out->num_banks = 16; out->aspect = 4; return 1;
    case 1: out->bank_height = 2; out->num_banks = 16; out->aspect = 2; return 1;
    case 2:
    case 3: out->bank_height = 1; out->num_banks = 16; out->aspect = 2; return 1;
    case 4: out->bank_height = 1; out->num_banks = 8; out->aspect = 1; return 1;
    default: return 0;
    }
}

/* tile.h macro_tile_extents_x1, rows for tile modes 0-4, 0x0A and 0x0E; columns are
 * bpp 8, 16, 32, 64, 128. Each pair is {pitch, height} in elements. */
static int ref_extents_table(uint32_t tile_mode, uint32_t bpp, uint32_t *w, uint32_t *h) {
    static const uint32_t rows[7][5][2] = {
        {{256, 128}, {256, 128}, {256, 128}, {256, 128}, {256, 128}}, /* 00 */
        {{256, 128}, {128, 128}, {128, 128}, {128, 128}, {128, 128}}, /* 01 */
        {{256, 128}, {128, 128}, {128, 64}, {128, 64}, {128, 64}},    /* 02 */
        {{256, 128}, {128, 128}, {128, 64}, {128, 64}, {128, 64}},    /* 03 */
        {{256, 128}, {128, 128}, {128, 64}, {128, 64}, {64, 64}},     /* 04 */
        {{256, 128}, {128, 128}, {128, 64}, {128, 64}, {64, 64}},     /* 0A */
        {{256, 128}, {128, 128}, {128, 64}, {128, 64}, {64, 64}},     /* 0E */
    };
    uint32_t row;
    uint32_t column = ref_log2(bpp) - 3u;

    if (tile_mode <= 4u) {
        row = tile_mode;
    } else if (tile_mode == 10u) {
        row = 5;
    } else if (tile_mode == 14u) {
        row = 6;
    } else {
        return 0;
    }
    *w = rows[row][column][0];
    *h = rows[row][column][1];
    return 1;
}

/* The tile.h comment formula: width = pipes * bank_width * 8 * aspect,
 * height = banks * bank_height * 8 / aspect. */
static void ref_extents_formula(const RefMacro *m, uint32_t *w, uint32_t *h) {
    *w = 8u * m->bank_width * 8u * m->aspect;
    *h = 8u * m->bank_height * m->num_banks / m->aspect;
}

static uint32_t ref_align(uint32_t v, uint32_t a) {
    return (v + a - 1u) / a * a;
}

static uint32_t ref_bit(uint32_t v, uint32_t b) {
    return (v >> b) & 1u;
}

/* tiling.comp ComputePixelIndexWithinMicroTile for thin surfaces (z = 0). */
static uint32_t ref_pixel_index(uint32_t micro_mode, uint32_t bpp, uint32_t x, uint32_t y) {
    const uint32_t x0 = ref_bit(x, 0), x1 = ref_bit(x, 1), x2 = ref_bit(x, 2);
    const uint32_t y0 = ref_bit(y, 0), y1 = ref_bit(y, 1), y2 = ref_bit(y, 2);
    uint32_t p[6];

    if (micro_mode == REF_MICRO_DISPLAY) {
        switch (bpp) {
        case 8:
            p[0] = x0; p[1] = x1; p[2] = x2; p[3] = y1; p[4] = y0; p[5] = y2;
            break;
        case 16:
            p[0] = x0; p[1] = x1; p[2] = x2; p[3] = y0; p[4] = y1; p[5] = y2;
            break;
        case 32:
            p[0] = x0; p[1] = x1; p[2] = y0; p[3] = x2; p[4] = y1; p[5] = y2;
            break;
        case 64:
            p[0] = x0; p[1] = y0; p[2] = x1; p[3] = x2; p[4] = y1; p[5] = y2;
            break;
        default: /* 128 */
            p[0] = x0; p[1] = y0; p[2] = x1; p[3] = y1; p[4] = x2; p[5] = y2;
            break;
        }
    } else { /* thin and depth micro tiling share one order */
        p[0] = x0; p[1] = y0; p[2] = x1; p[3] = y1; p[4] = x2; p[5] = y2;
    }
    return p[0] | (p[1] << 1) | (p[2] << 2) | (p[3] << 3) | (p[4] << 4) | (p[5] << 5);
}

/* tiling.comp ComputeSurfaceAddrFromCoordMicroTiled, slice 0, sample 0. */
static uint64_t ref_micro_tiled(uint32_t micro_mode, uint32_t bpp, uint32_t pitch, uint32_t x, uint32_t y) {
    const uint64_t micro_tile_bytes = 64u * bpp / 8u;
    const uint64_t micro_tile_offset = ((uint64_t)(y / 8u) * (pitch / 8u) + x / 8u) * micro_tile_bytes;
    return micro_tile_offset + (uint64_t)ref_pixel_index(micro_mode, bpp, x, y) * bpp / 8u;
}

/* tiling.comp ComputePipeFromCoord, P8_32x32_16x16, no 3D swizzle. */
static uint32_t ref_pipe(uint32_t x, uint32_t y) {
    const uint32_t tx = x / 8u, ty = y / 8u;
    const uint32_t p0 = ref_bit(tx, 0) ^ ref_bit(ty, 0) ^ ref_bit(tx, 1);
    const uint32_t p1 = ref_bit(tx, 1) ^ ref_bit(ty, 1);
    const uint32_t p2 = ref_bit(tx, 2) ^ ref_bit(ty, 2);
    return p0 | (p1 << 1) | (p2 << 2);
}

/* tiling.comp ComputeBankFromCoord for ARRAY_2D_TILED_THIN1, slice 0, bank swizzle 0. */
static uint32_t ref_bank(const RefMacro *m, uint32_t x, uint32_t y, uint32_t tile_split_slice) {
    const uint32_t tx = x / 8u / (m->bank_width * 8u);
    const uint32_t ty = y / 8u / m->bank_height;
    const uint32_t x3 = ref_bit(tx, 0), x4 = ref_bit(tx, 1), x5 = ref_bit(tx, 2), x6 = ref_bit(tx, 3);
    const uint32_t y3 = ref_bit(ty, 0), y4 = ref_bit(ty, 1), y5 = ref_bit(ty, 2), y6 = ref_bit(ty, 3);
    uint32_t bank;

    switch (m->num_banks) {
    case 16:
        bank = (x3 ^ y6) | ((x4 ^ y5 ^ y6) << 1) | ((x5 ^ y4) << 2) | ((x6 ^ y3) << 3);
        break;
    case 8:
        bank = (x3 ^ y5) | ((x4 ^ y4 ^ y5) << 1) | ((x5 ^ y3) << 2);
        break;
    case 4:
        bank = (x3 ^ y4) | ((x4 ^ y3) << 1);
        break;
    default:
        bank = x3 ^ y3;
        break;
    }
    /* slice_rotation is 0 for slice 0; tile_split_rotation applies to 2D thin. */
    bank ^= ((m->num_banks / 2u) + 1u) * tile_split_slice;
    return bank & (m->num_banks - 1u);
}

/* tiling.comp ComputeSurfaceAddrFromCoordMacroTiled, slice 0, sample 0, one sample.
 * padded_height is the mip height from ImageSizeMacroTiled. */
static uint64_t ref_macro_tiled(const RefTileMode *tm, const RefMacro *m, uint32_t bpp, uint32_t pitch,
                                uint32_t padded_height, uint32_t x, uint32_t y) {
    const uint32_t pipes = 8, pipe_bits = 3, interleave_bits = 8;
    const uint32_t bank_bits = ref_log2(m->num_banks);
    const uint64_t full_micro_tile_bytes = 64u * bpp / 8u;
    uint64_t micro_tile_bytes = full_micro_tile_bytes;
    uint64_t element_offset = (uint64_t)ref_pixel_index(tm->micro_mode, bpp, x, y) * bpp / 8u;
    uint32_t tile_split_slice = 0;
    uint32_t mt_pitch, mt_height, macro_tiles_per_row;
    uint64_t macro_tile_bytes, slice_bytes, macro_tile_offset, tile_offset, total;

    if (full_micro_tile_bytes > m->tile_split_bytes) {
        tile_split_slice = (uint32_t)(element_offset / m->tile_split_bytes);
        element_offset %= m->tile_split_bytes;
        micro_tile_bytes = m->tile_split_bytes;
    }
    mt_pitch = 8u * m->bank_width * pipes * m->aspect;
    mt_height = 8u * m->bank_height * m->num_banks / m->aspect;
    macro_tile_bytes = micro_tile_bytes * (mt_pitch / 8u) * (mt_height / 8u) / (pipes * m->num_banks);
    macro_tiles_per_row = pitch / mt_pitch;
    macro_tile_offset = ((uint64_t)(y / mt_height) * macro_tiles_per_row + x / mt_pitch) * macro_tile_bytes;
    slice_bytes = (uint64_t)macro_tiles_per_row * (padded_height / mt_height) * macro_tile_bytes;
    tile_offset = ((uint64_t)((y / 8u) % m->bank_height) * m->bank_width +
                   ((x / 8u) / pipes) % m->bank_width) * micro_tile_bytes;
    total = slice_bytes * tile_split_slice + macro_tile_offset + element_offset + tile_offset;

    return (total & ((1u << interleave_bits) - 1u)) |
           ((uint64_t)ref_pipe(x, y) << interleave_bits) |
           ((uint64_t)ref_bank(m, x, y, tile_split_slice) << (interleave_bits + pipe_bits)) |
           ((total >> interleave_bits) << (interleave_bits + pipe_bits + bank_bits));
}

/* Macro extents from both sources; 0 if they disagree or the mode is not covered. */
static int ref_checked_extents(uint32_t tile_mode, const RefMacro *m, uint32_t bpp, uint32_t *w, uint32_t *h) {
    uint32_t tw, th, fw, fh;
    if (!ref_extents_table(tile_mode, bpp, &tw, &th)) {
        return 0;
    }
    ref_extents_formula(m, &fw, &fh);
    if (tw != fw || th != fh) {
        return 0;
    }
    *w = tw;
    *h = th;
    return 1;
}

/* Byte size of mip 0 (tile.h ImageSizeLinearAligned / ImageSizeMicroTiled /
 * ImageSizeMacroTiled with one sample and one slice). */
uint64_t tiling_reference_size(uint32_t tile_mode, uint32_t bpp, uint32_t pitch, uint32_t height) {
    RefTileMode tm;
    RefMacro m;
    uint32_t pitch_aligned, height_aligned, w, h;

    if (!ref_tile_mode(tile_mode, &tm) || !ref_bpp_ok(bpp) || pitch == 0 || height == 0) {
        return TILING_REFERENCE_UNCOVERED;
    }
    if (tm.array_mode == REF_ARRAY_LINEAR_ALIGNED) {
        const uint32_t pitch_align = 64u / (bpp / 8u) > 8u ? 64u / (bpp / 8u) : 8u;
        const uint32_t slice_align = 256u / (bpp / 8u) > 64u ? 256u / (bpp / 8u) : 64u;
        pitch_aligned = ref_align(pitch, pitch_align);
        while (((uint64_t)pitch_aligned * height) % slice_align != 0) {
            pitch_aligned += pitch_align;
        }
        return (uint64_t)pitch_aligned * height * bpp / 8u;
    }
    if (tm.array_mode == REF_ARRAY_1D_THIN1) {
        pitch_aligned = ref_align(pitch, 8);
        height_aligned = ref_align(height, 8);
        while (((uint64_t)pitch_aligned * height_aligned * bpp / 8u) % 256u != 0) {
            pitch_aligned += 8u;
        }
        return (uint64_t)pitch_aligned * height_aligned * bpp / 8u;
    }
    if (!ref_macro(&tm, bpp, &m)) {
        return TILING_REFERENCE_UNCOVERED;
    }
    if (!ref_checked_extents(tile_mode, &m, bpp, &w, &h)) {
        return TILING_REFERENCE_INCONSISTENT;
    }
    return (uint64_t)ref_align(pitch, w) * ref_align(height, h) * bpp / 8u;
}

/* Byte offset of element (x, y) of mip 0, slice 0. height is the logical height. */
uint64_t tiling_reference_offset(uint32_t tile_mode, uint32_t bpp, uint32_t pitch, uint32_t height,
                                 uint32_t x, uint32_t y) {
    RefTileMode tm;
    RefMacro m;
    uint32_t w, h;

    if (!ref_tile_mode(tile_mode, &tm) || !ref_bpp_ok(bpp) || x >= pitch || y >= height) {
        return TILING_REFERENCE_UNCOVERED;
    }
    if (tm.array_mode == REF_ARRAY_LINEAR_ALIGNED) {
        /* Untiled: rows of the aligned pitch (ImageSizeLinearAligned); covered only when the
         * pitch needs no alignment, so the row pitch equals the given pitch. */
        if (tiling_reference_size(tile_mode, bpp, pitch, height) != (uint64_t)pitch * height * bpp / 8u) {
            return TILING_REFERENCE_UNCOVERED;
        }
        return ((uint64_t)y * pitch + x) * bpp / 8u;
    }
    if (tm.array_mode == REF_ARRAY_1D_THIN1) {
        if (pitch % 8u != 0) {
            return TILING_REFERENCE_UNCOVERED;
        }
        return ref_micro_tiled(tm.micro_mode, bpp, pitch, x, y);
    }
    if (!ref_macro(&tm, bpp, &m) || !ref_checked_extents(tile_mode, &m, bpp, &w, &h) || pitch % w != 0) {
        return TILING_REFERENCE_UNCOVERED;
    }
    return ref_macro_tiled(&tm, &m, bpp, pitch, ref_align(height, h), x, y);
}
