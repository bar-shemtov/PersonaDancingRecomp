// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: no ImGui. Declares only what vk_presenter.h's Frame and Presenter declarations name;
// ps4gpu/presenter.cpp replaces shadPS4's presenter and never uses these.
#pragma once
using ImTextureID = unsigned long long;
namespace ImGui {
class RefCountedTexture {};
} // namespace ImGui
