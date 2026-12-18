// SPDX-License-Identifier: GPL-2.0-or-later
#include "guest_memory.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>

namespace Ps4Gpu {

namespace {
GuestMemoryConfig g_cfg;
thread_local const void* t_packet = nullptr;
thread_local std::uint64_t t_shader = 0;

bool InWindow(std::uint64_t addr, std::uint64_t size) {
    if (!g_cfg.guest_base || size > g_cfg.guest_size) {
        return false;
    }
    return addr <= g_cfg.guest_size - size;
}
} // namespace

void InitGuestMemory(const GuestMemoryConfig& cfg) {
    g_cfg = cfg;
}

const GuestMemoryConfig& GuestMemory() {
    return g_cfg;
}

void GuestAccessFault(const char* what, std::uint64_t addr, std::uint64_t size) {
    std::fprintf(stderr,
                 "[ps4gpu] FATAL guest access rejected: %s addr=0x%" PRIx64 " size=0x%" PRIx64
                 " (window 0x%" PRIx64 " bytes)\n",
                 what ? what : "?", addr, size, g_cfg.guest_size);
    PrintFatalContext();
    std::abort();
}

bool GuestRangeReadable(std::uint64_t addr, std::uint64_t size) {
    if (!InWindow(addr, size)) {
        return false;
    }
    return !g_cfg.is_readable || g_cfg.is_readable(addr, size, g_cfg.user);
}

std::uint8_t* GuestHostPtr(std::uint64_t addr, std::uint64_t size, const char* what) {
    if (!GuestRangeReadable(addr, size)) {
        GuestAccessFault(what, addr, size);
    }
    return g_cfg.guest_base + addr;
}

std::uint8_t* GuestBackingPtr(std::uint64_t addr, std::uint64_t size, const char* what) {
    if (!InWindow(addr, size)) {
        GuestAccessFault(what, addr, size);
    }
    return (g_cfg.backing_base ? g_cfg.backing_base : g_cfg.guest_base) + addr;
}

bool TryGuestRead(std::uint64_t addr, void* out, std::uint64_t size) {
    if (!GuestRangeReadable(addr, size)) {
        return false;
    }
    std::memcpy(out, g_cfg.guest_base + addr, size);
    return true;
}

bool IsHostInGuestWindow(const void* host) {
    const auto p = reinterpret_cast<std::uintptr_t>(host);
    const auto b = reinterpret_cast<std::uintptr_t>(g_cfg.guest_base);
    return g_cfg.guest_base && p >= b && p - b < g_cfg.guest_size;
}

std::uint64_t HostToGuest(const void* host, const char* what) {
    if (!IsHostInGuestWindow(host)) {
        std::fprintf(stderr, "[ps4gpu] FATAL host pointer %p is not in the guest window: %s\n", host,
                     what ? what : "?");
        std::fflush(stderr);
        std::abort();
    }
    return reinterpret_cast<std::uintptr_t>(host) - reinterpret_cast<std::uintptr_t>(g_cfg.guest_base);
}

void SetCurrentPacket(const void* host_packet) {
    t_packet = host_packet;
}

void SetCurrentShader(std::uint64_t guest_addr) {
    t_shader = guest_addr;
}

void PrintFatalContext() {
    if (t_packet) {
        if (IsHostInGuestWindow(t_packet)) {
            std::fprintf(stderr, "[ps4gpu] while processing the PM4 packet at guest 0x%" PRIx64 "\n",
                         HostToGuest(t_packet, "fatal context"));
        } else {
            std::fprintf(stderr, "[ps4gpu] while processing a library-internal PM4 packet (%p)\n",
                         t_packet);
        }
    }
    if (t_shader) {
        std::fprintf(stderr, "[ps4gpu] while translating the shader program at guest 0x%" PRIx64 "\n",
                     t_shader);
    }
    std::fflush(stderr);
}

} // namespace Ps4Gpu
