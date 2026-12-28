// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: VideoOut presentation (see presenter.h). Frame preparation follows shadPS4 c9018ee
// Presenter::PrepareFrame/PrepareBlankFrame/GetRenderFrame/RecreateFrame; presentation blits the
// prepared frame into the swapchain image (letterboxed) instead of drawing it through ImGui.
#include "presenter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

#include <vk_mem_alloc.h>

#include "common/assert.h"
#include "common/logging/log.h"
#include "menu.h"
#include "ps4gpu.h"
#include "sdl_window.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_swapchain.h"
#include "video_core/texture_cache/image.h"
#include "video_core/texture_cache/sampler.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Ps4Gpu {

using namespace Vulkan;

namespace {

constexpr u32 NumFrames = 3;

// ps4gpu_set_perf_overlay; read by the present thread every frame.
std::atomic<bool> g_perf_overlay_enabled{false};

// ps4gpu_set_perf_overlay_layout: the host's display scale (drawable pixels per point, 0 when unknown,
// as on macOS) and the safe-area insets in points; read by the present thread every frame.
std::atomic<float> g_overlay_pixels_per_point{0.f};
std::atomic<float> g_overlay_inset_top_pt{0.f};
std::atomic<float> g_overlay_inset_left_pt{0.f};

// ps4gpu_set_image_area: the part of the drawable the game frame is fitted into, as fractions packed into
// four 16-bit fixed-point values x, y, w, h (0..65535 = 0..1), so the present thread never reads half of an
// update; 0 = the whole drawable. The same packing as the runtime's touch mapping (ps4_game_mouse.c).
std::atomic<u64> g_image_area{0};

// ps4gpu_set_scaling / ps4gpu_set_post_aa (decision 0007); read by the present thread every frame.
std::atomic<int> g_scaling_filter{ScalingLinear};
std::atomic<int> g_scaling_sharpness{8};
std::atomic<int> g_post_aa{PostAaOff};

vk::Format GetFrameViewFormat(Libraries::VideoOut::PixelFormat format) {
    switch (format) {
    case Libraries::VideoOut::PixelFormat::A8B8G8R8Srgb:
        return vk::Format::eR8G8B8A8Srgb;
    case Libraries::VideoOut::PixelFormat::A8R8G8B8Srgb:
        return vk::Format::eB8G8R8A8Srgb;
    case Libraries::VideoOut::PixelFormat::A2R10G10B10:
    case Libraries::VideoOut::PixelFormat::A2R10G10B10Srgb:
    case Libraries::VideoOut::PixelFormat::A2R10G10B10Bt2020Pq:
        return vk::Format::eA2R10G10B10UnormPack32;
    default:
        break;
    }
    UNREACHABLE_MSG("ps4gpu: unsupported VideoOut pixel format {:#x}", static_cast<u32>(format));
    return {};
}

// Largest rectangle with the frame's aspect ratio centered in the destination (shadPS4 FitImage).
vk::Rect2D FitImage(s32 frame_width, s32 frame_height, s32 dst_width, s32 dst_height) {
    const float frame_aspect = static_cast<float>(frame_width) / frame_height;
    const float dst_aspect = static_cast<float>(dst_width) / dst_height;
    s32 width = dst_width;
    s32 height = dst_height;
    if (dst_aspect > frame_aspect) {
        width = static_cast<s32>(dst_height * frame_aspect);
    } else {
        height = static_cast<s32>(dst_width / frame_aspect);
    }
    return vk::Rect2D{{(dst_width - width) / 2, (dst_height - height) / 2},
                      {static_cast<u32>(width), static_cast<u32>(height)}};
}

constexpr vk::ImageSubresourceRange ColorRange{
    .aspectMask = vk::ImageAspectFlagBits::eColor,
    .baseMipLevel = 0,
    .levelCount = 1,
    .baseArrayLayer = 0,
    .layerCount = 1,
};

} // namespace

vk::Rect2D ImageArea(vk::Extent2D extent) {
    const u64 packed = g_image_area.load(std::memory_order_relaxed);
    if (packed == 0) {
        return vk::Rect2D{{0, 0}, extent};
    }
    const auto part = [packed](int index, u32 size) {
        return static_cast<s32>(std::lround(static_cast<double>((packed >> (16 * index)) & 0xffff) /
                                            65535.0 * size));
    };
    const s32 x = std::clamp(part(0, extent.width), 0, static_cast<s32>(extent.width));
    const s32 y = std::clamp(part(1, extent.height), 0, static_cast<s32>(extent.height));
    const s32 w = std::clamp(part(2, extent.width), 0, static_cast<s32>(extent.width) - x);
    const s32 h = std::clamp(part(3, extent.height), 0, static_cast<s32>(extent.height) - y);
    if (w <= 0 || h <= 0) {
        return vk::Rect2D{{0, 0}, extent};
    }
    return vk::Rect2D{{x, y}, {static_cast<u32>(w), static_cast<u32>(h)}};
}

