// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: VideoOut presentation for the vendored shadPS4 GPU stack. Adapted from shadPS4
// c9018ee src/video_core/renderer_vulkan/vk_presenter.cpp (Copyright 2024 shadPS4 Emulator
// Project, GPL-2.0-or-later): the same frame model (a guest VideoOut buffer is resolved through
// the texture cache and drawn by the post-processing pass into a host frame image on the
// command-processor thread, in submission order; the present thread blits that frame to the
// swapchain), without shadPS4's ImGui layers, FSR, splash and screenshot features (the project's
// settings menu, menu.h, is drawn over the blit while open). The swapchain targets the
// host's CAMetalLayer through VK_EXT_metal_surface; without a layer the presenter is headless
// (frames are prepared and can be read back, nothing is shown).
#pragma once

#include <condition_variable>
#include <memory>
#include <mutex>
#include <queue>
#include <utility>
#include <vector>

#include "core/libraries/videoout/buffer.h"
#include "display_passes.h"
#include "perf_overlay.h"
#include "video_core/renderer_vulkan/host_passes/pp_pass.h"
#include "video_core/renderer_vulkan/vk_presenter.h"

namespace Frontend {
class WindowSDL;
}

namespace Vulkan {
class Instance;
class Scheduler;
class Rasterizer;
class Swapchain;
} // namespace Vulkan

namespace Ps4Gpu {

class Presenter {
public:
    // window == nullptr: headless.
    Presenter(Vulkan::Instance& instance, Vulkan::Scheduler& draw_scheduler,
              Vulkan::Rasterizer& rasterizer, Frontend::WindowSDL* window);
    ~Presenter();

    // Command-processor thread.
    void RegisterVideoOutSurface(const Libraries::VideoOut::BufferAttributeGroup& attribute,
                                 VAddr guest_address);
    Vulkan::Frame* PrepareFrame(const Libraries::VideoOut::BufferAttributeGroup& attribute,
                                VAddr guest_address);
    Vulkan::Frame* PrepareBlankFrame();

    // Present thread. When dump is set, the frame is read back (BGRA8) after presentation.
    using DumpFn = void (*)(const u8* bgra, u32 width, u32 height, void* user);
    void Present(Vulkan::Frame* frame, DumpFn dump, void* dump_user);
    // Present thread: waits until the GPU executed everything presentation submitted so far.
    void FinishPresent();
    // Present thread: swapchain presents since the last call and the time spent waiting for a
    // drawable (vkAcquireNextImageKHR, i.e. CAMetalLayer nextDrawable), for the present log.
    struct PresentStats {
        u32 presents{};
        u64 acquire_ns_sum{};
        u64 acquire_ns_max{};
    };
    PresentStats TakePresentStats() {
        return std::exchange(present_stats, PresentStats{});
    }

private:
    Vulkan::Frame* GetRenderFrame(u32 width, u32 height);
    void RecreateFrame(Vulkan::Frame* frame, u32 width, u32 height);
    void ReleaseFrame(Vulkan::Frame* frame);
    void ReadBack(Vulkan::Frame* frame, DumpFn dump, void* dump_user);
    void CreateOverlay();
    void DrawOverlay(Vulkan::Frame* frame, vk::CommandBuffer cmdbuf, vk::Image target,
                     vk::Extent2D extent, vk::Rect2D game);
    // Records the open settings menu over the target; returns the target's resulting layout.
    vk::ImageLayout DrawMenu(vk::CommandBuffer cmdbuf, vk::Image target, vk::Extent2D extent);
    // Development (decision 0007 measurements): PS4GPU_PRESENT_TIMING=1 logs the GPU time of the
    // scaling step (blit or display passes) from timestamps; PS4GPU_PRESENT_DUMP_DIR=<dir> writes
    // the scaled drawable (before overlay and menu) every PS4GPU_PRESENT_DUMP_EVERY presents (600)
    // as raw BGRA8 present-NNNNNN-WxH.bgra.
    void CreatePresentTiming();
    void BeginPresentTiming(vk::CommandBuffer cmdbuf, u32 slot);
    void EndPresentTiming(vk::CommandBuffer cmdbuf, u32 slot);
    void DumpPresented(vk::CommandBuffer cmdbuf, vk::Image target, vk::Extent2D extent, u32 index,
                       vk::ImageLayout layout = vk::ImageLayout::eTransferDstOptimal);
    void WritePresentedDump();

    Vulkan::Instance& instance;
    Vulkan::Scheduler& draw_scheduler;
    Vulkan::Rasterizer& rasterizer;
    Frontend::WindowSDL* window;
    std::unique_ptr<Vulkan::Scheduler> present_scheduler;
    std::unique_ptr<Vulkan::Swapchain> swapchain;
    vk::Format frame_format;
    Vulkan::HostPasses::PostProcessingPass pp_pass;
    Vulkan::HostPasses::PostProcessingPass::Settings pp_settings{};
    std::vector<Vulkan::Frame> frames;
    std::queue<Vulkan::Frame*> free_queue;
    std::mutex free_mutex;
    std::condition_variable free_cv;

    // Performance overlay (ps4gpu_set_perf_overlay): one host-visible staging buffer per frame
    // slot (reused only after the slot's present_done fence, like the frame image). Created with
    // the swapchain so the overlay can be switched on at any time.
    struct OverlayBuffer {
        VkBuffer buffer{};
        VmaAllocation allocation{};
        void* mapped{};
    };
    std::unique_ptr<PerfOverlay> overlay;
    std::vector<OverlayBuffer> overlay_buffers;
    bool overlay_bgra{true};

    // Optional FXAA / FSR 1 / downscale passes (decision 0007); unused at the default options.
    DisplayPasses display_passes;
    PresentStats present_stats;
    const char* present_mode{"blit"};
    // Development timing and drawable dumps (see CreatePresentTiming).
    vk::UniqueQueryPool timing_pool;
    std::vector<bool> timing_written;
    double timing_sum_ms{};
    double timing_max_ms{};
    u32 timing_count{};
    const char* timing_mode{""};
    u64 present_count{};
    u32 present_dump_every{};
    bool present_dump{};
    VkBuffer dump_buffer{};
    VmaAllocation dump_allocation{};
    void* dump_mapped{};
    vk::Extent2D dump_extent{};
    bool dump_reference{}; // this dump also has the default blit of the same frame
};

} // namespace Ps4Gpu
