// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#include <sys/mman.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include "common/assert.h"
#include "core/memory.h"
#include "guest_memory.h"

namespace Core {

void AddressSpace::Protect(VAddr virtual_addr, u64 size, MemoryPermission perms) {
    constexpr u64 HostPage = 16384;
    // Development experiment only: PS4GPU_NO_CPU_TRACKING=1 leaves guest pages writable, so
    // CPU writes to GPU-cached memory are NOT seen by the GPU caches (stale data is expected).
    static const bool no_tracking = std::getenv("PS4GPU_NO_CPU_TRACKING") != nullptr;
    if (no_tracking) {
        return;
    }
    ASSERT_MSG(virtual_addr % HostPage == 0 && size % HostPage == 0,
               "ps4gpu: protect range {:#x}+{:#x} is not 16 KiB aligned", virtual_addr, size);
    (void)Ps4Gpu::GuestBackingPtr(virtual_addr, size, "page protect"); // window bounds check
    u8* host = Ps4Gpu::GuestMemory().guest_base + virtual_addr;   // primary (tracked) view
    int prot = PROT_NONE;
    if (True(perms & MemoryPermission::Read)) {
        prot |= PROT_READ;
    }
    if (True(perms & MemoryPermission::Write)) {
        prot |= PROT_WRITE;
    }
    const int r = mprotect(host, size, prot);
    ASSERT_MSG(r == 0, "ps4gpu: mprotect({:#x}, {:#x}, {}) failed: {}", virtual_addr, size, prot,
               std::strerror(errno));
}

u64 MemoryManager::ClampRangeSize(VAddr virtual_addr, u64 size) {
    const auto& g = Ps4Gpu::GuestMemory();
    if (virtual_addr >= g.guest_size) {
        Ps4Gpu::GuestAccessFault("ClampRangeSize", virtual_addr, size);
    }
    return std::min<u64>(size, g.guest_size - virtual_addr);
}

void MemoryManager::CopySparseMemory(VAddr virtual_addr, u8* dest, u64 size) {
    std::memcpy(dest, Ps4Gpu::GuestBackingPtr(virtual_addr, size, "CopySparseMemory"), size);
}

bool MemoryManager::TryWriteBacking(void* address, const void* data, u64 size) {
    const VAddr virtual_addr = reinterpret_cast<VAddr>(address);
    std::memcpy(Ps4Gpu::GuestBackingPtr(virtual_addr, size, "TryWriteBacking"), data, size);
    return true;
}

} // namespace Core