Presenter::Presenter(Instance& instance_, Scheduler& draw_scheduler_, Rasterizer& rasterizer_,
                     Frontend::WindowSDL* window_)
    : instance{instance_}, draw_scheduler{draw_scheduler_}, rasterizer{rasterizer_},
      window{window_} {
    present_scheduler = std::make_unique<Scheduler>(instance);
    if (window) {
        swapchain = std::make_unique<Swapchain>(instance, *window);
        frame_format = swapchain->GetSurfaceFormat().format;
        LOG_INFO(Render_Vulkan, "ps4gpu: swapchain {}x{} format {}, {} images",
                 swapchain->GetWidth(), swapchain->GetHeight(), vk::to_string(frame_format),
                 swapchain->GetImageCount());
    } else {
        frame_format = vk::Format::eB8G8R8A8Unorm;
    }
    const vk::Device device = instance.GetDevice();
    frames.resize(NumFrames);
    for (u32 i = 0; i < NumFrames; ++i) {
        frames[i].id = static_cast<u8>(i);
        frames[i].present_done = Check<"create present done fence">(
            device.createFence({.flags = vk::FenceCreateFlagBits::eSignaled}));
        free_queue.push(&frames[i]);
    }
    pp_pass.Create(device, frame_format);
    if (window) {
        CreateOverlay();
        display_passes.Create(device, instance.GetAllocator(), frame_format, NumFrames);
        CreatePresentTiming();
    }
}

void Presenter::CreateOverlay() {
    switch (frame_format) {
    case vk::Format::eB8G8R8A8Unorm:
    case vk::Format::eB8G8R8A8Srgb:
        overlay_bgra = true;
        break;
    case vk::Format::eR8G8B8A8Unorm:
    case vk::Format::eR8G8B8A8Srgb:
        overlay_bgra = false;
        break;
    default:
        std::fprintf(stderr, "[ps4gpu] performance overlay unavailable for swapchain format %s\n",
                     vk::to_string(frame_format).c_str());
        return;
    }
    const vk::BufferCreateInfo buffer_ci{
        .size = u64(PerfOverlay::Width(PerfOverlay::MaxScale)) *
                PerfOverlay::Height(PerfOverlay::MaxScale) * 4,
        .usage = vk::BufferUsageFlagBits::eTransferSrc,
    };
    const VmaAllocationCreateInfo alloc_ci{
        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                 VMA_ALLOCATION_CREATE_MAPPED_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
    };
    overlay_buffers.resize(NumFrames);
    for (auto& slot : overlay_buffers) {
        VmaAllocationInfo info{};
        VkBufferCreateInfo unsafe_ci = static_cast<VkBufferCreateInfo>(buffer_ci);
        const VkResult result = vmaCreateBuffer(instance.GetAllocator(), &unsafe_ci, &alloc_ci,
                                                &slot.buffer, &slot.allocation, &info);
        ASSERT_MSG(result == VK_SUCCESS, "ps4gpu: overlay buffer allocation failed: {}",
                   vk::to_string(vk::Result{result}));
        slot.mapped = info.pMappedData;
    }
    overlay = std::make_unique<PerfOverlay>();
}

void Presenter::DrawOverlay(Frame* frame, vk::CommandBuffer cmdbuf, vk::Image target,
                            vk::Extent2D extent, vk::Rect2D game) {
    const float ppp = g_overlay_pixels_per_point.load(std::memory_order_relaxed);
    const u32 scale = PerfOverlay::ScaleFor(ppp);
    const s32 width = static_cast<s32>(PerfOverlay::Width(scale));
    const s32 height = static_cast<s32>(PerfOverlay::Height(scale));
    // Unknown display scale (macOS): 8 drawable pixels from the corner, as before. Otherwise 4 points
    // from the safe-area edge. The safe-area insets are in points and are zero where none apply.
    const s32 pad = ppp > 0.f ? static_cast<s32>(std::lround(4.f * ppp)) : 8;
    const s32 safe_left = static_cast<s32>(std::lround(g_overlay_inset_left_pt.load() * ppp));
    const s32 safe_top = static_cast<s32>(std::lround(g_overlay_inset_top_pt.load() * ppp));
    // Inside the game image when it fits there (the letterbox or pillarbox side is not used), else
    // inside the whole drawable.
    const vk::Rect2D areas[]{game, vk::Rect2D{{0, 0}, extent}};
    s32 x0 = 0, y0 = 0;
    bool placed = false;
    for (const auto& area : areas) {
        const s32 ax = static_cast<s32>(area.offset.x), ay = static_cast<s32>(area.offset.y);
        const s32 aw = static_cast<s32>(area.extent.width), ah = static_cast<s32>(area.extent.height);
        x0 = std::max(ax, safe_left) + pad;
        y0 = std::max(ay, safe_top) + pad;
        if (x0 + width <= ax + aw && y0 + height <= ay + ah) {
            placed = true;
            break;
        }
    }
    if (!placed) {
        return;
    }
    // The frame slot's previous copy finished before its present_done fence was waited on.
    const auto& slot = overlay_buffers[frame->id];
    overlay->Render(static_cast<u8*>(slot.mapped), overlay_bgra, scale);
    (void)vmaFlushAllocation(instance.GetAllocator(), slot.allocation, 0, VK_WHOLE_SIZE);
    // The blit wrote the same image region: order the copy after it.
    const auto blit_done = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .oldLayout = vk::ImageLayout::eTransferDstOptimal,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = target,
        .subresourceRange = ColorRange,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1,
                                               .pImageMemoryBarriers = &blit_done});
    const vk::BufferImageCopy region{
        .bufferOffset = 0,
        .bufferRowLength = static_cast<u32>(width),
        .bufferImageHeight = static_cast<u32>(height),
        .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .imageOffset = {x0, y0, 0},
        .imageExtent = {static_cast<u32>(width), static_cast<u32>(height), 1},
    };
    cmdbuf.copyBufferToImage(vk::Buffer{slot.buffer}, target,
                             vk::ImageLayout::eTransferDstOptimal, region);
}

