// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: host of the vendored shadPS4 GPU stack (see ps4gpu.h). The submission, flip and
// compute-queue logic follows shadPS4 c9018ee src/core/libraries/gnmdriver/gnmdriver.cpp
// (PatchFlipRequest, PerformSubmit, sceGnmSubmitDone, sceGnmDingDong, sceGnmMapComputeQueue) and
// src/core/libraries/videoout/driver.cpp (SubmitFlip/SubmitFlipInternal/Flip, present thread),
// rewritten against guest addresses and the host runtime's event queues.
#include "ps4gpu.h"

#if defined(__linux__)
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_video.h>
#include <cerrno>
#include <cstring>
#include <unistd.h>
#else
#include <TargetConditionals.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#if TARGET_OS_OSX
#include <mach/mach_vm.h>
#else
// The iOS SDK ships <mach/mach_vm.h> as "#error mach_vm.h unsupported", while its libSystem exports
// the function (decision 0005). Declared here with the macOS prototype.
extern "C" kern_return_t mach_vm_remap(vm_map_t target_task, mach_vm_address_t* target_address,
                                       mach_vm_size_t size, mach_vm_offset_t mask, int flags,
                                       vm_map_t src_task, mach_vm_address_t src_address,
                                       boolean_t copy, vm_prot_t* cur_protection,
                                       vm_prot_t* max_protection, vm_inherit_t inheritance);
#endif
#include <mach/thread_policy.h>
#if TARGET_OS_IPHONE
#include <os/proc.h>
#endif
#endif
#include <pthread.h>
#include <time.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

#include "common/logging/log.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "core/libraries/gnmdriver/gnmdriver_init.h"
#include "core/libraries/videoout/driver.h"
#include "core/memory.h"
#include "core/platform.h"
#include "core/signals.h"
#include "guest_memory.h"
#include "presenter.h"
#include "sdl_window.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/amdgpu/pm4_cmds.h"
#include "video_core/pipeline_store.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"

namespace {

using namespace Libraries::VideoOut;
using AmdGpu::PM4CmdNop;

struct FlipRequest {
    Vulkan::Frame* frame;
    s32 index;
    s64 flip_arg;
    bool eop;
};

struct State {
    Ps4GpuConfig cfg{};
    std::unique_ptr<Frontend::WindowSDL> window;
    std::unique_ptr<AmdGpu::Liverpool> liverpool;
    std::unique_ptr<Vulkan::Instance> instance;
    std::unique_ptr<Vulkan::Scheduler> scheduler;
    std::unique_ptr<Vulkan::Runtime> runtime;
    std::unique_ptr<Vulkan::Rasterizer> rasterizer;
    std::unique_ptr<Ps4Gpu::Presenter> presenter;
    VideoOutPort vo_port;

    // VideoOut buffers (guest addresses), as VideoOutDriver::RegisterBuffers.
    std::mutex vo_mutex;
    std::array<BufferAttributeGroup, MaxDisplayBufferGroups> groups{};
    std::array<VideoOutBuffer, MaxDisplayBuffers> slots{};
    s32 prev_index = -1;

    // Submission gate (shadPS4 submission_lock): after sceGnmSubmitDone, further submissions
    // wait until the command processor went idle.
    std::mutex submit_mutex;
    std::mutex idle_mutex;
    std::condition_variable idle_cv;
    bool submission_lock = false;
    bool send_init_packet = true;
    std::array<u32, AmdGpu::Liverpool::NumComputeRings> asc_next_offs_dw{};

    // Flips: prepared on the command-processor thread, presented on the present thread.
    std::mutex flip_mutex;
    std::condition_variable flip_cv;
    std::queue<FlipRequest> requests;
    u32 pending = 0;
    u64 presented = 0;
    u32 flip_rate = 0;
    bool stop = false;
    std::thread present_thread;

    std::atomic<u32> dump_every{0};
    void (*dump)(const uint8_t*, uint32_t, uint32_t, uint64_t, void*) = nullptr;
    void* dump_user = nullptr;
};

State* g_state = nullptr;
// The presentation window of the running library: set by ps4gpu_init, cleared before shutdown. The
// host resizes it from the main thread (ps4gpu_set_surface_size).
std::atomic<Frontend::WindowSDL*> g_surface_window{nullptr};

#if defined(__linux__)
// SDL3's property lookup is restricted to the main thread. Vulkan instance
// creation can happen later on the guest's first graphics submission.
SDL_Window* g_prepared_window = nullptr;
Frontend::WindowSystemInfo g_prepared_info{};
#endif

u64 NowNs() {
#if defined(__linux__)
    timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        std::perror("ps4gpu: clock_gettime");
        std::abort();
    }
    return u64(now.tv_sec) * 1'000'000'000 + now.tv_nsec;
#else
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#endif
}

