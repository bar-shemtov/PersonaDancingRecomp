// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: replaces shadPS4's core/emulator_settings.h (JSON-backed emulator settings) with the
// fixed subset the GPU code reads. Values are set by the host through Ps4GpuSettings before
// the GPU is initialized; defaults follow shadPS4's defaults except where noted.
#pragma once

#include <string>
#include "common/types.h"

enum GpuReadbacksMode : int {
    Disabled,
    Relaxed,
    Precise,
};

struct Ps4GpuSettings {
    u32 internal_screen_width = 1920;
    u32 internal_screen_height = 1080;
    u32 readbacks_mode = GpuReadbacksMode::Disabled;
    bool readback_linear_images = false;
    bool copy_gpu_buffers = false;
    bool direct_memory_access = false;
    bool dump_shaders = false;
    bool inline_fetch_shader = false;
    bool null_gpu = false;
    bool patch_shaders = false;
    bool pipeline_cache_enabled = false;
    bool pipeline_cache_archived = false;
    bool shader_collect = false;
    bool fsr_enabled = false;
    bool rcas_enabled = false;
    int rcas_attenuation = 250;
    bool hdr_allowed = false;
    u32 vblank_frequency = 60;
    std::string present_mode = "Fifo";
    s32 gpu_id = -1;
    bool vk_validation = false;
    bool vk_host_markers = false;
    bool vk_guest_markers = false;
    bool userfaultfd_tracking = false;
};

class EmulatorSettingsImpl {
public:
    static EmulatorSettingsImpl* GetInstance() {
        static EmulatorSettingsImpl instance;
        return &instance;
    }
    Ps4GpuSettings s;

    u32 GetInternalScreenWidth() const { return s.internal_screen_width; }
    u32 GetInternalScreenHeight() const { return s.internal_screen_height; }
    u32 GetReadbacksMode() const { return s.readbacks_mode; }
    bool IsReadbackLinearImagesEnabled() const { return s.readback_linear_images; }
    bool IsCopyGpuBuffers() const { return s.copy_gpu_buffers; }
    bool IsDirectMemoryAccessEnabled() const { return s.direct_memory_access; }
    bool IsDumpShaders() const { return s.dump_shaders; }
    bool IsInlineFetchShader() const { return s.inline_fetch_shader; }
    bool IsNullGPU() const { return s.null_gpu; }
    bool IsPatchShaders() const { return s.patch_shaders; }
    bool IsPipelineCacheEnabled() const { return s.pipeline_cache_enabled; }
    bool IsPipelineCacheArchived() const { return s.pipeline_cache_archived; }
    bool IsShaderCollect() const { return s.shader_collect; }
    bool IsFsrEnabled() const { return s.fsr_enabled; }
    bool IsRcasEnabled() const { return s.rcas_enabled; }
    int GetRcasAttenuation() const { return s.rcas_attenuation; }
    bool IsHdrAllowed() const { return s.hdr_allowed; }
    u32 GetVblankFrequency() const { return s.vblank_frequency; }
    std::string GetPresentMode() const { return s.present_mode; }
    s32 GetGpuId() const { return s.gpu_id; }
    bool IsRenderdocEnabled() const { return false; }
    bool IsVkCrashDiagnosticEnabled() const { return false; }
    bool IsVkValidationEnabled() const { return s.vk_validation; }
    bool IsVkValidationCoreEnabled() const { return s.vk_validation; }
    bool IsVkValidationSyncEnabled() const { return false; }
    bool IsVkValidationGpuEnabled() const { return false; }
    bool IsVkHostMarkersEnabled() const { return s.vk_host_markers; }
    bool IsVkGuestMarkersEnabled() const { return s.vk_guest_markers; }
    bool IsUserfaultfdTracking() const { return s.userfaultfd_tracking; }
    // Logging settings (unused by the ps4gpu log backend).
    bool IsLogEnable() const { return true; }
    bool IsLogSync() const { return true; }
    bool IsLogAppend() const { return false; }
    bool IsLogSkipDuplicate() const { return false; }
    std::string GetLogFilter() const { return {}; }
    std::string GetLogFlushLevel() const { return {}; }
    std::string GetLogType() const { return "sync"; }
    u32 GetLogSizeLimit() const { return 0; }
    u32 GetLogMaxSkipDuration() const { return 0; }
};

#define EmulatorSettings (*EmulatorSettingsImpl::GetInstance())