vk::ImageLayout Presenter::DrawMenu(vk::CommandBuffer cmdbuf, vk::Image target,
                                    vk::Extent2D extent) {
    if (!Menu::BeginFrame(instance, swapchain->GetSurfaceFormat().format, NumFrames, extent)) {
        return vk::ImageLayout::eTransferDstOptimal;
    }
    // Font-atlas uploads first (transfer commands, outside rendering).
    Menu::RecordUploads(cmdbuf);
    const auto to_attachment = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .dstAccessMask =
            vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite,
        .oldLayout = vk::ImageLayout::eTransferDstOptimal,
        .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .image = target,
        .subresourceRange = ColorRange,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1,
                                               .pImageMemoryBarriers = &to_attachment});
    const vk::RenderingAttachmentInfo attachment{
        .imageView = swapchain->ImageView(),
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmdbuf.beginRendering(vk::RenderingInfo{
        .renderArea = {{0, 0}, extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &attachment,
    });
    Menu::RecordDraw(cmdbuf);
    cmdbuf.endRendering();
    return vk::ImageLayout::eColorAttachmentOptimal;
}

Presenter::~Presenter() {
    draw_scheduler.Finish();
    present_scheduler->Finish();
    const vk::Device device = instance.GetDevice();
    (void)device.waitIdle();
    Menu::Shutdown();
    for (auto& frame : frames) {
        if (frame.image_view) {
            device.destroyImageView(frame.image_view);
        }
        if (frame.image) {
            vmaDestroyImage(instance.GetAllocator(), frame.image, frame.allocation);
        }
        device.destroyFence(frame.present_done);
    }
    for (auto& slot : overlay_buffers) {
        vmaDestroyBuffer(instance.GetAllocator(), slot.buffer, slot.allocation);
    }
    if (dump_buffer) {
        vmaDestroyBuffer(instance.GetAllocator(), dump_buffer, dump_allocation);
    }
    swapchain.reset();
}

void Presenter::RegisterVideoOutSurface(const Libraries::VideoOut::BufferAttributeGroup& attribute,
                                        VAddr guest_address) {
    auto& texture_cache = rasterizer.GetTextureCache();
    auto desc = VideoCore::TextureCache::ImageDesc{attribute, guest_address};
    const auto image_id = texture_cache.FindImage(desc);
    texture_cache.GetImage(image_id).usage.vo_surface = 1u;
}

void Presenter::RecreateFrame(Frame* frame, u32 width, u32 height) {
    const vk::Device device = instance.GetDevice();
    if (frame->image) {
        display_passes.ForgetImage(frame->image);
    }
    if (frame->image_view) {
        device.destroyImageView(frame->image_view);
    }
    if (frame->image) {
        vmaDestroyImage(instance.GetAllocator(), frame->image, frame->allocation);
    }
    const vk::ImageCreateInfo image_info = {
        .flags = vk::ImageCreateFlagBits::eMutableFormat,
        .imageType = vk::ImageType::e2D,
        .format = frame_format,
        .extent = {width, height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = vk::SampleCountFlagBits::e1,
        .usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst |
                 vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eSampled,
    };
    const VmaAllocationCreateInfo alloc_info = {
        .flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
    };
    VkImage image{};
    VkImageCreateInfo unsafe_info = static_cast<VkImageCreateInfo>(image_info);
    const VkResult result = vmaCreateImage(instance.GetAllocator(), &unsafe_info, &alloc_info,
                                           &image, &frame->allocation, nullptr);
    ASSERT_MSG(result == VK_SUCCESS, "ps4gpu: frame image allocation failed: {}",
               vk::to_string(vk::Result{result}));
    frame->image = vk::Image{image};
    frame->image_view = Check<"create frame image view">(device.createImageView({
        .image = frame->image,
        .viewType = vk::ImageViewType::e2D,
        .format = frame_format,
        .subresourceRange = ColorRange,
    }));
    frame->width = width;
    frame->height = height;
}

Frame* Presenter::GetRenderFrame(u32 width, u32 height) {
    Frame* frame;
    {
        std::unique_lock lock{free_mutex};
        free_cv.wait(lock, [this] { return !free_queue.empty(); });
        frame = free_queue.front();
        free_queue.pop();
    }
    const vk::Device device = instance.GetDevice();
    while (true) {
        const vk::Result result =
            device.waitForFences(frame->present_done, false, std::numeric_limits<u64>::max());
        if (result == vk::Result::eSuccess) {
            break;
        }
        ASSERT_MSG(result == vk::Result::eTimeout, "ps4gpu: waiting for a frame failed: {}",
                   vk::to_string(result));
    }
    if (frame->width != width || frame->height != height || !frame->image) {
        RecreateFrame(frame, width, height);
    }
    return frame;
}

void Presenter::ReleaseFrame(Frame* frame) {
    std::scoped_lock lock{free_mutex};
    free_queue.push(frame);
    free_cv.notify_one();
}

Frame* Presenter::PrepareFrame(const Libraries::VideoOut::BufferAttributeGroup& attribute,
                               VAddr guest_address) {
    auto& texture_cache = rasterizer.GetTextureCache();
    auto desc = VideoCore::TextureCache::ImageDesc{attribute, guest_address};
    const auto image_id = texture_cache.FindImage(desc);
    texture_cache.UpdateImage(image_id);
    auto& image = texture_cache.GetImage(image_id);
    const vk::Extent2D image_size{image.info.size.width, image.info.size.height};

    Frame* frame = GetRenderFrame(image_size.width, image_size.height);

    draw_scheduler.EndRendering();
    const auto cmdbuf = draw_scheduler.CommandBuffer();
    const auto pre_barrier = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .image = frame->image,
        .subresourceRange = ColorRange,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &pre_barrier,
    });

    VideoCore::ImageViewInfo view_info{};
    view_info.format = GetFrameViewFormat(attribute.attrib.pixel_format);
    // Exclude alpha from the output frame (as shadPS4).
    view_info.mapping.a = AmdGpu::CompSwizzle::One;
    const auto image_view = *image.FindView(view_info).image_view;

    auto& runtime = rasterizer.GetRuntime();
    runtime.Transit(&image, vk::ImageLayout::eShaderReadOnlyOptimal,
                    vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderRead);
    runtime.FlushBarriers();

    pp_settings.srgb_input =
        attribute.attrib.pixel_format == Libraries::VideoOut::PixelFormat::A2R10G10B10Srgb;
    pp_pass.Render(cmdbuf, image_view, image_size, *frame, pp_settings);

    frame->ready_semaphore = draw_scheduler.GetWorkSemaphore()->Handle();
    frame->ready_tick = draw_scheduler.CurrentTick();
    SubmitInfo info{};
    draw_scheduler.Flush(info);
    return frame;
}