// Development counters (PS4GPU_STATS=1, see core/debug_state.h): the Vulkan commands shadPS4
// records are counted by wrapping the dispatcher's entry points; the totals are printed once per
// second as per-frame averages from the flip path. Off by default; wrapping does not alter calls.
namespace Stats {
using Ps4GpuStats::Add;
thread_local VkCommandBuffer t_in_render = VK_NULL_HANDLE; // the one with a render pass open
PFN_vkCmdBeginRendering o_begin_rendering;
PFN_vkCmdEndRendering o_end_rendering;
PFN_vkCmdPipelineBarrier2 o_barrier2;
PFN_vkCmdPipelineBarrier o_barrier;
PFN_vkCmdDraw o_draw;
PFN_vkCmdDrawIndexed o_draw_indexed;
PFN_vkCmdDrawIndirect o_draw_indirect;
PFN_vkCmdDrawIndexedIndirect o_draw_indexed_indirect;
PFN_vkCmdDispatch o_dispatch;
PFN_vkCmdDispatchIndirect o_dispatch_indirect;
PFN_vkCmdCopyBuffer o_copy_buffer;
PFN_vkCmdCopyBufferToImage o_copy_buffer_to_image;
PFN_vkCmdCopyImage o_copy_image;
PFN_vkCmdCopyImageToBuffer o_copy_image_to_buffer;
PFN_vkCmdBlitImage o_blit_image;
PFN_vkCmdClearColorImage o_clear_color;
PFN_vkCmdClearDepthStencilImage o_clear_ds;
PFN_vkCmdFillBuffer o_fill_buffer;
PFN_vkCmdUpdateBuffer o_update_buffer;
PFN_vkQueueSubmit2 o_submit2;
PFN_vkQueueSubmit o_submit;

constexpr VkAccessFlags2 kReadAccess =
    VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT |
    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT |
    VK_ACCESS_2_INPUT_ATTACHMENT_READ_BIT;

void NoteBarrier(VkCommandBuffer cb, VkAccessFlags2 dst) {
    if (!t_in_render || cb != t_in_render) {
        Add(Ps4GpuStats::VkBarrierOutside);
        return;
    }
    Add(Ps4GpuStats::VkBarrierInRender);
    if (dst & kReadAccess) {
        Add(Ps4GpuStats::VkBarrierInRenderRead);
    }
}

VKAPI_ATTR void VKAPI_CALL BeginRendering(VkCommandBuffer cb, const VkRenderingInfo* info) {
    Add(Ps4GpuStats::VkBeginRendering);
    t_in_render = cb;
    o_begin_rendering(cb, info);
}
VKAPI_ATTR void VKAPI_CALL EndRendering(VkCommandBuffer cb) {
    Add(Ps4GpuStats::VkEndRendering);
    t_in_render = VK_NULL_HANDLE;
    o_end_rendering(cb);
}
VKAPI_ATTR void VKAPI_CALL Barrier2(VkCommandBuffer cb, const VkDependencyInfo* dep) {
    VkAccessFlags2 dst = 0;
    for (u32 i = 0; i < dep->memoryBarrierCount; ++i) {
        dst |= dep->pMemoryBarriers[i].dstAccessMask;
    }
    for (u32 i = 0; i < dep->bufferMemoryBarrierCount; ++i) {
        dst |= dep->pBufferMemoryBarriers[i].dstAccessMask;
    }
    for (u32 i = 0; i < dep->imageMemoryBarrierCount; ++i) {
        dst |= dep->pImageMemoryBarriers[i].dstAccessMask;
    }
    NoteBarrier(cb, dst);
    o_barrier2(cb, dep);
}
VKAPI_ATTR void VKAPI_CALL Barrier(VkCommandBuffer cb, VkPipelineStageFlags src_stage,
                                   VkPipelineStageFlags dst_stage, VkDependencyFlags flags,
                                   uint32_t nm, const VkMemoryBarrier* m, uint32_t nb,
                                   const VkBufferMemoryBarrier* b, uint32_t ni,
                                   const VkImageMemoryBarrier* im) {
    VkAccessFlags2 dst = 0;
    for (u32 i = 0; i < nm; ++i) {
        dst |= m[i].dstAccessMask;
    }
    for (u32 i = 0; i < nb; ++i) {
        dst |= b[i].dstAccessMask;
    }
    for (u32 i = 0; i < ni; ++i) {
        dst |= im[i].dstAccessMask;
    }
    NoteBarrier(cb, dst);
    o_barrier(cb, src_stage, dst_stage, flags, nm, m, nb, b, ni, im);
}
VKAPI_ATTR void VKAPI_CALL Draw(VkCommandBuffer cb, uint32_t a, uint32_t b, uint32_t c,
                                uint32_t d) {
    Add(Ps4GpuStats::VkDraws);
    o_draw(cb, a, b, c, d);
}
VKAPI_ATTR void VKAPI_CALL DrawIndexed(VkCommandBuffer cb, uint32_t a, uint32_t b, uint32_t c,
                                       int32_t d, uint32_t e) {
    Add(Ps4GpuStats::VkDraws);
    o_draw_indexed(cb, a, b, c, d, e);
}
VKAPI_ATTR void VKAPI_CALL DrawIndirect(VkCommandBuffer cb, VkBuffer b, VkDeviceSize o,
                                        uint32_t n, uint32_t s) {
    Add(Ps4GpuStats::VkDraws);
    o_draw_indirect(cb, b, o, n, s);
}
VKAPI_ATTR void VKAPI_CALL DrawIndexedIndirect(VkCommandBuffer cb, VkBuffer b, VkDeviceSize o,
                                               uint32_t n, uint32_t s) {
    Add(Ps4GpuStats::VkDraws);
    o_draw_indexed_indirect(cb, b, o, n, s);
}
VKAPI_ATTR void VKAPI_CALL Dispatch(VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z) {
    Add(Ps4GpuStats::VkDispatches);
    o_dispatch(cb, x, y, z);
}
VKAPI_ATTR void VKAPI_CALL DispatchIndirect(VkCommandBuffer cb, VkBuffer b, VkDeviceSize o) {
    Add(Ps4GpuStats::VkDispatches);
    o_dispatch_indirect(cb, b, o);
}
VKAPI_ATTR void VKAPI_CALL CopyBuffer(VkCommandBuffer cb, VkBuffer s, VkBuffer d, uint32_t n,
                                      const VkBufferCopy* r) {
    Add(Ps4GpuStats::VkTransfers);
    o_copy_buffer(cb, s, d, n, r);
}
VKAPI_ATTR void VKAPI_CALL CopyBufferToImage(VkCommandBuffer cb, VkBuffer s, VkImage d,
                                             VkImageLayout l, uint32_t n,
                                             const VkBufferImageCopy* r) {
    Add(Ps4GpuStats::VkTransfers);
    o_copy_buffer_to_image(cb, s, d, l, n, r);
}
VKAPI_ATTR void VKAPI_CALL CopyImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d,
                                     VkImageLayout dl, uint32_t n, const VkImageCopy* r) {
    Add(Ps4GpuStats::VkTransfers);
    o_copy_image(cb, s, sl, d, dl, n, r);
}
VKAPI_ATTR void VKAPI_CALL CopyImageToBuffer(VkCommandBuffer cb, VkImage s, VkImageLayout l,
                                             VkBuffer d, uint32_t n,
                                             const VkBufferImageCopy* r) {
    Add(Ps4GpuStats::VkTransfers);
    o_copy_image_to_buffer(cb, s, l, d, n, r);
}
VKAPI_ATTR void VKAPI_CALL BlitImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d,
                                     VkImageLayout dl, uint32_t n, const VkImageBlit* r,
                                     VkFilter f) {
    Add(Ps4GpuStats::VkTransfers);
    o_blit_image(cb, s, sl, d, dl, n, r, f);
}
VKAPI_ATTR void VKAPI_CALL ClearColor(VkCommandBuffer cb, VkImage i, VkImageLayout l,
                                      const VkClearColorValue* c, uint32_t n,
                                      const VkImageSubresourceRange* r) {
    Add(Ps4GpuStats::VkTransfers);
    o_clear_color(cb, i, l, c, n, r);
}
VKAPI_ATTR void VKAPI_CALL ClearDepthStencil(VkCommandBuffer cb, VkImage i, VkImageLayout l,
                                             const VkClearDepthStencilValue* c, uint32_t n,
                                             const VkImageSubresourceRange* r) {
    Add(Ps4GpuStats::VkTransfers);
    o_clear_ds(cb, i, l, c, n, r);
}
VKAPI_ATTR void VKAPI_CALL FillBuffer(VkCommandBuffer cb, VkBuffer b, VkDeviceSize o,
                                      VkDeviceSize sz, uint32_t v) {
    Add(Ps4GpuStats::VkTransfers);
    o_fill_buffer(cb, b, o, sz, v);
}
VKAPI_ATTR void VKAPI_CALL UpdateBuffer(VkCommandBuffer cb, VkBuffer b, VkDeviceSize o,
                                        VkDeviceSize sz, const void* d) {
    Add(Ps4GpuStats::VkTransfers);
    o_update_buffer(cb, b, o, sz, d);
}
VKAPI_ATTR VkResult VKAPI_CALL Submit2(VkQueue q, uint32_t n, const VkSubmitInfo2* s, VkFence f) {
    Add(Ps4GpuStats::VkSubmits);
    return o_submit2(q, n, s, f);
}
VKAPI_ATTR VkResult VKAPI_CALL Submit(VkQueue q, uint32_t n, const VkSubmitInfo* s, VkFence f) {
    Add(Ps4GpuStats::VkSubmits);
    return o_submit(q, n, s, f);
}

template <typename T>
void Wrap(T& entry, T& original, T wrapper) {
    if (entry) {
        original = entry;
        entry = wrapper;
    }
}

void Install() {
    auto& d = VULKAN_HPP_DEFAULT_DISPATCHER;
    Wrap(d.vkCmdBeginRendering, o_begin_rendering, &BeginRendering);
    Wrap(d.vkCmdEndRendering, o_end_rendering, &EndRendering);
    Wrap(d.vkCmdPipelineBarrier2, o_barrier2, &Barrier2);
    Wrap(d.vkCmdPipelineBarrier, o_barrier, &Barrier);
    Wrap(d.vkCmdDraw, o_draw, &Draw);
    Wrap(d.vkCmdDrawIndexed, o_draw_indexed, &DrawIndexed);
    Wrap(d.vkCmdDrawIndirect, o_draw_indirect, &DrawIndirect);
    Wrap(d.vkCmdDrawIndexedIndirect, o_draw_indexed_indirect, &DrawIndexedIndirect);
    Wrap(d.vkCmdDispatch, o_dispatch, &Dispatch);
    Wrap(d.vkCmdDispatchIndirect, o_dispatch_indirect, &DispatchIndirect);
    Wrap(d.vkCmdCopyBuffer, o_copy_buffer, &CopyBuffer);
    Wrap(d.vkCmdCopyBufferToImage, o_copy_buffer_to_image, &CopyBufferToImage);
    Wrap(d.vkCmdCopyImage, o_copy_image, &CopyImage);
    Wrap(d.vkCmdCopyImageToBuffer, o_copy_image_to_buffer, &CopyImageToBuffer);
    Wrap(d.vkCmdBlitImage, o_blit_image, &BlitImage);
    Wrap(d.vkCmdClearColorImage, o_clear_color, &ClearColor);
    Wrap(d.vkCmdClearDepthStencilImage, o_clear_ds, &ClearDepthStencil);
    Wrap(d.vkCmdFillBuffer, o_fill_buffer, &FillBuffer);
    Wrap(d.vkCmdUpdateBuffer, o_update_buffer, &UpdateBuffer);
    Wrap(d.vkQueueSubmit2, o_submit2, &Submit2);
    Wrap(d.vkQueueSubmit, o_submit, &Submit);
}

