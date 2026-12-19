// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: kernel queries the GPU code makes. P3D runs in base (non-Neo) mode on this path.
#include "core/libraries/kernel/process.h"

namespace Libraries::Kernel {
s32 PS4_SYSV_ABI sceKernelIsNeoMode() {
    return 0;
}
} // namespace Libraries::Kernel

// ps4gpu: clocks for PM4 timestamps (EOP/RELEASE_MEM data_sel = GPU clock). The host runtime
// should route these to its own sceKernelReadTsc implementation; the spike uses mach time.
#if defined(__linux__)
#include <chrono>
#else
#include <mach/mach_time.h>
#endif
#include "core/libraries/gnmdriver/gnmdriver.h"
#include "core/libraries/kernel/time.h"

namespace Libraries::Kernel {
u64 PS4_SYSV_ABI sceKernelGetTscFrequency() {
#if defined(__linux__)
    return 1000000000ull;
#else
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    return 1000000000ull * tb.denom / tb.numer;
#endif
}
u64 PS4_SYSV_ABI sceKernelReadTsc() {
#if defined(__linux__)
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
#else
    return mach_absolute_time();
#endif
}
} // namespace Libraries::Kernel

namespace Libraries::GnmDriver {
u64 PS4_SYSV_ABI sceGnmGetGpuCoreClockFrequency() {
    return 800000000ull; // Liverpool GPU core clock (800 MHz)
}
} // namespace Libraries::GnmDriver