Frame* Presenter::PrepareBlankFrame() {
    Frame* frame = GetRenderFrame(frames[0].width ? frames[0].width : 1920,
                                  frames[0].height ? frames[0].height : 1080);
    draw_scheduler.EndRendering();
    const auto cmdbuf = draw_scheduler.CommandBuffer();
    const auto to_dst = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryRead,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = frame->image,
        .subresourceRange = ColorRange,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1,
                                               .pImageMemoryBarriers = &to_dst});
    cmdbuf.clearColorImage(frame->image, vk::ImageLayout::eTransferDstOptimal,
                           vk::ClearColorValue{std::array<float, 4>{0.f, 0.f, 0.f, 1.f}},
                           ColorRange);
    const auto to_general = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead,
        .oldLayout = vk::ImageLayout::eTransferDstOptimal,
        .newLayout = vk::ImageLayout::eGeneral,
        .image = frame->image,
        .subresourceRange = ColorRange,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1,
                                               .pImageMemoryBarriers = &to_general});
    frame->ready_semaphore = draw_scheduler.GetWorkSemaphore()->Handle();
    frame->ready_tick = draw_scheduler.CurrentTick();
    SubmitInfo info{};
    draw_scheduler.Flush(info);
    return frame;
}

void Presenter::ReadBack(Frame* frame, DumpFn dump, void* dump_user) {
    // Synchronous development readback of the prepared frame (BGRA8 or RGBA8 frame format).
    const u64 bytes = u64(frame->width) * frame->height * 4;
    const vk::BufferCreateInfo buffer_ci{
        .size = bytes,
        .usage = vk::BufferUsageFlagBits::eTransferDst,
    };
    const VmaAllocationCreateInfo alloc_ci{
        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
    };
    VkBuffer buffer{};
    VmaAllocation allocation{};
    VmaAllocationInfo allocation_info{};
    VkBufferCreateInfo unsafe_ci = static_cast<VkBufferCreateInfo>(buffer_ci);
    ASSERT(vmaCreateBuffer(instance.GetAllocator(), &unsafe_ci, &alloc_ci, &buffer, &allocation,
                           &allocation_info) == VK_SUCCESS);
    auto& scheduler = *present_scheduler;
    const auto cmdbuf = scheduler.CommandBuffer();
    const auto to_src = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
        .oldLayout = vk::ImageLayout::eGeneral,
        .newLayout = vk::ImageLayout::eTransferSrcOptimal,
        .image = frame->image,
        .subresourceRange = ColorRange,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1,
                                               .pImageMemoryBarriers = &to_src});
    cmdbuf.copyImageToBuffer(frame->image, vk::ImageLayout::eTransferSrcOptimal, vk::Buffer{buffer},
                             vk::BufferImageCopy{
                                 .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                 .imageExtent = {frame->width, frame->height, 1},
                             });
    const auto to_general = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eTransferRead,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead,
        .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
        .newLayout = vk::ImageLayout::eGeneral,
        .image = frame->image,
        .subresourceRange = ColorRange,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1,
                                               .pImageMemoryBarriers = &to_general});
    SubmitInfo info{};
    info.AddWait(frame->ready_semaphore, frame->ready_tick);
    scheduler.Flush(info);
    scheduler.Finish();
    vmaInvalidateAllocation(instance.GetAllocator(), allocation, 0, VK_WHOLE_SIZE);
    std::vector<u8> bgra(bytes);
    const u8* src = static_cast<const u8*>(allocation_info.pMappedData);
    const bool rgba = frame_format == vk::Format::eR8G8B8A8Unorm ||
                      frame_format == vk::Format::eR8G8B8A8Srgb;
    for (u64 i = 0; i < u64(frame->width) * frame->height; ++i) {
        bgra[i * 4 + 0] = src[i * 4 + (rgba ? 2 : 0)];
        bgra[i * 4 + 1] = src[i * 4 + 1];
        bgra[i * 4 + 2] = src[i * 4 + (rgba ? 0 : 2)];
        bgra[i * 4 + 3] = 255;
    }
    vmaDestroyBuffer(instance.GetAllocator(), buffer, allocation);
    dump(bgra.data(), frame->width, frame->height, dump_user);
}