// Flip path (command-processor thread): prints per-frame averages about once per second.
void OnFlip() {
    static u64 frames = 0;
    static u64 window_start = 0;
    const u64 now = NowNs();
    if (window_start == 0) {
        window_start = now;
    }
    ++frames;
    if (now - window_start < 1'000'000'000ull) {
        return;
    }
    u64 c[Ps4GpuStats::NumCounters];
    for (u32 i = 0; i < Ps4GpuStats::NumCounters; ++i) {
        c[i] = Ps4GpuStats::g_counters[i].exchange(0, std::memory_order_relaxed);
    }
    const double f = double(frames);
    using namespace Ps4GpuStats;
    std::fprintf(stderr,
                 "[ps4gpu-stats] frames=%llu per-frame: draws=%.1f (indirect %.1f) rect=%.1f "
                 "quad=%.1f patch=%.1f trilist=%.1f tristrip=%.1f fan=%.1f other=%.1f "
                 "strip16-norestart=%.1f provoking-last=%.1f dispatch=%.1f | vk: begin-render=%.1f "
                 "end-render=%.1f barrier-in-render=%.1f (dst-read %.1f) barrier-outside=%.1f "
                 "draws=%.1f dispatches=%.1f transfers=%.1f submits=%.1f\n",
                 (unsigned long long)frames, c[Draws] / f, c[DrawsIndirect] / f, c[PrimRect] / f,
                 c[PrimQuad] / f, c[PrimPatch] / f, c[PrimTriList] / f, c[PrimTriStrip] / f,
                 c[PrimTriFan] / f, c[PrimOther] / f, c[StripNoRestart16] / f,
                 c[ProvokingLast] / f, c[Dispatches] / f, c[VkBeginRendering] / f,
                 c[VkEndRendering] / f, c[VkBarrierInRender] / f, c[VkBarrierInRenderRead] / f,
                 c[VkBarrierOutside] / f, c[VkDraws] / f, c[VkDispatches] / f, c[VkTransfers] / f,
                 c[VkSubmits] / f);
    // Barrier causes and the most frequent image layout transitions.
    struct Pair {
        u64 n;
        u32 from, to;
    };
    std::vector<Pair> pairs;
    for (u32 a = 0; a < kLayoutCodes; ++a) {
        for (u32 b = 0; b < kLayoutCodes; ++b) {
            if (const u64 n = g_transitions[a][b].exchange(0, std::memory_order_relaxed)) {
                pairs.push_back({n, a, b});
            }
        }
    }
    std::sort(pairs.begin(), pairs.end(), [](const Pair& x, const Pair& y) { return x.n > y.n; });
    char top[512];
    int len = 0;
    for (size_t i = 0; i < pairs.size() && i < 6 && len < int(sizeof(top)) - 64; ++i) {
        len += std::snprintf(top + len, sizeof(top) - len, " %s->%s=%.1f", LayoutName(pairs[i].from),
                             LayoutName(pairs[i].to), pairs[i].n / f);
    }
    top[len] = 0;
    std::fprintf(stderr,
                 "[ps4gpu-stats] per-frame barriers: flushed=%.1f memory=%.1f images=%.1f "
                 "buffer-hazards=%.1f rewritten fans=%.1f strips=%.1f | transitions:%s\n",
                 c[FlushedBarriers] / f, c[FlushedMemory] / f, c[FlushedImages] / f,
                 c[BufferHazards] / f, c[RewrittenFans] / f, c[RewrittenStrips] / f, top);
    frames = 0;
    window_start = now;
}
} // namespace Stats

// Host pause (ps4gpu_pause / ps4gpu_resume). `requested` parks the command processor (inside a
// command, so at a point where it holds no Vulkan state half-built), g_present_pause parks the
// present thread between two frames; each reports under `mutex` when it is parked.
struct PauseState {
    std::mutex mutex;
    std::condition_variable cv;
    bool requested = false;
    bool gpu_parked = false;
    bool present_parked = false;
};
PauseState g_pause;
std::atomic<bool> g_present_pause{false};
// Total paused time: the vblank schedule runs on CLOCK_UPTIME_RAW minus this offset (the game
// clock of the runtime, core/ps4_host_pause.h). Changes only while the present thread is parked.
std::atomic<u64> g_clock_offset_ns{0};

u64 GameNowNs() {
    return NowNs() - g_clock_offset_ns.load(std::memory_order_acquire);
}

u64* VoLabel(s32 index) {
    if (!g_state->cfg.vo_label_addr || index < 0) {
        return nullptr;
    }
    return reinterpret_cast<u64*>(Ps4Gpu::GuestBackingPtr(
        g_state->cfg.vo_label_addr + u64(index) * sizeof(u64), sizeof(u64), "VideoOut label"));
}

// Command-processor thread (or under SendCommand): resolve the buffer and queue its frame.
void SubmitFlipInternal(s32 index, s64 flip_arg, bool eop) {
    Vulkan::Frame* frame;
    if (index == -1) {
        frame = g_state->presenter->PrepareBlankFrame();
    } else {
        BufferAttributeGroup group;
        VAddr address;
        {
            std::scoped_lock lk{g_state->vo_mutex};
            const auto& slot = g_state->slots[index];
            ASSERT_MSG(slot.group_index >= 0, "ps4gpu: flip of unregistered VideoOut buffer {}",
                       index);
            group = g_state->groups[slot.group_index];
            address = slot.address_left;
        }
        frame = g_state->presenter->PrepareFrame(group, address);
    }
    if (Ps4GpuStats::Enabled()) {
        Stats::OnFlip();
    }
    std::scoped_lock lk{g_state->flip_mutex};
    g_state->requests.push({frame, index, flip_arg, eop});
    g_state->flip_cv.notify_one();
}

// Vblank schedule shared with the runtime's VideoOut vblank thread
// (libSceVideoOut/ps4_vblank_clock.h) at 60.00 Hz, like shadPS4's present timer (integer
// vblankFrequency, default 60), although the PS4 reports SCE_VIDEO_OUT_REFRESH_RATE_59_94HZ
// (P3D's movie audio was equally continuous at 59.94 and 60 Hz). Tick n starts at
// n * 1000/60 ms on CLOCK_UPTIME_RAW, a fixed epoch, so flips land on the same ticks as the
// vblank events and the cadence cannot drift.
constexpr u64 kVblankNum = 1'000'000'000; // ns * hz per tick
constexpr u32 kVblankHz = 60;
// A flip requested this soon after a tick is presented on that tick.
constexpr u64 kFlipSlackNs = 1'000'000;
// Frame-rate cap (ps4gpu_set_frame_cap) as a minimum flip rate: 0 = 60 FPS, 1 = 30 FPS in songs (menus
// step once per frame and would run at half speed). The
// present thread uses the larger of this and the guest's sceVideoOutSetFlipRate.
std::atomic<u32> g_min_flip_rate{0};
// High frame rate (decision 0006): the cap above 60 (120, 240; else 60) applies only while the
// host marks gameplay frames (ps4gpu_high_rate_frame, the title's song-in-progress signal) within
// kHighRateHoldNs; otherwise the present clock runs at 60. P3D's menus and HUD tweens step once per
// frame and would run faster; its song clock, notes, judgement and dance motion follow the audio.
// The present clock rate is always a multiple of 60, so every 60 Hz vblank of the runtime's
// VideoOut clock is also a present tick (tick n at n * 1e9 / hz ns, the same epoch). Above 60 a
// guest flip rate of 0 ("every vblank") means every present tick; the game paces itself by the
// flips (it waits for its next buffer), so it then runs at up to hz frames per second.
std::atomic<u32> g_high_rate_hz{kVblankHz};
std::atomic<u64> g_high_rate_until_ns{0}; // game-clock ns
constexpr u64 kHighRateHoldNs = 250'000'000;

bool InSong(u64 game_now_ns) {
    return game_now_ns < g_high_rate_until_ns.load(std::memory_order_relaxed);
}

u32 PresentHz(u64 game_now_ns) {
    const u32 hz = g_high_rate_hz.load(std::memory_order_relaxed);
    if (hz == kVblankHz || !InSong(game_now_ns)) {
        return kVblankHz;
    }
    return hz;
}

u64 PresentTickNs(u64 n, u32 hz) {
    return static_cast<u64>((static_cast<unsigned __int128>(n) * kVblankNum) / hz);
}

u64 PresentTickAtOrAfter(u64 t_ns, u32 hz) {
    const u64 n = static_cast<u64>((static_cast<unsigned __int128>(t_ns) * hz) / kVblankNum);
    return PresentTickNs(n, hz) < t_ns ? n + 1 : n;
}

u64 VblankTickNs(u64 n) {
    return PresentTickNs(n, kVblankHz);
}

// Present ticks between two flips at guest flip rate `rate` (60 Hz vblanks: one flip per
// rate + 1 vblanks) on a clock of hz ticks per second: rate 0 is one tick, otherwise the same
// wall time as on the PS4.
u32 FlipSpacingTicks(u32 rate, u32 hz) {
    return rate == 0 ? 1 : (rate + 1) * (hz / kVblankHz);
}

void WaitUntilNs(u64 t_ns) {
#if defined(__linux__)
    const timespec deadline{time_t(t_ns / 1'000'000'000), long(t_ns % 1'000'000'000)};
    int rc;
    do {
        rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, nullptr);
    } while (rc == EINTR);
    if (rc != 0) {
        std::fprintf(stderr, "ps4gpu: clock_nanosleep failed: %s\n", std::strerror(rc));
        std::abort();
    }
#else
    static mach_timebase_info_data_t tb;
    if (tb.denom == 0) {
        mach_timebase_info(&tb);
    }
    const u64 abs = static_cast<u64>(
        (static_cast<unsigned __int128>(t_ns) * tb.denom + tb.numer - 1) / tb.numer);
    if (abs > mach_absolute_time()) {
        mach_wait_until(abs);
    }
#endif
}

#if defined(__APPLE__)
// Ordinary timed sleeps on macOS overshoot by several ms (about 4.4 ms median measured on the
// development host); a time-constraint thread wakes within tens of microseconds. Same policy as
// shadPS4's Common::SetCurrentThreadRealtime for its PresentThread (computation = period / 2).
void SetPresentThreadRealtime() {
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    const u64 period = VblankTickNs(1) * tb.denom / tb.numer;
    thread_time_constraint_policy_data_t policy{};
    policy.period = static_cast<u32>(period);
    policy.computation = static_cast<u32>(period / 2);
    policy.constraint = static_cast<u32>(period / 2);
    policy.preemptible = false;
    const kern_return_t kr =
        thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                          reinterpret_cast<thread_policy_t>(&policy),
                          THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    if (kr != KERN_SUCCESS) {
        std::fprintf(stderr, "ps4gpu: present thread time-constraint policy failed (%d)\n", kr);
    }
}

