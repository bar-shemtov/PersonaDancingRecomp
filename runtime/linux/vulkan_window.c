// SPDX-License-Identifier: GPL-2.0-only
#include "vulkan_window.h"
#include <SDL3/SDL_vulkan.h>

bool linux_window_open(LinuxVulkanWindow *window, const char *title, int width, int height) {
    if (window->window) return SDL_SetError("Vulkan window already open");
    window->window = SDL_CreateWindow(title, width, height,
                                      SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window->window) return false;
    window->extensions = SDL_Vulkan_GetInstanceExtensions(&window->extension_count);
    if (!window->extensions) {
        linux_window_close(window);
        return false;
    }
    return true;
}

bool linux_window_attach(LinuxVulkanWindow *window, VkInstance instance) {
    if (!window->window || window->surface || !instance)
        return SDL_SetError("Vulkan surface needs an open, unattached window and a valid instance");
    VkSurfaceKHR surface;
    if (!SDL_Vulkan_CreateSurface(window->window, instance, NULL, &surface)) return false;
    window->instance = instance;
    window->surface = surface;
    return true;
}

void linux_window_close(LinuxVulkanWindow *window) {
    if (window->surface) SDL_Vulkan_DestroySurface(window->instance, window->surface, NULL);
    if (window->window) SDL_DestroyWindow(window->window);
    *window = (LinuxVulkanWindow){0};
}