void Presenter::FinishPresent() {
    present_scheduler->Finish();
}

void Presenter::Present(Frame* frame, DumpFn dump, void* dump_user) {
    if (dump) {
        ReadBack(frame, dump, dump_user);
    }
    if (!swapchain) {
        // Headless: the frame was prepared (and optionally read back); nothing is shown.
        auto& scheduler = *present_scheduler;
        const auto reset = instance.GetDevice().resetFences(frame->present_done);
        ASSERT(reset == vk::Result::eSuccess);
        SubmitInfo info{};
        info.AddWait(frame->ready_semaphore, frame->ready_tick);
        info.AddSignal(frame->present_done);
        scheduler.Flush(info);
        ReleaseFrame(frame);
        return;
    }
    // Recreate destroys the old swapchain and calls device.waitIdle(). Exclude
    // concurrent queue submissions, including on the resize and acquire paths.
    const auto size = window->GetSize();
    if (size.width != static_cast<s32>(swapchain->GetWidth()) ||
        size.height != static_cast<s32>(swapchain->GetHeight())) {
        std::scoped_lock submit_lock{Scheduler::submit_mutex};
        swapchain->Recreate(size.width, size.height);
    }
    const auto acquire_start = std::chrono::steady_clock::now();
    if (!swapchain->AcquireNextImage()) {
        {
            std::scoped_lock submit_lock{Scheduler::submit_mutex};
            const auto latest = window->GetSize();
            swapchain->Recreate(latest.width, latest.height);
        }
        if (!swapchain->AcquireNextImage()) {
            LOG_WARNING(Render_Vulkan, "ps4gpu: swapchain image not acquired; frame skipped");
            ReleaseFrame(frame);
            return;
        }
    }
    const u64 acquire_ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                std::chrono::steady_clock::now() - acquire_start)
                                                .count());
    present_stats.acquire_ns_sum += acquire_ns;
    present_stats.acquire_ns_max = std::max(present_stats.acquire_ns_max, acquire_ns);
    ++present_stats.presents;
    const auto reset = instance.GetDevice().resetFences(frame->present_done);
    ASSERT_MSG(reset == vk::Result::eSuccess, "ps4gpu: fence reset failed");

    auto& scheduler = *present_scheduler;
    const auto cmdbuf = scheduler.CommandBuffer();
    const vk::Image target = swapchain->Image();
    const vk::Extent2D extent = swapchain->GetExtent();
    const std::array pre{
        vk::ImageMemoryBarrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eNone,
            .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eTransferDstOptimal,
            .image = target,
            .subresourceRange = ColorRange,
        },
        vk::ImageMemoryBarrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
            .oldLayout = vk::ImageLayout::eGeneral,
            .newLayout = vk::ImageLayout::eTransferSrcOptimal,
            .image = frame->image,
            .subresourceRange = ColorRange,
        },
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = pre.size(),
                                               .pImageMemoryBarriers = pre.data()});
    cmdbuf.clearColorImage(target, vk::ImageLayout::eTransferDstOptimal,
                           vk::ClearColorValue{std::array<float, 4>{0.f, 0.f, 0.f, 1.f}},
                           ColorRange);
    const auto clear_done = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .oldLayout = vk::ImageLayout::eTransferDstOptimal,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = target,
        .subresourceRange = ColorRange,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1,
                                               .pImageMemoryBarriers = &clear_done});
    // The largest 16:9 rectangle of the image area (the whole drawable unless the host narrowed it).
    const vk::Rect2D area = ImageArea(extent);
    auto rect = FitImage(frame->width, frame->height, static_cast<s32>(area.extent.width),
                         static_cast<s32>(area.extent.height));
    rect.offset.x += area.offset.x;
    rect.offset.y += area.offset.y;
    const vk::ImageBlit blit{
        .srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .srcOffsets = std::array{vk::Offset3D{0, 0, 0},
                                 vk::Offset3D{static_cast<s32>(frame->width),
                                              static_cast<s32>(frame->height), 1}},
        .dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .dstOffsets = std::array{vk::Offset3D{rect.offset.x, rect.offset.y, 0},
                                 vk::Offset3D{rect.offset.x + static_cast<s32>(rect.extent.width),
                                              rect.offset.y + static_cast<s32>(rect.extent.height),
                                              1}},
    };
    const DisplayOptions display{
        .scaling = g_scaling_filter.load(std::memory_order_relaxed),
        .sharpness = g_scaling_sharpness.load(std::memory_order_relaxed),
        .post_aa = g_post_aa.load(std::memory_order_relaxed),
    };
    const bool dump_now = present_dump_every && ++present_count % present_dump_every == 0;
    if (dump_now && !display.IsDefault()) {
        // Development A/B: the default blit of this same frame first (dumped as ...-blit.bgra),
        // then the display passes overwrite the same rectangle.
        cmdbuf.blitImage(frame->image, vk::ImageLayout::eTransferSrcOptimal, target,
                         vk::ImageLayout::eTransferDstOptimal, blit, vk::Filter::eLinear);
        DumpPresented(cmdbuf, target, extent, 1);
    }
    BeginPresentTiming(cmdbuf, frame->id);
    if (display.IsDefault()) {
        cmdbuf.blitImage(frame->image, vk::ImageLayout::eTransferSrcOptimal, target,
                         vk::ImageLayout::eTransferDstOptimal, blit, vk::Filter::eLinear);
        present_mode = "blit";
    } else {
        // Decision 0007: FXAA and/or FSR 1 / area downscale into the same letterbox rectangle.
        present_mode = display_passes.Record(cmdbuf, frame->id, frame->image, frame->image_view,
                                             {frame->width, frame->height}, target,
                                             swapchain->ImageView(), rect, display);
    }
    EndPresentTiming(cmdbuf, frame->id);
    // Development: with PS4GPU_PRESENT_DUMP_MENU=1 the picture is taken with the settings menu on it.
    static const bool dump_menu = [] {
        const char* v = std::getenv("PS4GPU_PRESENT_DUMP_MENU");
        return v && !std::strcmp(v, "1");
    }();
    if (dump_now && !dump_menu) {
        DumpPresented(cmdbuf, target, extent, 0);
    }
    if (overlay) {
        overlay->OnPresent(PerfOverlay::Clock::now());
        if (g_perf_overlay_enabled.load(std::memory_order_relaxed)) {
            DrawOverlay(frame, cmdbuf, target, extent, rect);
        }
    }
    const vk::ImageLayout target_layout = DrawMenu(cmdbuf, target, extent);
    if (dump_now && dump_menu) {
        DumpPresented(cmdbuf, target, extent, 0, target_layout);
    }
    const bool menu_drawn = target_layout == vk::ImageLayout::eColorAttachmentOptimal;
    const std::array post{
        vk::ImageMemoryBarrier2{
            .srcStageMask = menu_drawn ? vk::PipelineStageFlagBits2::eColorAttachmentOutput
                                       : vk::PipelineStageFlagBits2::eTransfer,
            .srcAccessMask = menu_drawn ? vk::AccessFlagBits2::eColorAttachmentWrite
                                        : vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eNone,
            .oldLayout = target_layout,
            .newLayout = vk::ImageLayout::ePresentSrcKHR,
            .image = target,
            .subresourceRange = ColorRange,
        },
        vk::ImageMemoryBarrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
            .srcAccessMask = vk::AccessFlagBits2::eTransferRead,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead,
            .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
            .newLayout = vk::ImageLayout::eGeneral,
            .image = frame->image,
            .subresourceRange = ColorRange,
        },
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = post.size(),
                                               .pImageMemoryBarriers = post.data()});

    SubmitInfo info{};
    info.AddWait(swapchain->GetImageAcquiredSemaphore());
    info.AddWait(frame->ready_semaphore, frame->ready_tick);
    info.AddSignal(swapchain->GetPresentReadySemaphore());
    info.AddSignal(frame->present_done);
    scheduler.Flush(info);
    {
        std::scoped_lock submit_lock{Scheduler::submit_mutex};
        if (!swapchain->Present()) {
            const auto latest = window->GetSize();
            swapchain->Recreate(latest.width, latest.height);
        }
    }
    if (present_dump) {
        WritePresentedDump();
    }
    ReleaseFrame(frame);
}