#endif

// Tick for the next flip: the first tick not earlier than (now - slack), and at least
// rate + 1 ticks after the previous flip (one flip per (rate + 1) vblanks). A late request
// skips ahead to the next tick; ticks are never replayed.
u64 NextFlipTick(u64 now_ns, bool have_last, u64 last_tick, u32 rate, u32 hz) {
    u64 tick = PresentTickAtOrAfter(now_ns > kFlipSlackNs ? now_ns - kFlipSlackNs : 0, hz);
    const u32 spacing = FlipSpacingTicks(rate, hz);
    if (have_last && tick < last_tick + spacing) {
        tick = last_tick + spacing;
    }
    return tick;
}

// Development: PS4GPU_RAW_DUMP_DIR=<dir> also writes each dumped frame at full resolution as
// raw BGRA8 (frame-NNNNNN-WxH.bgra) for exact before/after comparisons.
void WriteRawFrame(const u8* bgra, u32 w, u32 h, u64 seq) {
    static const char* const dir = std::getenv("PS4GPU_RAW_DUMP_DIR");
    if (!dir || !*dir || !bgra) {
        return;
    }
    char path[1024];
    std::snprintf(path, sizeof path, "%s/frame-%06llu-%ux%u.bgra", dir, (unsigned long long)seq, w,
                  h);
    FILE* f = std::fopen(path, "wb");
    if (!f) {
        std::fprintf(stderr, "[ps4gpu] raw frame dump: cannot write %s\n", path);
        return;
    }
    std::fwrite(bgra, 1, size_t(w) * h * 4, f);
    std::fclose(f);
}

// Present thread, between two frames: while the host is paused, waits for the GPU to finish what
// presentation submitted and parks until ps4gpu_resume. Returns whether it parked.
bool ParkPresentIfPaused() {
    if (!g_present_pause.load(std::memory_order_acquire)) {
        return false;
    }
    g_state->presenter->FinishPresent();
    std::unique_lock lk{g_pause.mutex};
    g_pause.present_parked = true;
    g_pause.cv.notify_all();
    g_pause.cv.wait(lk, [] { return !g_present_pause.load(std::memory_order_acquire); });
    g_pause.present_parked = false;
    return true;
}

// Present log (decision 0006 diagnostics): once per second while the present clock is above
// 60 Hz, or always with PS4GPU_PRESENT_STATS=1: swapchain presents, the time the present thread
// waited for a drawable (CAMetalLayer nextDrawable blocks while the display holds them all), and
// the process footprint (plus, on iOS, the memory still available to the app).
void LogPresentStats(u32 hz) {
    static const bool always = [] {
        const char* env = std::getenv("PS4GPU_PRESENT_STATS");
        return env && env[0] == '1' && env[1] == '\0';
    }();
    static u64 window_start = 0;
    const u64 now = NowNs();
    if (window_start == 0) {
        window_start = now;
        return;
    }
    if (now - window_start < 1'000'000'000) {
        return;
    }
    const auto stats = g_state->presenter->TakePresentStats();
    const double seconds = double(now - window_start) / 1e9;
    window_start = now;
    if (!always && hz == kVblankHz) {
        return;
    }
#if defined(__linux__)
    double footprint_mb = -1.0;
    if (auto* f = std::fopen("/proc/self/statm", "r")) {
        unsigned long resident = 0;
        if (std::fscanf(f, "%*s %lu", &resident) == 1) {
            footprint_mb = double(resident) * sysconf(_SC_PAGESIZE) / 1048576.0;
        }
        std::fclose(f);
    }
#else
    task_vm_info_data_t vm{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    const double footprint_mb =
        task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&vm), &count) ==
                KERN_SUCCESS
            ? double(vm.phys_footprint) / 1048576.0
            : -1.0;
#endif
    char available[64] = "";
#if TARGET_OS_IPHONE
    std::snprintf(available, sizeof available, ", available %.0f MB",
                  double(os_proc_available_memory()) / 1048576.0);
#endif
    std::fprintf(stderr,
                 "[ps4gpu] present: clock %u Hz, %u presents in %.2f s, drawable wait avg %.1f ms "
                 "max %.1f ms, footprint %.0f MB%s\n",
                 hz, stats.presents, seconds,
                 stats.presents ? double(stats.acquire_ns_sum) / stats.presents / 1e6 : 0.0,
                 double(stats.acquire_ns_max) / 1e6, footprint_mb, available);
}

void PresentThread() {
#if defined(__linux__)
    pthread_setname_np(pthread_self(), "ps4gpu:Present");
#else
    pthread_setname_np("ps4gpu:Present");
    SetPresentThreadRealtime();
#endif
    bool have_last = false;
    u64 last_tick = 0;
    u32 last_hz = 0;
    u64 dumped_seq = 0;
    while (true) {
        FlipRequest request;
        u32 rate;
        {
            std::unique_lock lk{g_state->flip_mutex};
            for (;;) {
                g_state->flip_cv.wait(lk, [] {
                    return g_state->stop || g_present_pause.load(std::memory_order_acquire) ||
                           !g_state->requests.empty();
                });
                if (!g_present_pause.load(std::memory_order_acquire)) {
                    break;
                }
                lk.unlock(); // queued flips stay queued during a host pause
                ParkPresentIfPaused();
                lk.lock();
            }
            if (g_state->stop && g_state->requests.empty()) {
                return;
            }
            request = g_state->requests.front();
            g_state->requests.pop();
            rate = g_state->flip_rate;
            if (InSong(GameNowNs())) {
                rate = std::max(rate, g_min_flip_rate.load(std::memory_order_relaxed));
            }
        }
        // Flip rate: at most one flip per (rate + 1) vblanks (VideoOutDriver::PresentThread),
        // presented on the vblank tick. Ticks are on the game clock: a host pause during the
        // wait moves the tick's host time, so the wait is repeated after one.
        const u32 hz = PresentHz(GameNowNs());
        if (hz != last_hz) {
            if (last_hz != 0) {
                std::fprintf(stderr, "[ps4gpu] present clock %u Hz\n", hz);
            }
            have_last = false; // tick indices of another clock rate
            last_hz = hz;
        }
        last_tick = NextFlipTick(GameNowNs(), have_last, last_tick, rate, hz);
        have_last = true;
        do {
            WaitUntilNs(PresentTickNs(last_tick, hz) +
                        g_clock_offset_ns.load(std::memory_order_acquire));
        } while (ParkPresentIfPaused());
        const u32 every = g_state->dump_every.load();
        ++dumped_seq;
        const bool dump = g_state->dump && every && (dumped_seq <= 3 || dumped_seq % every == 0);
        struct DumpCtx {
            u64 seq;
        } dump_ctx{dumped_seq};
        g_state->presenter->Present(
            request.frame,
            dump ? +[](const u8* bgra, u32 w, u32 h, void* user) {
                const u64 seq = static_cast<DumpCtx*>(user)->seq;
                WriteRawFrame(bgra, w, h, seq);
                g_state->dump(bgra, w, h, seq, g_state->dump_user);
            }
                 : nullptr,
            &dump_ctx);
        LogPresentStats(hz);
        // Reset the previous buffer's label (VideoOutDriver::Flip), then report the flip.
        s32 prev;
        {
            std::scoped_lock lk{g_state->vo_mutex};
            prev = g_state->prev_index;
            g_state->prev_index = request.index;
        }
        if (u64* label = VoLabel(prev)) {
            __atomic_store_n(label, 0, __ATOMIC_RELEASE);
        }
        {
            std::scoped_lock lk{g_state->flip_mutex};
            --g_state->pending;
            ++g_state->presented;
        }
        if (g_state->cfg.on_flip) {
            const Ps4GpuFlipDone done{request.index, request.flip_arg, request.eop ? 1 : 0, NowNs()};
            g_state->cfg.on_flip(&done, g_state->cfg.user);
        }
    }
}

void ForwardIrq(Platform::InterruptId id) {
    if (g_state && g_state->cfg.on_irq) {
        g_state->cfg.on_irq(static_cast<u32>(id), g_state->cfg.user);
    }
}

void WaitSubmissionGate() {
    std::unique_lock lk{g_state->idle_mutex};
    g_state->idle_cv.wait(lk, [] { return !g_state->submission_lock; });
}

