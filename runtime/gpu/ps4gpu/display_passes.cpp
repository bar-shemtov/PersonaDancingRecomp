// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: optional display passes (see display_passes.h). The graphics pipeline setup follows
// shadPS4 c9018ee host_passes/pp_pass.cpp (full-screen triangle, push descriptors, dynamic
// rendering); FSR 1 is shadPS4's FsrPass unchanged.
#include "display_passes.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "common/assert.h"
#include "ps4gpu_fxaa_frag.h"
#include "ps4gpu_resample_frag.h"
#include "video_core/host_shaders/fs_tri_vert.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

namespace Ps4Gpu {

using namespace Vulkan;

namespace {

constexpr vk::ImageSubresourceRange ColorRange{
    .aspectMask = vk::ImageAspectFlagBits::eColor,
    .baseMipLevel = 0,
    .levelCount = 1,
    .baseArrayLayer = 0,
    .layerCount = 1,
};

struct FxaaPush {
    float texel[2];
};

struct ResamplePush {
    float src_size[2];
    float scale[2];
    s32 mode;
    s32 taps;
};

constexpr s32 MaxDownscaleTaps = 8;

vk::Format SrgbFormat(vk::Format format) {
    switch (format) {
    case vk::Format::eB8G8R8A8Unorm:
        return vk::Format::eB8G8R8A8Srgb;
    case vk::Format::eR8G8B8A8Unorm:
        return vk::Format::eR8G8B8A8Srgb;
    default:
        return vk::Format::eUndefined;
    }
}

vk::ImageMemoryBarrier2 Transition(vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                                   vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                                   vk::PipelineStageFlags2 dst_stage,
                                   vk::AccessFlags2 dst_access) {
    return vk::ImageMemoryBarrier2{
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
        .oldLayout = from,
        .newLayout = to,
        .image = image,
        .subresourceRange = ColorRange,
    };
}

void Barrier(vk::CommandBuffer cmdbuf, const vk::ImageMemoryBarrier2& barrier) {
    cmdbuf.pipelineBarrier2(
        vk::DependencyInfo{.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier});
}

} // namespace

void DisplayPasses::Create(vk::Device device_, VmaAllocator allocator_, vk::Format color_format_,
                           u32 slot_count) {
    device = device_;
    allocator = allocator_;
    color_format = color_format_;
    srgb_format = SrgbFormat(color_format);
    const vk::DescriptorSetLayoutBinding binding{
        .binding = 0,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
    };
    set_layout = Check<"create display pass descriptor set layout">(
        device.createDescriptorSetLayoutUnique({
            .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
            .bindingCount = 1,
            .pBindings = &binding,
        }));
    linear_sampler = Check<"create display pass sampler">(device.createSamplerUnique({
        .magFilter = vk::Filter::eLinear,
        .minFilter = vk::Filter::eLinear,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
    }));
    const vk::ShaderModule fxaa_module = CompileSPV(PS4GPU_FXAA_FRAG, device);
    ASSERT(fxaa_module);
    CreatePipeline(fxaa_module, sizeof(FxaaPush), fxaa_layout, fxaa_pipeline);
    device.destroyShaderModule(fxaa_module);
    const vk::ShaderModule resample_module = CompileSPV(PS4GPU_RESAMPLE_FRAG, device);
    ASSERT(resample_module);
    CreatePipeline(resample_module, sizeof(ResamplePush), resample_layout, resample_pipeline);
    device.destroyShaderModule(resample_module);
    fsr.Create(device, allocator, slot_count);
    slots.resize(slot_count);
    for (auto& slot : slots) {
        slot.aa_image = VideoCore::UniqueImage(device, allocator);
    }
}

void DisplayPasses::CreatePipeline(vk::ShaderModule fragment, u32 push_size,
                                   vk::UniquePipelineLayout& layout,
                                   vk::UniquePipeline& pipeline) {
    const vk::ShaderModule vertex = CompileSPV(FS_TRI_VERT, device);
    ASSERT(vertex);
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eVertex, .module = vertex, .pName = "main"},
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eFragment, .module = fragment, .pName = "main"},
    };
    const vk::PushConstantRange push{
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
        .offset = 0,
        .size = push_size,
    };
    layout = Check<"create display pass pipeline layout">(device.createPipelineLayoutUnique({
        .setLayoutCount = 1,
        .pSetLayouts = &*set_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push,
    }));
    const vk::PipelineRenderingCreateInfo rendering{
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &color_format,
    };
    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo input_assembly{
        .topology = vk::PrimitiveTopology::eTriangleList,
    };
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo raster{
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode = vk::CullModeFlagBits::eNone,
        .frontFace = vk::FrontFace::eClockwise,
        .lineWidth = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{
        .rasterizationSamples = vk::SampleCountFlagBits::e1,
    };
    const vk::PipelineColorBlendAttachmentState attachment{
        .blendEnable = false,
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
    const vk::PipelineColorBlendStateCreateInfo blend{
        .attachmentCount = 1,
        .pAttachments = &attachment,
    };
    const std::array dynamic_states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{
        .dynamicStateCount = dynamic_states.size(),
        .pDynamicStates = dynamic_states.data(),
    };
    pipeline = Check<"create display pass pipeline">(device.createGraphicsPipelineUnique(
        {}, vk::GraphicsPipelineCreateInfo{
                .pNext = &rendering,
                .stageCount = stages.size(),
                .pStages = stages.data(),
                .pVertexInputState = &vertex_input,
                .pInputAssemblyState = &input_assembly,
                .pViewportState = &viewport,
                .pRasterizationState = &raster,
                .pMultisampleState = &multisample,
                .pColorBlendState = &blend,
                .pDynamicState = &dynamic,
                .layout = *layout,
            }));
    device.destroyShaderModule(vertex);
}

void DisplayPasses::EnsureAaImage(Slot& slot, vk::Extent2D size) {
    if (slot.aa_image && slot.aa_size == size) {
        return;
    }
    // The slot's previous present finished (its frame's present_done fence was waited on).
    slot.aa_srgb_view.reset();
    slot.aa_view.reset();
    slot.aa_image.Destroy();
    slot.aa_image.Create(vk::ImageCreateInfo{
        .flags = vk::ImageCreateFlagBits::eMutableFormat,
        .imageType = vk::ImageType::e2D,
        .format = color_format,
        .extent = {size.width, size.height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = vk::SampleCountFlagBits::e1,
        .usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
    });
    slot.aa_view = Check<"create fxaa image view">(device.createImageViewUnique({
        .image = slot.aa_image,
        .viewType = vk::ImageViewType::e2D,
        .format = color_format,
        .subresourceRange = ColorRange,
    }));
    if (srgb_format != vk::Format::eUndefined) {
        slot.aa_srgb_view = Check<"create fxaa srgb view">(device.createImageViewUnique({
            .image = slot.aa_image,
            .viewType = vk::ImageViewType::e2D,
            .format = srgb_format,
            .subresourceRange = ColorRange,
        }));
    }
    slot.aa_size = size;
}

vk::ImageView DisplayPasses::SrgbView(vk::Image image, vk::Extent2D size) {
    if (srgb_format == vk::Format::eUndefined) {
        return {};
    }
    std::scoped_lock lock{srgb_mutex};
    for (const auto& entry : srgb_views) {
        if (entry.image == image && entry.size == size) {
            return *entry.view;
        }
    }
    srgb_views.push_back(SrgbViewEntry{
        .image = image,
        .size = size,
        .view = Check<"create frame srgb view">(device.createImageViewUnique({
            .image = image,
            .viewType = vk::ImageViewType::e2D,
            .format = srgb_format,
            .subresourceRange = ColorRange,
        })),
    });
    return *srgb_views.back().view;
}

void DisplayPasses::ForgetImage(vk::Image image) {
    std::scoped_lock lock{srgb_mutex};
    std::erase_if(srgb_views, [image](const SrgbViewEntry& entry) { return entry.image == image; });
}

void DisplayPasses::Draw(vk::CommandBuffer cmdbuf, vk::Pipeline pipeline,
                         vk::PipelineLayout layout, vk::ImageView input, vk::ImageView output,
                         vk::Rect2D area, const void* push, u32 push_size, bool clear) {
    const vk::RenderingAttachmentInfo attachment{
        .imageView = output,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = clear ? vk::AttachmentLoadOp::eDontCare : vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    const vk::DescriptorImageInfo image_info{
        .sampler = *linear_sampler,
        .imageView = input,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const vk::WriteDescriptorSet write{
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .pImageInfo = &image_info,
    };
    cmdbuf.beginRendering(vk::RenderingInfo{
        .renderArea = area,
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &attachment,
    });
    cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
    cmdbuf.setViewport(0, vk::Viewport{
                              .x = static_cast<float>(area.offset.x),
                              .y = static_cast<float>(area.offset.y),
                              .width = static_cast<float>(area.extent.width),
                              .height = static_cast<float>(area.extent.height),
                              .minDepth = 0.0f,
                              .maxDepth = 1.0f,
                          });
    cmdbuf.setScissor(0, area);
    cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eGraphics, layout, 0, write);
    cmdbuf.pushConstants(layout, vk::ShaderStageFlagBits::eFragment, 0, push_size, push);
    cmdbuf.draw(3, 1, 0, 0);
    cmdbuf.endRendering();
}

const char* DisplayPasses::Record(vk::CommandBuffer cmdbuf, u32 slot_index, vk::Image src,
                                  vk::ImageView src_view, vk::Extent2D src_size, vk::Image target,
                                  vk::ImageView target_view, vk::Rect2D rect,
                                  const DisplayOptions& options) {
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    using Layout = vk::ImageLayout;
    Slot& slot = slots[slot_index % slots.size()];

    // The frame image: transfer source (presenter) -> sampled.
    Barrier(cmdbuf, Transition(src, Layout::eTransferSrcOptimal, Layout::eShaderReadOnlyOptimal,
                               Stage::eAllCommands, Access::eMemoryWrite,
                               Stage::eFragmentShader | Stage::eComputeShader,
                               Access::eShaderSampledRead));
    vk::ImageView input = src_view;
    vk::Image input_image = src;

    if (options.post_aa == PostAaFxaa) {
        EnsureAaImage(slot, src_size);
        Barrier(cmdbuf, Transition(slot.aa_image, Layout::eUndefined,
                                   Layout::eColorAttachmentOptimal, Stage::eAllCommands,
                                   Access::eNone, Stage::eColorAttachmentOutput,
                                   Access::eColorAttachmentWrite));
        const FxaaPush push{{1.0f / src_size.width, 1.0f / src_size.height}};
        Draw(cmdbuf, *fxaa_pipeline, *fxaa_layout, input, *slot.aa_view, {{0, 0}, src_size},
             &push, sizeof(push), true);
        Barrier(cmdbuf, Transition(slot.aa_image, Layout::eColorAttachmentOptimal,
                                   Layout::eShaderReadOnlyOptimal, Stage::eColorAttachmentOutput,
                                   Access::eColorAttachmentWrite,
                                   Stage::eFragmentShader | Stage::eComputeShader,
                                   Access::eShaderSampledRead));
        input = *slot.aa_view;
        input_image = slot.aa_image;
    }

    const bool upscale = rect.extent.width > src_size.width || rect.extent.height > src_size.height;
    const bool downscale =
        rect.extent.width < src_size.width && rect.extent.height < src_size.height;
    const char* mode = "linear";
    ResamplePush push{
        .src_size = {static_cast<float>(src_size.width), static_cast<float>(src_size.height)},
        .scale = {static_cast<float>(src_size.width) / rect.extent.width,
                  static_cast<float>(src_size.height) / rect.extent.height},
        .mode = 0,
        .taps = 1,
    };
    if (options.scaling == ScalingFsr && upscale) {
        // EASU to the rectangle size, then RCAS; the result is drawn 1:1 (bilinear at texel
        // centres, i.e. a copy) into the rectangle.
        const Vulkan::HostPasses::FsrPass::Settings fsr_settings{
            .enable = true,
            .use_rcas = options.sharpness > 0,
            .rcas_attenuation = static_cast<float>(10 - std::clamp(options.sharpness, 0, 10)) * 0.2f,
        };
        input = fsr.Render(cmdbuf, input, src_size, rect.extent, fsr_settings, false);
        push.src_size[0] = static_cast<float>(rect.extent.width);
        push.src_size[1] = static_cast<float>(rect.extent.height);
        push.scale[0] = push.scale[1] = 1.0f;
        mode = "fsr1";
    } else if (options.scaling == ScalingFsr && downscale) {
        const vk::ImageView linear_view = input_image == src ? SrgbView(src, src_size)
                                                             : *slot.aa_srgb_view;
        if (linear_view) {
            input = linear_view;
            push.mode = 1;
            push.taps = std::clamp(
                static_cast<s32>(std::ceil(std::max(push.scale[0], push.scale[1]) - 0.01f)), 2,
                MaxDownscaleTaps);
            mode = "area-downscale";
        }
    }

    Barrier(cmdbuf, Transition(target, Layout::eTransferDstOptimal, Layout::eColorAttachmentOptimal,
                               Stage::eTransfer, Access::eTransferWrite,
                               Stage::eColorAttachmentOutput,
                               Access::eColorAttachmentRead | Access::eColorAttachmentWrite));
    Draw(cmdbuf, *resample_pipeline, *resample_layout, input, target_view, rect, &push,
         sizeof(push), false);
    Barrier(cmdbuf, Transition(target, Layout::eColorAttachmentOptimal, Layout::eTransferDstOptimal,
                               Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite,
                               Stage::eTransfer, Access::eTransferWrite));
    // Back to the presenter's layout for its post barrier.
    Barrier(cmdbuf, Transition(src, Layout::eShaderReadOnlyOptimal, Layout::eTransferSrcOptimal,
                               Stage::eFragmentShader | Stage::eComputeShader,
                               Access::eShaderSampledRead, Stage::eTransfer,
                               Access::eTransferRead));
    return mode;
}

} // namespace Ps4Gpu