void Presenter::CreatePresentTiming() {
    const char* timing = std::getenv("PS4GPU_PRESENT_TIMING");
    if (timing && !std::strcmp(timing, "1")) {
        timing_pool = Check<"create present timing query pool">(
            instance.GetDevice().createQueryPoolUnique(vk::QueryPoolCreateInfo{
                .queryType = vk::QueryType::eTimestamp,
                .queryCount = NumFrames * 2,
            }));
        timing_written.assign(NumFrames, false);
        std::fprintf(stderr, "[ps4gpu] present timing on (timestamp period %.3f ns)\n",
                     instance.GetPhysicalDevice().getProperties().limits.timestampPeriod);
    }
    const char* dir = std::getenv("PS4GPU_PRESENT_DUMP_DIR");
    if (dir && *dir) {
        const char* every = std::getenv("PS4GPU_PRESENT_DUMP_EVERY");
        present_dump_every = every && std::atoi(every) > 0 ? static_cast<u32>(std::atoi(every)) : 600;
    }
}

void Presenter::BeginPresentTiming(vk::CommandBuffer cmdbuf, u32 slot) {
    if (!timing_pool) {
        return;
    }
    // The slot's previous present finished (its present_done fence was waited on), so its two
    // timestamps are available.
    if (timing_written[slot]) {
        std::array<u64, 2> ticks{};
        const vk::Result result = instance.GetDevice().getQueryPoolResults(
            *timing_pool, slot * 2, 2, sizeof(ticks), ticks.data(), sizeof(u64),
            vk::QueryResultFlagBits::e64);
        if (result == vk::Result::eSuccess && ticks[1] >= ticks[0]) {
            const double ms =
                double(ticks[1] - ticks[0]) *
                instance.GetPhysicalDevice().getProperties().limits.timestampPeriod / 1e6;
            timing_sum_ms += ms;
            timing_max_ms = std::max(timing_max_ms, ms);
            if (++timing_count == 300) {
                u32 created = 0, raised = 0;
                VideoCore::GetAnisotropyStats(&created, &raised);
                std::fprintf(stderr,
                             "[ps4gpu] present scaling GPU time over 300 frames (%s): mean %.3f ms, "
                             "max %.3f ms; samplers created %u, anisotropy raised %u\n",
                             timing_mode, timing_sum_ms / timing_count, timing_max_ms, created,
                             raised);
                timing_sum_ms = timing_max_ms = 0.0;
                timing_count = 0;
            }
        }
    }
    cmdbuf.resetQueryPool(*timing_pool, slot * 2, 2);
    cmdbuf.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, *timing_pool, slot * 2);
}

