// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: shadPS4's ImGui layer stack is not used. The swapchain calls these hooks; the project's
// settings menu (ps4gpu/menu.cpp) owns the ImGui context and is drawn by ps4gpu/presenter.cpp,
// which also follows surface format changes, so these hooks have nothing to do.
#pragma once
namespace ImGui::Core {
template <typename... Args>
inline void Initialize(Args&&...) {}
template <typename... Args>
inline void OnSurfaceFormatChange(Args&&...) {}
template <typename... Args>
inline void Shutdown(Args&&...) {}
} // namespace ImGui::Core
