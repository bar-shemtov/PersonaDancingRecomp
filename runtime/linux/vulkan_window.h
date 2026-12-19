// SPDX-License-Identifier: GPL-2.0-only
#ifndef PDR_LINUX_VULKAN_WINDOW_H
#define PDR_LINUX_VULKAN_WINDOW_H

#include <vulkan/vulkan.h>
#include <SDL3/SDL_video.h>

#ifdef __cplusplus
extern "C" {
#endif

// Main thread only. The caller owns SDL video and the Vulkan instance.
// Open before instance creation, attach once, then close after the swapchain
// is gone and before destroying the instance. Start with a zeroed window.
typedef struct {
    SDL_Window *window;
    const char *const *extensions;
    uint32_t extension_count;
    VkInstance instance;
    VkSurfaceKHR surface;
} LinuxVulkanWindow;

bool linux_window_open(LinuxVulkanWindow *window, const char *title, int width, int height);
bool linux_window_attach(LinuxVulkanWindow *window, VkInstance instance);
void linux_window_close(LinuxVulkanWindow *window);

#ifdef __cplusplus
}
#endif
#endif