void Presenter::EndPresentTiming(vk::CommandBuffer cmdbuf, u32 slot) {
    if (!timing_pool) {
        return;
    }
    cmdbuf.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, *timing_pool, slot * 2 + 1);
    timing_written[slot] = true;
    timing_mode = present_mode;
}

void Presenter::DumpPresented(vk::CommandBuffer cmdbuf, vk::Image target, vk::Extent2D extent,
                              u32 index, vk::ImageLayout layout) {
    if (dump_extent != extent) {
        if (dump_buffer) {
            vmaDestroyBuffer(instance.GetAllocator(), dump_buffer, dump_allocation);
        }
        const VkBufferCreateInfo buffer_ci = static_cast<VkBufferCreateInfo>(vk::BufferCreateInfo{
            .size = u64(extent.width) * extent.height * 4 * 2, // [0] shown, [1] reference blit
            .usage = vk::BufferUsageFlagBits::eTransferDst,
        });
        const VmaAllocationCreateInfo alloc_ci{
            .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
            .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
        };
        VmaAllocationInfo info{};
        ASSERT(vmaCreateBuffer(instance.GetAllocator(), &buffer_ci, &alloc_ci, &dump_buffer,
                               &dump_allocation, &info) == VK_SUCCESS);
        dump_mapped = info.pMappedData;
        dump_extent = extent;
    }
    const auto to_src = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
        .oldLayout = layout,
        .newLayout = vk::ImageLayout::eTransferSrcOptimal,
        .image = target,
        .subresourceRange = ColorRange,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1,
                                               .pImageMemoryBarriers = &to_src});
    cmdbuf.copyImageToBuffer(target, vk::ImageLayout::eTransferSrcOptimal, vk::Buffer{dump_buffer},
                             vk::BufferImageCopy{
                                 .bufferOffset = u64(extent.width) * extent.height * 4 * index,
                                 .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                 .imageExtent = {extent.width, extent.height, 1},
                             });
    const auto to_dst = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eTransferRead,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
        .newLayout = layout,
        .image = target,
        .subresourceRange = ColorRange,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1,
                                               .pImageMemoryBarriers = &to_dst});
    present_dump = true;
    dump_reference |= index == 1;
}

