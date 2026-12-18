// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: replaces the devtools debug state (register dumps, shader collection) with no-ops.
#pragma once
#include <atomic>
#include <cstdlib>
#include <string>
#include <utility>
#include <span>
#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace AmdGpu {
union Regs;
struct ComputeProgram;
}
namespace Shader {
enum class SwStage : u32;
}

// ps4gpu: development counters, enabled by PS4GPU_STATS=1 and printed once per second by
// ps4gpu.cpp (per-frame averages). Counting does not change rendering.
namespace Ps4GpuStats {
enum Counter : u32 {
    Draws,          // Rasterizer::Draw/DrawIndirect calls that reached the command buffer
    DrawsIndirect,
    PrimRect,       // RectList: emulated with tessellation (patch list)
    PrimQuad,       // QuadList: emulated with tessellation (patch list)
    PrimPatch,      // guest tessellation
    PrimTriList,
    PrimTriStrip,
    PrimTriFan,
    PrimOther,
    StripNoRestart16, // indexed strip/fan, 16-bit indices, restart disabled
    ProvokingLast,  // draws with the last vertex provoking
    Dispatches,
    VkBeginRendering,
    VkEndRendering,
    VkBarrierInRender,      // vkCmdPipelineBarrier(2) inside dynamic rendering
    VkBarrierInRenderRead,  // ... whose destination includes a shader/attachment read
    VkBarrierOutside,
    VkDraws,
    VkDispatches,
    VkTransfers,    // copy, blit, clear, fill, update outside rendering
    VkSubmits,
    BufferHazards,  // Runtime::IsBufferAccessed found an earlier write (or read for writes)
    FlushedBarriers, // Runtime::FlushBarriers calls that recorded a barrier
    FlushedMemory,   // ... with the global memory barrier
    FlushedImages,   // image barriers recorded by FlushBarriers
    RewrittenFans,   // fan draws drawn as lists with a CPU-written index buffer
    RewrittenStrips, // 16-bit strip draws drawn with CPU-widened 32-bit indices
    NumCounters
};
// Image barrier (old layout, new layout) histogram; layouts folded to small codes.
constexpr u32 kLayoutCodes = 16;
inline std::atomic<u64> g_transitions[kLayoutCodes][kLayoutCodes];
inline u32 LayoutCode(VkImageLayout l) {
    switch (l) {
    case VK_IMAGE_LAYOUT_UNDEFINED: return 0;
    case VK_IMAGE_LAYOUT_GENERAL: return 1;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: return 2;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL: return 3;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL: return 4;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: return 5;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: return 6;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: return 7;
    case VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL: return 8;
    case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_STENCIL_READ_ONLY_OPTIMAL: return 9;
    case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL: return 10;
    case VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL: return 11;
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR: return 12;
    case VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT: return 13;
    default: return 15;
    }
}
inline const char* LayoutName(u32 code) {
    static const char* const names[kLayoutCodes] = {
        "undef", "general", "color", "ds", "ds-ro", "shader-ro", "xfer-src", "xfer-dst",
        "d-ro-s-att", "d-att-s-ro", "d-att", "d-ro", "present", "feedback", "?", "other"};
    return names[code];
}
inline std::atomic<u64> g_counters[NumCounters];
inline bool Enabled() {
    static const bool on = [] {
        const char* v = std::getenv("PS4GPU_STATS");
        return v && *v && *v != '0';
    }();
    return on;
}
inline void Add(Counter c, u64 n = 1) {
    g_counters[c].fetch_add(n, std::memory_order_relaxed);
}
} // namespace Ps4GpuStats

namespace DebugStateType {
class DebugStateImpl {
public:
    std::pair<u32, u32> game_resolution{};
    std::pair<u32, u32> output_resolution{};
    bool is_using_fsr{};
    u64 draw_calls = 0, dispatches = 0, flips = 0;

    void IncFlipFrameNum() { ++flips; }
    void IncDrawCall() noexcept { ++draw_calls; }
    void IncDispatch() noexcept {
        ++dispatches;
        if (Ps4GpuStats::Enabled()) {
            Ps4GpuStats::Add(Ps4GpuStats::Dispatches);
        }
    }
    bool DumpingCurrentReg() { return false; }
    template <typename... A>
    void PushRegsDump(A&&...) {}
    template <typename... A>
    void PushRegsDumpCompute(A&&...) {}
    template <typename... A>
    void CollectShader(A&&...) {}
};
} // namespace DebugStateType

inline DebugStateType::DebugStateImpl& GetPs4GpuDebugState() {
    static DebugStateType::DebugStateImpl s;
    return s;
}
#define DebugState (GetPs4GpuDebugState())
