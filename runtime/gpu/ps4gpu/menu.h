// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: in-game settings menu (project code; docs/features-roadmap.md phase 1). Dear ImGui
// (shadexternals/imgui 7e1b65d, MIT) rendered by shadPS4 c9018ee's imgui_impl_vulkan.cpp
// (GPL-2.0-or-later) into the swapchain image after the frame blit, on the present thread and in
// the presenter's command buffer. Nothing is built or recorded while the menu is closed.
//
// This header deliberately does not include imgui.h: the presenter's translation unit sees the
// shim's ImTextureID through vk_presenter.h, the menu's sees the real one.
#pragma once

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {
class Instance;
}

namespace Ps4Gpu {
// Presenter (presenter.cpp), any thread: the part of a drawable of this size that the game frame is
// fitted into (ps4gpu_set_image_area; the whole drawable by default).
vk::Rect2D ImageArea(vk::Extent2D extent);
} // namespace Ps4Gpu

namespace Ps4Gpu::Menu {

// Present thread. Builds this frame's menu; false when the menu is closed (nothing to record).
// format is the swapchain view format; frames_in_flight bounds buffer reuse.
bool BeginFrame(const Vulkan::Instance& instance, vk::Format format, u32 frames_in_flight,
                vk::Extent2D extent);
// After BeginFrame returned true: font-atlas uploads (outside rendering), then the draw (inside
// dynamic rendering of the swapchain image in ColorAttachmentOptimal).
void RecordUploads(vk::CommandBuffer cmdbuf);
void RecordDraw(vk::CommandBuffer cmdbuf);
// Present thread, at presenter destruction (device idle).
void Shutdown();

} // namespace Ps4Gpu::Menu
