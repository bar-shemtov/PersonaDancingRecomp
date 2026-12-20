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
    struct Size { s32 width, height; };
    WindowSDL(s32 width_, s32 height_, WindowSystemInfo info) : size{Size{width_, height_}}, window_info{info} {}
    Size GetSize() const { return size.load(std::memory_order_relaxed); }
    s32 GetWidth() const { return GetSize().width; }
    s32 GetHeight() const { return GetSize().height; }
    // The drawable size in pixels, changed by the host when the game view is resized. The presenter
    // compares it with the swapchain at each present and recreates the swapchain when they differ.
    void SetSize(s32 width_, s32 height_) {
        size.store({width_, height_}, std::memory_order_relaxed);
    }
    bool IsOpen() const { return true; }
    WindowSystemInfo GetWindowInfo() const { return window_info; }

private:
    // A rotation must publish both dimensions together.
    std::atomic<Size> size;
    WindowSystemInfo window_info;
};

} // namespace Frontend
