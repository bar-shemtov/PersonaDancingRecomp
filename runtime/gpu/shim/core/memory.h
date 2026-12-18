// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: MemoryManager subset used by video_core, over the host runtime's guest window
// (Ps4Gpu::GuestMemory). Every guest address is translated; nothing is identity mapped.
#pragma once

#include "common/singleton.h"
#include "common/types.h"
#include "core/address_space.h"

namespace Vulkan {
class Rasterizer;
}

namespace Core {

class MemoryManager {
public:
    void SetRasterizer(Vulkan::Rasterizer* rasterizer_) {
        rasterizer = rasterizer_;
    }
    AddressSpace& GetAddressSpace() {
        return impl;
    }
    bool IsValidGpuMapping(VAddr virtual_addr, u64 size) {
        // The PS4's GPU can only handle 40 bit addresses.
        const VAddr max_gpu_address{0x10000000000};
        return virtual_addr + size < max_gpu_address;
    }
    // Clamps to the mapped extent reported by the host (or the window end).
    u64 ClampRangeSize(VAddr virtual_addr, u64 size);
    // Reads guest memory through the backing view (never faults on tracked pages).
    void CopySparseMemory(VAddr virtual_addr, u8* dest, u64 size);
    // GPU-side write to guest memory through the backing view; `address` is a guest VA.
    bool TryWriteBacking(void* address, const void* data, u64 size);

private:
    AddressSpace impl;
    Vulkan::Rasterizer* rasterizer{};
};

using Memory = Common::Singleton<MemoryManager>;

} // namespace Core
