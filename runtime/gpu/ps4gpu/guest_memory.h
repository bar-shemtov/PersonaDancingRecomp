// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: explicit guest-address -> host-pointer contract for the vendored shadPS4 GPU code.
//
// On arm64 macOS the guest PS4 address space cannot be identity mapped (the 4 GiB __PAGEZERO,
// the dyld shared region and a VM guard reservation cover the ranges P3D uses; see decision
// 0004). The runtime maps guest [0, guest_size) at host guest_base + guest. Every place where
// shadPS4 dereferences a guest address must go through this header. Translation fails closed:
// an address range outside the window aborts with the guest address instead of reading
// unrelated host memory.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace Ps4Gpu {

struct GuestMemoryConfig {
    std::uint8_t* guest_base = nullptr;   // host address of guest 0
    std::uint8_t* backing_base = nullptr; // write-through alias of the same window (may be null)
    std::uint64_t guest_size = 0;         // window size in bytes (0x80_0000_0000 in the runtime)
    // Optional stricter check (e.g. "is this range captured/mapped by the guest"). Returns true
    // when [addr, addr+size) may be read. Null means "the whole window is readable".
    bool (*is_readable)(std::uint64_t addr, std::uint64_t size, void* user) = nullptr;
    void* user = nullptr;
};

void InitGuestMemory(const GuestMemoryConfig& cfg);
const GuestMemoryConfig& GuestMemory();

// Fatal diagnostic for a rejected guest access (never returns).
[[noreturn]] void GuestAccessFault(const char* what, std::uint64_t addr, std::uint64_t size);

// True when [addr, addr+size) lies inside the window (overflow safe) and passes is_readable.
bool GuestRangeReadable(std::uint64_t addr, std::uint64_t size);

// Host pointer for a guest range. Aborts (fail closed) when the range is outside the window
// or rejected by is_readable. `what` names the access site for the diagnostic.
std::uint8_t* GuestHostPtr(std::uint64_t addr, std::uint64_t size, const char* what);

// Host pointer into the backing view (GPU-side writes that must not fault on pages the
// tracker protected). Falls back to the primary view when no backing view is configured.
std::uint8_t* GuestBackingPtr(std::uint64_t addr, std::uint64_t size, const char* what);

// Reads without aborting: returns false when the range is not readable.
bool TryGuestRead(std::uint64_t addr, void* out, std::uint64_t size);

// Host pointer -> guest address. Aborts when the pointer is not inside the window.
std::uint64_t HostToGuest(const void* host, const char* what);
bool IsHostInGuestWindow(const void* host);

// Fail-closed diagnostics: the PM4 packet (host pointer into the guest window, or into a
// library-internal sequence) and the shader program being processed on this thread. A failed
// ASSERT/UNREACHABLE prints them as guest addresses before aborting.
void SetCurrentPacket(const void* host_packet);
void SetCurrentShader(std::uint64_t guest_addr);
void PrintFatalContext();

template <typename T>
T* GuestPtr(std::uint64_t addr, const char* what, std::uint64_t count = 1) {
    return reinterpret_cast<T*>(GuestHostPtr(addr, sizeof(T) * count, what));
}

template <typename T>
T GuestRead(std::uint64_t addr, const char* what) {
    T value;
    std::memcpy(&value, GuestHostPtr(addr, sizeof(T), what), sizeof(T));
    return value;
}

// PM4/register address helpers: an integer T returns the guest address unchanged; a pointer T
// returns the translated host pointer in the backing view (GPU-side accesses must not fault on
// pages the CPU-write tracker protected). `bytes` defaults to sizeof(*T).
template <typename T>
T GuestAddrAs(std::uint64_t addr, std::uint64_t bytes = 0) {
    if constexpr (std::is_pointer_v<T>) {
        using P = std::remove_cv_t<std::remove_pointer_t<T>>;
        if (bytes == 0) {
            if constexpr (std::is_void_v<P>) {
                bytes = 1;
            } else {
                bytes = sizeof(P);
            }
        }
        return reinterpret_cast<T>(GuestBackingPtr(addr, bytes, "PM4 packet address"));
    } else {
        return static_cast<T>(addr);
    }
}

} // namespace Ps4Gpu