void PerformSubmit(uint32_t count, const uint64_t* dcb_addrs, const uint32_t* dcb_bytes,
                   const uint64_t* ccb_addrs, const uint32_t* ccb_bytes) {
    auto& liverpool = *g_state->liverpool;
    if (g_state->send_init_packet) {
        // sdk >= 4.00, base (non-Neo) mode: P3D runs in base PS4 mode (1920x1080).
        liverpool.SubmitGfx(Libraries::GnmDriver::InitSequence350, {});
        g_state->send_init_packet = false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const auto* dcb =
            reinterpret_cast<const u32*>(Ps4Gpu::GuestHostPtr(dcb_addrs[i], dcb_bytes[i], "DCB"));
        std::span<const u32> ccb_span{};
        if (ccb_addrs && ccb_bytes && ccb_bytes[i]) {
            ccb_span = {reinterpret_cast<const u32*>(
                            Ps4Gpu::GuestHostPtr(ccb_addrs[i], ccb_bytes[i], "CCB")),
                        ccb_bytes[i] / 4};
        }
        liverpool.SubmitGfx({dcb, dcb_bytes[i] / 4}, ccb_span);
    }
}

int ValidateSubmit(uint32_t count, const uint64_t* dcb_addrs, const uint32_t* dcb_bytes,
                   const uint64_t* ccb_addrs, const uint32_t* ccb_bytes) {
    if (count && (!dcb_addrs || !dcb_bytes)) {
        return -1;
    }
    if (ccb_bytes && !ccb_addrs) {
        return -1;
    }
    for (uint32_t i = 0; i < count; ++i) {
        if (dcb_bytes[i] == 0 || dcb_bytes[i] > 0x3ffffc || dcb_bytes[i] % 4 ||
            (ccb_bytes && (ccb_bytes[i] > 0x3ffffc || ccb_bytes[i] % 4))) {
            LOG_CRITICAL(Render, "ps4gpu: invalid command buffer size (dcb {} ccb {})", dcb_bytes[i],
                         ccb_bytes ? ccb_bytes[i] : 0);
            return -2;
        }
    }
    return 0;
}

// gnmdriver.cpp PatchFlipRequest: the last 64 dwords of the last DCB hold the prepareFlip NOP.
int PatchFlipRequest(uint64_t dcb_addr, uint32_t dcb_bytes, s32 buffer_index) {
    if (dcb_bytes < 64 * 4) {
        return -3;
    }
    const u64 packet = dcb_addr + dcb_bytes - 64 * 4;
    u32* cmd = reinterpret_cast<u32*>(Ps4Gpu::GuestHostPtr(packet, 64 * 4, "prepareFlip packet"));
    if (cmd[0] != 0xc03e1000u) {
        LOG_CRITICAL(Render, "ps4gpu: no prepareFlip packet at guest {:#x} (found {:#x})", packet,
                     cmd[0]);
        return -3;
    }
    std::array<u32, 7> backup{};
    std::memcpy(backup.data(), cmd, sizeof(backup));
    const u32 type = backup[1];
    if (type != PM4CmdNop::PayloadType::PrepareFlip &&
        type != PM4CmdNop::PayloadType::PrepareFlipLabel &&
        type != PM4CmdNop::PayloadType::PrepareFlipInterrupt &&
        type != PM4CmdNop::PayloadType::PrepareFlipInterruptLabel) {
        LOG_CRITICAL(Render, "ps4gpu: unknown prepareFlip payload {:#x} at guest {:#x}", type,
                     packet);
        return -3;
    }
    ASSERT_MSG((backup[2] & 3) == 0 || type != PM4CmdNop::PayloadType::PrepareFlipLabel,
               "ps4gpu: invalid flip label at guest {:#x}", packet);

    // Lock the VideoOut buffer: WRITE_DATA 1 to its label (shadPS4), or a NOP without labels.
    if (g_state->cfg.vo_label_addr) {
        auto* write_lock = reinterpret_cast<AmdGpu::PM4CmdWriteData*>(cmd);
        write_lock->header = AmdGpu::PM4Type3Header{AmdGpu::PM4ItOpcode::WriteData, 3};
        write_lock->raw = 0x500u;
        write_lock->Address<u64>(g_state->cfg.vo_label_addr + u64(buffer_index) * 8);
        write_lock->data[0] = 1;
    } else {
        auto* nop = reinterpret_cast<PM4CmdNop*>(cmd);
        nop->header = AmdGpu::PM4Type3Header{AmdGpu::PM4ItOpcode::Nop, 3};
        nop->data_block[0] = 0;
    }
    auto* nop = reinterpret_cast<PM4CmdNop*>(cmd + 5);
    if (type == PM4CmdNop::PayloadType::PrepareFlip) {
        nop->header = AmdGpu::PM4Type3Header{AmdGpu::PM4ItOpcode::Nop, 0x39};
        nop->data_block[0] = PM4CmdNop::PayloadType::PatchedFlip;
    } else if (type == PM4CmdNop::PayloadType::PrepareFlipLabel) {
        nop->header = AmdGpu::PM4Type3Header{AmdGpu::PM4ItOpcode::Nop, 0x34};
        nop->data_block[0] = PM4CmdNop::PayloadType::PatchedFlip;
        auto* write_label = reinterpret_cast<AmdGpu::PM4CmdWriteData*>(cmd + 0x3b);
        write_label->header = AmdGpu::PM4Type3Header{AmdGpu::PM4ItOpcode::WriteData, 3};
        write_label->raw = 0x500u;
        write_label->dst_addr_lo = backup[2] & 0xffff'fffcu;
        write_label->dst_addr_hi = backup[3];
        write_label->data[0] = backup[4];
    } else {
        nop->header = AmdGpu::PM4Type3Header{AmdGpu::PM4ItOpcode::Nop, 0x33};
        nop->data_block[0] = PM4CmdNop::PayloadType::PatchedFlip;
        auto* write_eop = reinterpret_cast<AmdGpu::PM4CmdEventWriteEop*>(cmd + 0x3a);
        write_eop->header = AmdGpu::PM4Type3Header{AmdGpu::PM4ItOpcode::EventWriteEop, 4};
        write_eop->event_control = (backup[5] & 0x3f) + 0x500u + (backup[6] & 0x3f) * 0x1000;
        if (type == PM4CmdNop::PayloadType::PrepareFlipInterruptLabel) {
            write_eop->address_lo = backup[2] & 0xffff'fffcu;
            write_eop->data_control = (backup[3] & 0xffffu) | 0x2200'0000u;
            write_eop->data_lo = backup[4];
        } else {
            write_eop->address_lo = 0u;
            write_eop->data_control = 0x100'0000u;
            write_eop->data_lo = 0u;
        }
        write_eop->data_hi = 0u;
    }
    return 0;
}

} // namespace

#if defined(__linux__)
extern "C" int ps4gpu_linux_prepare_window(SDL_Window* window) {
    if (g_state || !window || !SDL_IsMainThread() ||
        !(SDL_GetWindowFlags(window) & SDL_WINDOW_VULKAN)) {
        return -1;
    }
    const SDL_PropertiesID props = SDL_GetWindowProperties(window);
    const char* driver = SDL_GetCurrentVideoDriver();
    if (!props || !driver) {
        std::fprintf(stderr, "[ps4gpu] SDL window properties unavailable: %s\n", SDL_GetError());
        return -1;
    }
    Frontend::WindowSystemInfo info{};
    if (std::strcmp(driver, "wayland") == 0) {
        info.type = Frontend::WindowSystemType::Wayland;
        info.display_connection = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
        info.render_surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    } else if (std::strcmp(driver, "x11") == 0) {
        info.type = Frontend::WindowSystemType::X11;
        info.display_connection = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        const auto id = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
        info.render_surface = reinterpret_cast<void*>(static_cast<uintptr_t>(id));
    }
    if (!info.display_connection || !info.render_surface) {
        std::fprintf(stderr, "[ps4gpu] no native Vulkan surface handles for SDL driver %s\n", driver);
        return -1;
    }
    g_prepared_info = info;
    g_prepared_window = window;
    return 0;
}
#else
extern "C" int ps4gpu_create_backing_view(uint8_t* guest_base, uint64_t size,
                                          uint8_t** backing_out) {
    if (!guest_base || !size || !backing_out) {
        return -1;
    }
    mach_vm_address_t alias = 0;
    vm_prot_t cur, max;
    const kern_return_t kr = mach_vm_remap(
        mach_task_self(), &alias, size, 0, VM_FLAGS_ANYWHERE, mach_task_self(),
        reinterpret_cast<mach_vm_address_t>(guest_base), FALSE, &cur, &max, VM_INHERIT_NONE);
    if (kr != KERN_SUCCESS) {
        std::fprintf(stderr, "[ps4gpu] mach_vm_remap backing view failed: %s\n",
                     mach_error_string(kr));
        return -2;
    }
    *backing_out = reinterpret_cast<uint8_t*>(alias);
    return 0;
}

#endif

