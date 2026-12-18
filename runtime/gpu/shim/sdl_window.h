// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: window description for the Vulkan WSI. The host owns the Cocoa view; it passes the
// CAMetalLayer here (WindowSystemType::Metal) or runs headless.
#pragma once
#include <atomic>

#include "common/types.h"

namespace Frontend {

enum class WindowSystemType : u8 {
    Headless,
    Windows,
    X11,
    Wayland,
    Metal,
};

struct WindowSystemInfo {
    void* display_connection = nullptr;
    void* render_surface = nullptr; // CAMetalLayer* for Metal
    float render_surface_scale = 1.0f;
    WindowSystemType type = WindowSystemType::Headless;
};

class WindowSDL {
public:
    WindowSDL(s32 width_, s32 height_, WindowSystemInfo info) : width{width_}, height{height_}, window_info{info} {}
    s32 GetWidth() const { return width.load(std::memory_order_relaxed); }
    s32 GetHeight() const { return height.load(std::memory_order_relaxed); }
    // The drawable size in pixels, changed by the host when the game view is resized. The presenter
    // compares it with the swapchain at each present and recreates the swapchain when they differ.
    void SetSize(s32 width_, s32 height_) {
        width.store(width_, std::memory_order_relaxed);
        height.store(height_, std::memory_order_relaxed);
    }
    bool IsOpen() const { return true; }
    WindowSystemInfo GetWindowInfo() const { return window_info; }

private:
    std::atomic<s32> width;
    std::atomic<s32> height;
    WindowSystemInfo window_info;
};

} // namespace Frontend
