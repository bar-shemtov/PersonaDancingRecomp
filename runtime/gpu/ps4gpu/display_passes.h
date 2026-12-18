// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: optional display passes between the presented game frame and the drawable (decision
// 0007): post-process anti-aliasing (FXAA) at the game's render size, then scaling into the
// letterbox rectangle with AMD FidelityFX Super Resolution 1 (shadPS4's FsrPass: EASU upscale and
// RCAS sharpening) when the frame is smaller than the rectangle, or an area-filter downscale in
// linear light when it is larger. With every option at its default the presenter does not call
// this code at all and keeps its linear blit, so the default output is unchanged.
#pragma once

#include <mutex>
#include <vector>

#include "video_core/renderer_vulkan/host_passes/fsr_pass.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/image.h"

namespace Ps4Gpu {

// ps4gpu_set_scaling / ps4gpu_set_post_aa values (ps4gpu.h).
enum ScalingFilter : int { ScalingLinear = 0, ScalingFsr = 1 };
enum PostAa : int { PostAaOff = 0, PostAaFxaa = 1 };

struct DisplayOptions {
    int scaling{ScalingLinear};
    int sharpness{8}; // 0..10: FSR 1 RCAS strength (attenuation (10 - sharpness) * 0.2 stops)
    int post_aa{PostAaOff};
    bool IsDefault() const { return scaling == ScalingLinear && post_aa == PostAaOff; }
};

class DisplayPasses {
public:
    // color_format: the swapchain format (the presenter's frame format, UNORM with sRGB-encoded
    // values). slots: frame slots; a slot's resources are reused only after its present finished.
    void Create(vk::Device device, VmaAllocator allocator, vk::Format color_format, u32 slots);

    // Records the passes on the present command buffer. src is in eTransferSrcOptimal on entry and
    // is returned to it; target (the swapchain image) is in eTransferDstOptimal on entry and on
    // return, with the letterbox rectangle written. Returns the effective scaling mode name.
    const char* Record(vk::CommandBuffer cmdbuf, u32 slot, vk::Image src, vk::ImageView src_view,
                       vk::Extent2D src_size, vk::Image target, vk::ImageView target_view,
                       vk::Rect2D rect, const DisplayOptions& options);

    // Any thread: src (a presenter frame image, created with eMutableFormat) is about to be destroyed;
    // drops the sRGB view the downscale made for it.
    void ForgetImage(vk::Image image);

private:
    struct Slot {
        VideoCore::UniqueImage aa_image;
        vk::UniqueImageView aa_view;
        vk::UniqueImageView aa_srgb_view;
        vk::Extent2D aa_size{};
    };
    struct SrgbViewEntry {
        vk::Image image;
        vk::Extent2D size;
        vk::UniqueImageView view;
    };
    void CreatePipeline(vk::ShaderModule fragment, u32 push_size, vk::UniquePipelineLayout& layout,
                        vk::UniquePipeline& pipeline);
    void EnsureAaImage(Slot& slot, vk::Extent2D size);
    // sRGB view of a mutable-format UNORM image (linear-light filtering); null if the format has none.
    vk::ImageView SrgbView(vk::Image image, vk::Extent2D size);
    void Draw(vk::CommandBuffer cmdbuf, vk::Pipeline pipeline, vk::PipelineLayout layout,
              vk::ImageView input, vk::ImageView output, vk::Rect2D area, const void* push,
              u32 push_size, bool clear);

    vk::Device device{};
    VmaAllocator allocator{};
    vk::Format color_format{};
    vk::UniqueDescriptorSetLayout set_layout;
    vk::UniqueSampler linear_sampler;
    vk::UniquePipelineLayout fxaa_layout;
    vk::UniquePipeline fxaa_pipeline;
    vk::UniquePipelineLayout resample_layout;
    vk::UniquePipeline resample_pipeline;
    Vulkan::HostPasses::FsrPass fsr;
    std::vector<Slot> slots;
    vk::Format srgb_format{}; // sRGB variant of color_format (eUndefined: none)
    std::mutex srgb_mutex;    // srgb_views: the present thread uses them, the frame owner drops them
    std::vector<SrgbViewEntry> srgb_views;
};

} // namespace Ps4Gpu