extern "C" int ps4gpu_init(const Ps4GpuConfig* cfg) {
    if (g_state || !cfg || !cfg->guest_base || !cfg->guest_size) {
        return -1;
    }
    Frontend::WindowSystemInfo info{};
#if defined(__linux__)
    // A second private mmap would not observe writes to protected CPU pages.
    // linux_guest_create supplies distinct views of one shared sparse file.
    if (!cfg->backing_base || cfg->backing_base == cfg->guest_base) {
        std::fprintf(stderr, "[ps4gpu] Linux requires the shared guest backing view\n");
        return -1;
    }
    if (cfg->linux_window) {
        if (g_prepared_window != cfg->linux_window && ps4gpu_linux_prepare_window(cfg->linux_window)) {
            std::fprintf(stderr, "[ps4gpu] prepare the SDL Vulkan window on the main thread first\n");
            return -1;
        }
        info = g_prepared_info;
        g_prepared_window = nullptr;
    }
#else
    if (cfg->metal_layer) {
        info.type = Frontend::WindowSystemType::Metal;
        info.render_surface = cfg->metal_layer;
    }
#endif
    Ps4Gpu::GuestMemoryConfig gm;
    gm.guest_base = cfg->guest_base;
    gm.backing_base = cfg->backing_base;
    gm.guest_size = cfg->guest_size;
    Ps4Gpu::InitGuestMemory(gm);

    auto& settings = EmulatorSettings.s;
    settings.vk_validation = cfg->validation != 0;
    Storage::SetPipelineStorePath(cfg->pipeline_cache_path ? cfg->pipeline_cache_path : "",
                                  cfg->pipeline_cache_seed ? cfg->pipeline_cache_seed : "");

    g_state = new State;
    g_state->cfg = *cfg;
    for (auto& slot : g_state->slots) {
        slot.group_index = -1;
    }
    // Pre-create every IRQ context so later registration never rehashes the IRQ table while the
    // command processor signals it.
    auto* irq = Platform::IrqC::Instance();
    for (u32 id = 0; id <= 6; ++id) {
        irq->Register(static_cast<Platform::InterruptId>(id), ForwardIrq, g_state);
    }
    irq->Register(Platform::InterruptId::GfxEop, ForwardIrq, g_state);
    irq->Register(Platform::InterruptId::GfxFlip, [](Platform::InterruptId) {}, g_state);
    irq->Register(
        Platform::InterruptId::GpuIdle,
        [](Platform::InterruptId) {
            std::scoped_lock lk{g_state->idle_mutex};
            g_state->submission_lock = false;
            g_state->idle_cv.notify_all();
        },
        g_state);

    g_state->liverpool = std::make_unique<AmdGpu::Liverpool>();
    g_state->liverpool->SetVoPort(&g_state->vo_port);
    s32 width = 1920, height = 1080;
    if (info.render_surface) {
        width = cfg->surface_width ? s32(cfg->surface_width) : width;
        height = cfg->surface_height ? s32(cfg->surface_height) : height;
    }
    g_state->window = std::make_unique<Frontend::WindowSDL>(width, height, info);
    g_surface_window.store(g_state->window.get(), std::memory_order_release);
    // The instance selects the physical device and creates the logical device (with the
    // swapchain extension and a present queue when a surface is involved).
    g_state->instance = std::make_unique<Vulkan::Instance>(*g_state->window, -1,
                                                           settings.vk_validation, false);
    if (Ps4GpuStats::Enabled()) {
        Stats::Install();
    }
    g_state->scheduler = std::make_unique<Vulkan::Scheduler>(*g_state->instance);
    g_state->runtime = std::make_unique<Vulkan::Runtime>(*g_state->instance, *g_state->scheduler);
    g_state->rasterizer = std::make_unique<Vulkan::Rasterizer>(
        *g_state->instance, *g_state->scheduler, *g_state->runtime, g_state->liverpool.get());
    g_state->liverpool->BindRasterizer(g_state->rasterizer.get());
    g_state->presenter = std::make_unique<Ps4Gpu::Presenter>(
        *g_state->instance, *g_state->scheduler, *g_state->rasterizer,
        info.render_surface ? g_state->window.get() : nullptr);
    g_state->present_thread = std::thread(PresentThread);
    return 0;
}