void Presenter::WritePresentedDump() {
    present_dump = false;
    present_scheduler->Finish();
    vmaInvalidateAllocation(instance.GetAllocator(), dump_allocation, 0, VK_WHOLE_SIZE);
    const char* dir = std::getenv("PS4GPU_PRESENT_DUMP_DIR");
    const bool rgba = frame_format == vk::Format::eR8G8B8A8Unorm ||
                      frame_format == vk::Format::eR8G8B8A8Srgb;
    const u64 pixels = u64(dump_extent.width) * dump_extent.height;
    std::vector<u8> bgra(pixels * 4);
    for (u32 index = 0; index < (dump_reference ? 2u : 1u); ++index) {
        char path[1024];
        std::snprintf(path, sizeof path, "%s/present-%06llu-%ux%u%s.bgra", dir,
                      static_cast<unsigned long long>(present_count), dump_extent.width,
                      dump_extent.height, index ? "-blit" : "");
        const u8* src = static_cast<const u8*>(dump_mapped) + pixels * 4 * index;
        for (u64 i = 0; i < pixels; ++i) {
            bgra[i * 4 + 0] = src[i * 4 + (rgba ? 2 : 0)];
            bgra[i * 4 + 1] = src[i * 4 + 1];
            bgra[i * 4 + 2] = src[i * 4 + (rgba ? 0 : 2)];
            bgra[i * 4 + 3] = 255;
        }
        if (FILE* f = std::fopen(path, "wb")) {
            std::fwrite(bgra.data(), 1, bgra.size(), f);
            std::fclose(f);
            std::fprintf(stderr, "[ps4gpu] drawable dump %s (%s)\n", path,
                         index ? "reference blit" : present_mode);
        } else {
            std::fprintf(stderr, "[ps4gpu] drawable dump: cannot write %s\n", path);
        }
    }
    dump_reference = false;
}

} // namespace Ps4Gpu

extern "C" int ps4gpu_set_scaling(int filter, int sharpness) {
    if ((filter != Ps4Gpu::ScalingLinear && filter != Ps4Gpu::ScalingFsr) || sharpness < 0 ||
        sharpness > 10) {
        return -1;
    }
    const int old_filter = Ps4Gpu::g_scaling_filter.exchange(filter);
    const int old_sharpness = Ps4Gpu::g_scaling_sharpness.exchange(sharpness);
    if (old_filter != filter || old_sharpness != sharpness) {
        std::fprintf(stderr, "[ps4gpu] scaling filter %s, sharpness %d\n",
                     filter == Ps4Gpu::ScalingFsr ? "FSR 1" : "linear", sharpness);
    }
    return 0;
}

extern "C" int ps4gpu_set_post_aa(int mode) {
    if (mode != Ps4Gpu::PostAaOff && mode != Ps4Gpu::PostAaFxaa) {
        return -1;
    }
    if (Ps4Gpu::g_post_aa.exchange(mode) != mode) {
        std::fprintf(stderr, "[ps4gpu] post-process anti-aliasing %s\n",
                     mode == Ps4Gpu::PostAaFxaa ? "FXAA" : "off");
    }
    return 0;
}

extern "C" int ps4gpu_set_anisotropy(int level) {
    if (level != 0 && level != 2 && level != 4 && level != 8 && level != 16) {
        return -1;
    }
    if (VideoCore::GetAnisotropyOverride() != static_cast<u32>(level)) {
        VideoCore::SetAnisotropyOverride(static_cast<u32>(level));
        if (level) {
            std::fprintf(stderr, "[ps4gpu] anisotropic filtering x%d\n", level);
        } else {
            std::fprintf(stderr, "[ps4gpu] anisotropic filtering: the game's own settings\n");
        }
    }
    return 0;
}

extern "C" void ps4gpu_set_perf_overlay(int enabled) {
    const bool on = enabled != 0;
    if (Ps4Gpu::g_perf_overlay_enabled.exchange(on) != on) {
        std::fprintf(stderr, "[ps4gpu] performance overlay %s\n", on ? "on" : "off");
    }
}

extern "C" int ps4gpu_set_image_area(float x, float y, float w, float h) {
    if (!(x >= 0.f) || !(y >= 0.f) || !(w > 0.f) || !(h > 0.f) || x + w > 1.0001f || y + h > 1.0001f) {
        Ps4Gpu::g_image_area.store(0);
        return -1;
    }
    const auto q = [](float v) { return static_cast<u64>(std::lround(v * 65535.f)); };
    const u64 qx = q(x), qy = q(y), qw = q(std::min(w, 1.f - x)), qh = q(std::min(h, 1.f - y));
    const bool whole = qx == 0 && qy == 0 && qw == 65535 && qh == 65535;
    const u64 packed = whole ? 0 : (qx | qy << 16 | qw << 32 | qh << 48);
    if (Ps4Gpu::g_image_area.exchange(packed) != packed) {
        std::fprintf(stderr, "[ps4gpu] image area x %.4f y %.4f w %.4f h %.4f of the drawable\n", x, y, w, h);
    }
    return 0;
}

extern "C" void ps4gpu_set_perf_overlay_layout(float pixels_per_point, float inset_top,
                                               float inset_left) {
    Ps4Gpu::g_overlay_pixels_per_point.store(pixels_per_point > 0.f ? pixels_per_point : 0.f);
    Ps4Gpu::g_overlay_inset_top_pt.store(std::max(0.f, inset_top));
    Ps4Gpu::g_overlay_inset_left_pt.store(std::max(0.f, inset_left));
}
