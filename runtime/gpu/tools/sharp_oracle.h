// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu development oracle (not shipped): an independent straight-line evaluator of a GCN
// program's scalar prologue. It decodes GCN (GFX7) encodings itself (no shadPS4 decoder or IR),
// executes SMRD loads and simple SALU ops against guest memory, and records the descriptor
// dwords each MIMG / MUBUF / MTBUF / S_BUFFER_LOAD instruction would use. The recompiler
// harness compares them with the sharps shadPS4's SRT walker flattened.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Ps4Gpu {

struct OracleSharp {
    enum Kind { Image, Sampler, Buffer } kind;
    std::uint32_t pc_dw;              // instruction offset in dwords
    std::uint32_t sgpr;               // first descriptor SGPR
    std::vector<std::uint32_t> dwords; // descriptor value
};

struct OracleResult {
    std::vector<OracleSharp> sharps;   // descriptors with every SGPR known
    std::vector<std::string> unknown;  // descriptors that depend on unknown SGPRs
    std::uint32_t stopped_at_dw = 0;   // first instruction not evaluated (branch / end)
    std::string stop_reason;
};

// user_data: the stage's 16 user SGPRs (s0..s15); code: program dwords (host view).
OracleResult EvaluateScalarPrologue(const std::uint32_t* code, std::size_t code_dw,
                                    const std::array<std::uint32_t, 16>& user_data,
                                    std::uint32_t num_user_sgprs);

} // namespace Ps4Gpu