extern "C" int ps4gpu_pause(uint32_t timeout_ms) {
    if (!g_state) {
        return 0;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    {
        std::unique_lock lk{g_pause.mutex};
        if (!g_pause.requested) {
            g_pause.requested = true;
            lk.unlock();
            // The command processor runs commands between PM4 packets and between submissions.
            // It parks first: it may be waiting for a frame the present thread has to free.
            g_state->liverpool->SendCommand([] {
                g_state->rasterizer->Finish(); // submit what is recorded and wait for the GPU
                g_state->rasterizer->GetPipelineCache().PauseBuilding(true);
                std::unique_lock park{g_pause.mutex};
                g_pause.gpu_parked = true;
                g_pause.cv.notify_all();
                g_pause.cv.wait(park, [] { return !g_pause.requested; });
                g_pause.gpu_parked = false;
                g_state->rasterizer->GetPipelineCache().PauseBuilding(false);
            });
            lk.lock();
        }
        if (!g_pause.cv.wait_until(lk, deadline, [] { return g_pause.gpu_parked; })) {
            std::fprintf(stderr,
                         "[ps4gpu] ERROR: pause: the command processor did not stop within %u ms; "
                         "it stops at its next command point\n",
                         timeout_ms);
            return -1;
        }
    }
    {
        std::scoped_lock lk{g_state->flip_mutex};
        g_present_pause.store(true, std::memory_order_release);
    }
    g_state->flip_cv.notify_all();
    std::unique_lock lk{g_pause.mutex};
    if (!g_pause.cv.wait_until(lk, deadline, [] { return g_pause.present_parked; })) {
        std::fprintf(stderr,
                     "[ps4gpu] ERROR: pause: the present thread did not stop within %u ms; it "
                     "stops after the frame it is presenting\n",
                     timeout_ms);
        return -2;
    }
    return 0;
}

extern "C" void ps4gpu_resume(uint64_t clock_offset_ns) {
    if (!g_state) {
        return;
    }
    {
        std::scoped_lock lk{g_pause.mutex};
        g_clock_offset_ns.store(clock_offset_ns, std::memory_order_release);
        g_pause.requested = false;
        g_present_pause.store(false, std::memory_order_release);
    }
    g_pause.cv.notify_all();
}

extern "C" void ps4gpu_shutdown(void) {
    if (!g_state) {
        return;
    }
    ps4gpu_resume(g_clock_offset_ns.load()); // a paused library cannot drain its queues
    g_state->liverpool->WaitGpuIdle();
    {
        std::scoped_lock lk{g_state->flip_mutex};
        g_state->stop = true;
        g_state->flip_cv.notify_all();
    }
    g_state->present_thread.join();
    g_state->scheduler->Finish();
    g_state->presenter.reset();
    g_state->liverpool.reset();
    g_state->rasterizer.reset();
    g_state->runtime.reset();
    g_state->scheduler.reset();
    g_state->instance.reset();
    auto* irq = Platform::IrqC::Instance();
    for (u32 id = 0; id <= 6; ++id) {
        irq->Unregister(static_cast<Platform::InterruptId>(id), g_state);
    }
    irq->Unregister(Platform::InterruptId::GfxEop, g_state);
    irq->Unregister(Platform::InterruptId::GfxFlip, g_state);
    irq->Unregister(Platform::InterruptId::GpuIdle, g_state);
    g_surface_window.store(nullptr, std::memory_order_release);
    delete g_state;
    g_state = nullptr;
}

extern "C" void ps4gpu_memory_mapped(uint64_t guest_addr, uint64_t size) {
    (void)Ps4Gpu::GuestBackingPtr(guest_addr, size, "ps4gpu_memory_mapped");
    g_state->rasterizer->MapMemory(guest_addr, size);
    g_state->rasterizer->RegisterMemory(guest_addr, size);
}

extern "C" void ps4gpu_memory_unmapped(uint64_t guest_addr, uint64_t size) {
    (void)Ps4Gpu::GuestBackingPtr(guest_addr, size, "ps4gpu_memory_unmapped");
    g_state->rasterizer->UnmapMemory(guest_addr, size);
}

extern "C" void ps4gpu_invalidate(uint64_t guest_addr, uint64_t size) {
    if (!g_state || !size) {
        return;
    }
    (void)Ps4Gpu::GuestBackingPtr(guest_addr, size, "ps4gpu_invalidate");
    g_state->rasterizer->InvalidateMemory(guest_addr, size);
}

extern "C" int ps4gpu_set_register(uint32_t index, uint32_t value) {
    if (!g_state || index >= AmdGpu::Regs::NumRegs) {
        return -1;
    }
    g_state->liverpool->regs.reg_array[index] = value;
    return 0;
}

extern "C" int ps4gpu_submit(uint32_t count, const uint64_t* dcb_addrs, const uint32_t* dcb_bytes,
                             const uint64_t* ccb_addrs, const uint32_t* ccb_bytes) {
    if (!g_state) {
        return -1;
    }
    if (const int r = ValidateSubmit(count, dcb_addrs, dcb_bytes, ccb_addrs, ccb_bytes)) {
        return r;
    }
    std::scoped_lock lk{g_state->submit_mutex};
    WaitSubmissionGate();
    PerformSubmit(count, dcb_addrs, dcb_bytes, ccb_addrs, ccb_bytes);
    return 0;
}

extern "C" int ps4gpu_submit_flip(uint32_t count, const uint64_t* dcb_addrs,
                                  const uint32_t* dcb_bytes, const uint64_t* ccb_addrs,
                                  const uint32_t* ccb_bytes, int32_t buffer_index,
                                  int64_t flip_arg) {
    if (!g_state || count == 0) {
        return -1;
    }
    if (const int r = ValidateSubmit(count, dcb_addrs, dcb_bytes, ccb_addrs, ccb_bytes)) {
        return r;
    }
    if (buffer_index < 0 || buffer_index >= s32(MaxDisplayBuffers)) {
        return -4;
    }
    {
        std::scoped_lock lk{g_state->vo_mutex};
        if (g_state->slots[buffer_index].group_index < 0) {
            return -4;
        }
    }
    std::scoped_lock lk{g_state->submit_mutex};
    WaitSubmissionGate();
    if (const int r = PatchFlipRequest(dcb_addrs[count - 1], dcb_bytes[count - 1], buffer_index)) {
        return r;
    }
    {
        std::scoped_lock flk{g_state->flip_mutex};
        ++g_state->pending;
    }
    // sceVideoOutSubmitEopFlip: the PatchedFlip NOP raises GfxFlip on the command processor,
    // which prepares the frame in submission order.
    Platform::IrqC::Instance()->RegisterOnce(
        Platform::InterruptId::GfxFlip, [buffer_index, flip_arg](Platform::InterruptId) {
            SubmitFlipInternal(buffer_index, flip_arg, true);
        });
    PerformSubmit(count, dcb_addrs, dcb_bytes, ccb_addrs, ccb_bytes);
    return 0;
}

extern "C" void ps4gpu_submit_done(void) {
    std::scoped_lock lk{g_state->submit_mutex};
    WaitSubmissionGate();
    {
        std::scoped_lock ilk{g_state->idle_mutex};
        if (!g_state->liverpool->IsGpuIdle()) {
            g_state->submission_lock = true;
        }
    }
    g_state->liverpool->SubmitDone();
    g_state->send_init_packet = true;
}

extern "C" void ps4gpu_wait_idle(void) {
    g_state->liverpool->WaitGpuIdle();
    g_state->liverpool->SendCommand<true>([] { g_state->rasterizer->Finish(); });
}

extern "C" int ps4gpu_map_compute_queue(uint32_t pipe, uint32_t queue, uint64_t ring_addr,
                                        uint32_t ring_dw, uint64_t read_ptr_addr) {
    if (!g_state) {
        return -1;
    }
    if (pipe >= AmdGpu::Liverpool::NumComputePipes) {
        return int(0x80d17000u);
    }
    if (queue >= AmdGpu::Liverpool::NumQueuesPerPipe) {
        return int(0x80d17001u);
    }
    if (ring_addr % 256 != 0) {
        return int(0x80d17003u);
    }
    if (!std::has_single_bit(ring_dw)) {
        return int(0x80d17002u);
    }
    if (read_ptr_addr % 4 != 0) {
        return int(0x80d17004u);
    }
    (void)Ps4Gpu::GuestHostPtr(ring_addr, u64(ring_dw) * 4, "compute ring");
    u32* read_ptr = reinterpret_cast<u32*>(
        Ps4Gpu::GuestBackingPtr(read_ptr_addr, sizeof(u32), "compute read pointer"));
    std::scoped_lock lk{g_state->submit_mutex};
    const auto vqid = g_state->liverpool->asc_queues.Insert(VAddr(ring_addr), read_ptr, ring_dw,
                                                            pipe);
    const u32 gnm_vqid = vqid.index + 1;
    *read_ptr = 0u;
    g_state->asc_next_offs_dw[vqid.index] = 0;
    LOG_INFO(Render, "ps4gpu: compute pipe {} queue {} ring {:#x} ({} dw) -> vqid {}", pipe, queue,
             ring_addr, ring_dw, gnm_vqid);
    return int(gnm_vqid);
}

extern "C" int ps4gpu_unmap_compute_queue(uint32_t vqid) {
    if (!g_state || vqid == 0 || vqid > AmdGpu::Liverpool::NumComputeRings) {
        return -1;
    }
    std::scoped_lock lk{g_state->submit_mutex};
    g_state->liverpool->asc_queues.Erase(Common::SlotId{vqid - 1});
    return 0;
}

extern "C" int ps4gpu_ding_dong(uint32_t gnm_vqid, uint32_t next_offs_dw) {
    if (!g_state || gnm_vqid == 0 || gnm_vqid > AmdGpu::Liverpool::NumComputeRings) {
        return -1;
    }
    std::scoped_lock lk{g_state->submit_mutex};
    WaitSubmissionGate();
    const u32 vqid = gnm_vqid - 1;
    auto& asc_queue = g_state->liverpool->asc_queues[{vqid}];
    auto& offs_dw = g_state->asc_next_offs_dw[vqid];
    if (next_offs_dw > asc_queue.ring_size_dw) {
        return -2;
    }
    if (next_offs_dw == offs_dw) {
        return 0;
    }
    const auto ring = [&](u32 from_dw, u32 count_dw) {
        return std::span<const u32>{reinterpret_cast<const u32*>(Ps4Gpu::GuestHostPtr(
                                        asc_queue.map_addr + u64(from_dw) * 4, u64(count_dw) * 4,
                                        "compute ring submission")),
                                    count_dw};
    };
    if (next_offs_dw < offs_dw && next_offs_dw != 0) {
        // Split at the end of the ring: submit the tail first (sceGnmDingDong).
        g_state->liverpool->SubmitAsc(gnm_vqid, ring(offs_dw, asc_queue.ring_size_dw - offs_dw));
        offs_dw = 0;
    }
    const u32 size_dw = (next_offs_dw ? next_offs_dw : asc_queue.ring_size_dw) - offs_dw;
    const u32 from = offs_dw;
    offs_dw = next_offs_dw;
    g_state->liverpool->SubmitAsc(gnm_vqid, ring(from, size_dw));
    return 0;
}

extern "C" int ps4gpu_register_buffers(int32_t start_index, const uint64_t* addrs, int32_t count,
                                       const Ps4GpuBufferAttr* attr) {
    if (!g_state || !attr || start_index < 0 || count < 0 ||
        start_index + count > s32(MaxDisplayBuffers) || (count && !addrs)) {
        return -1;
    }
    if (attr->width > attr->pitch_in_pixel ||
        (attr->tiling_mode != s32(TilingMode::Tile) && attr->tiling_mode != s32(TilingMode::Linear))) {
        return -2;
    }
    BufferAttributeGroup group{};
    group.is_occupied = true;
    group.attrib.pixel_format = static_cast<PixelFormat>(attr->pixel_format);
    group.attrib.tiling_mode = static_cast<TilingMode>(attr->tiling_mode);
    group.attrib.width = attr->width;
    group.attrib.height = attr->height;
    group.attrib.pitch_in_pixel = attr->pitch_in_pixel;
    // Validate the format (fails closed on an unsupported one) before registering anything.
    (void)GetPixelFormatString(group.attrib.pixel_format);
    s32 group_index;
    {
        std::scoped_lock lk{g_state->vo_mutex};
        for (s32 i = start_index; i < start_index + count; ++i) {
            if (g_state->slots[i].group_index != -1) {
                return -3; // slot occupied
            }
        }
        group_index = 0;
        while (group_index < s32(MaxDisplayBufferGroups) &&
               g_state->groups[group_index].is_occupied) {
            ++group_index;
        }
        if (group_index == s32(MaxDisplayBufferGroups)) {
            return -4;
        }
        g_state->groups[group_index] = group;
        for (s32 i = 0; i < count; ++i) {
            (void)Ps4Gpu::GuestBackingPtr(addrs[i], 1, "VideoOut buffer");
            g_state->slots[start_index + i] = VideoOutBuffer{group_index, addrs[i], 0};
            if (u64* label = VoLabel(start_index + i)) {
                *label = 0;
            }
        }
    }
    // Texture-cache work happens on the command-processor thread.
    g_state->liverpool->SendCommand<true>([&] {
        for (s32 i = 0; i < count; ++i) {
            g_state->presenter->RegisterVideoOutSurface(group, addrs[i]);
        }
    });
    return group_index;
}

extern "C" int ps4gpu_unregister_buffers(int32_t group_index) {
    if (!g_state || group_index < 0 || group_index >= s32(MaxDisplayBufferGroups)) {
        return -1;
    }
    std::scoped_lock lk{g_state->vo_mutex};
    if (!g_state->groups[group_index].is_occupied) {
        return -1;
    }
    g_state->groups[group_index].is_occupied = false;
    for (auto& slot : g_state->slots) {
        if (slot.group_index == group_index) {
            slot.group_index = -1;
        }
    }
    return 0;
}

extern "C" int ps4gpu_flip(int32_t buffer_index, int64_t flip_arg) {
    if (!g_state || buffer_index < -1 || buffer_index >= s32(MaxDisplayBuffers)) {
        return -1;
    }
    if (buffer_index >= 0) {
        std::scoped_lock lk{g_state->vo_mutex};
        if (g_state->slots[buffer_index].group_index < 0) {
            return -4;
        }
    }
    {
        std::scoped_lock lk{g_state->flip_mutex};
        if (buffer_index != -1 && g_state->pending > 16) {
            return -5; // flip queue full (ORBIS_VIDEO_OUT_ERROR_FLIP_QUEUE_FULL)
        }
        ++g_state->pending;
    }
    // Non-EOP flips arrive from any thread; the command processor prepares them in order.
    g_state->liverpool->SendCommand(
        [buffer_index, flip_arg] { SubmitFlipInternal(buffer_index, flip_arg, false); });
    return 0;
}

extern "C" void ps4gpu_flip_counts(uint64_t* presented, uint32_t* pending) {
    std::scoped_lock lk{g_state->flip_mutex};
    if (presented) {
        *presented = g_state->presented;
    }
    if (pending) {
        *pending = g_state->pending;
    }
}

extern "C" void ps4gpu_set_flip_rate(uint32_t rate) {
    std::scoped_lock lk{g_state->flip_mutex};
    g_state->flip_rate = rate > 2 ? 2 : rate;
}

extern "C" int ps4gpu_set_frame_cap(uint32_t fps) {
    if (fps != 30 && fps != 60 && fps != 120 && fps != 240) {
        return -1;
    }
    const u32 rate = fps == 30 ? 1 : 0;
    const u32 hz = fps > kVblankHz ? fps : kVblankHz;
    const bool changed = g_min_flip_rate.exchange(rate) != rate;
    if ((g_high_rate_hz.exchange(hz) != hz) || changed) {
        if (fps != kVblankHz) {
            std::fprintf(stderr, "[ps4gpu] frame-rate cap %u FPS during songs (60 elsewhere)\n", fps);
        } else {
            std::fprintf(stderr, "[ps4gpu] frame-rate cap %u FPS\n", fps);
        }
    }
    return 0;
}

extern "C" void ps4gpu_high_rate_frame(void) {
    const u64 until = GameNowNs() + kHighRateHoldNs;
    g_high_rate_until_ns.store(until, std::memory_order_relaxed);
}

extern "C" uint32_t ps4gpu_present_hz(void) {
    return PresentHz(GameNowNs());
}

extern "C" void ps4gpu_set_surface_size(uint32_t width, uint32_t height) {
    Frontend::WindowSDL* window = g_surface_window.load(std::memory_order_acquire);
    if (!window || width == 0 || height == 0) {
        return;
    }
    // The presenter compares this size with the swapchain at its next present and recreates it.
    window->SetSize(static_cast<s32>(width), static_cast<s32>(height));
}

extern "C" uint64_t ps4gpu_vblank_tick_ns(uint64_t tick) {
    return VblankTickNs(tick);
}

extern "C" uint64_t ps4gpu_next_flip_tick(uint64_t now_ns, int have_last, uint64_t last_tick,
                                          uint32_t rate) {
    return NextFlipTick(now_ns, have_last != 0, last_tick, rate, kVblankHz);
}

extern "C" uint64_t ps4gpu_present_tick_ns(uint64_t tick, uint32_t hz) {
    return PresentTickNs(tick, hz);
}

extern "C" uint64_t ps4gpu_next_present_tick(uint64_t now_ns, int have_last, uint64_t last_tick,
                                             uint32_t rate, uint32_t hz) {
    return NextFlipTick(now_ns, have_last != 0, last_tick, rate, hz);
}

extern "C" void ps4gpu_set_frame_dump(uint32_t every,
                                      void (*dump)(const uint8_t*, uint32_t, uint32_t, uint64_t,
                                                   void*),
                                      void* user) {
    std::scoped_lock lk{g_state->flip_mutex};
    g_state->dump = dump;
    g_state->dump_user = user;
    g_state->dump_every = dump ? (every ? every : 30) : 0;
}

extern "C" int ps4gpu_read_scanout(uint64_t guest_addr, uint32_t width, uint32_t height,
                                   uint32_t pitch, uint32_t pixel_format, int32_t tiling_mode,
                                   uint8_t* rgba) {
    BufferAttributeGroup group{};
    group.is_occupied = true;
    group.attrib.pixel_format = static_cast<PixelFormat>(pixel_format);
    group.attrib.tiling_mode = static_cast<TilingMode>(tiling_mode);
    group.attrib.width = width;
    group.attrib.height = height;
    group.attrib.pitch_in_pixel = pitch;
    int rc = -1;
    // Texture-cache work happens on the GPU command-processor thread, as the presenter does.
    g_state->liverpool->SendCommand<true>([&] {
        auto& texture_cache = g_state->rasterizer->GetTextureCache();
        auto desc = VideoCore::TextureCache::ImageDesc{group, guest_addr};
        const auto image_id = texture_cache.FindImage(desc);
        texture_cache.UpdateImage(image_id);
        auto& image = texture_cache.GetImage(image_id);
        const auto format = image.info.pixel_format;
        // A8R8G8B8 buffers are stored as RGBA images and displayed through a BGRA view, i.e.
        // the stored bytes are B,G,R,A. Interpret the bytes by the VideoOut pixel format.
        const bool is8888 = format == vk::Format::eB8G8R8A8Unorm ||
                            format == vk::Format::eB8G8R8A8Srgb ||
                            format == vk::Format::eR8G8B8A8Unorm ||
                            format == vk::Format::eR8G8B8A8Srgb;
        const bool bgra = static_cast<PixelFormat>(pixel_format) == PixelFormat::A8R8G8B8Srgb;
        if (!is8888 ||
            (!bgra && static_cast<PixelFormat>(pixel_format) != PixelFormat::A8B8G8R8Srgb)) {
            LOG_CRITICAL(Render, "ps4gpu: unsupported scanout readback format {}",
                         vk::to_string(format));
            rc = -3;
            return;
        }
        const u64 bytes = u64(width) * height * 4;
        auto& runtime = g_state->rasterizer->GetRuntime();
        const auto download =
            runtime.GetStagingPool().Request(bytes, VideoCore::MemoryType::HostCached, 16, false);
        const vk::BufferImageCopy copy = {
            .bufferOffset = download.offset,
            .bufferRowLength = width,
            .bufferImageHeight = height,
            .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                 .mipLevel = 0,
                                 .baseArrayLayer = 0,
                                 .layerCount = 1},
            .imageOffset = {0, 0, 0},
            .imageExtent = {width, height, 1},
        };
        runtime.DownloadImage(&image, download.buffer, std::span{&copy, 1});
        g_state->scheduler->Finish();
        download.Invalidate();
        const u8* src = download.mapped;
        for (u64 i = 0; i < u64(width) * height; ++i) {
            rgba[i * 4 + 0] = src[i * 4 + (bgra ? 2 : 0)];
            rgba[i * 4 + 1] = src[i * 4 + 1];
            rgba[i * 4 + 2] = src[i * 4 + (bgra ? 0 : 2)];
            rgba[i * 4 + 3] = 255; // the presenter excludes alpha from the output frame
        }
        rc = 0;
    });
    return rc;
}

extern "C" int ps4gpu_handle_fault(void* ucontext, void* host_fault_addr) {
    if (!g_state || !Ps4Gpu::IsHostInGuestWindow(host_fault_addr)) {
        return 0;
    }
    const u64 guest = Ps4Gpu::HostToGuest(host_fault_addr, "fault");
    static std::atomic<u64> faults{0};
    if (const u64 n = ++faults; (n & (n - 1)) == 0 && n >= 1024) {
        std::fprintf(stderr, "[ps4gpu] %llu tracked-page faults so far (latest guest 0x%llx)\n",
                     (unsigned long long)n, (unsigned long long)guest);
    }
    if (!Core::Signals::Instance()->DispatchAccessViolation(
            ucontext, reinterpret_cast<void*>(static_cast<uintptr_t>(guest)))) {
        return 0;
    }
    // The page manager claims every fault inside GPU-mapped memory. A page it did not protect
    // (or one the command processor re-protects in the meantime) faults again; a retry is
    // normal, but the same access faulting repeatedly on one thread would loop forever, so it
    // is reported as unhandled (the host's crash handler then stops with diagnostics).
    static thread_local const void* last_addr = nullptr;
    static thread_local u32 repeats = 0;
    static thread_local u64 streak_start = 0;
    if (host_fault_addr == last_addr) {
        // A livelock faults millions of times per second; a write that the command processor
        // re-protects once per frame does not reach this within the window.
        if (++repeats >= 1'000'000 && NowNs() - streak_start < 5'000'000'000ull) {
            std::fprintf(stderr, "[ps4gpu] fault at guest 0x%llx repeated %u times; the page "
                                 "stays inaccessible; not handled\n",
                         (unsigned long long)guest, repeats);
            repeats = 0;
            last_addr = nullptr;
            return 0;
        }
        if (repeats >= 1'000'000) {
            repeats = 0;
            streak_start = NowNs();
        }
    } else {
        last_addr = host_fault_addr;
        repeats = 0;
        streak_start = NowNs();
    }
    return 1;
}
