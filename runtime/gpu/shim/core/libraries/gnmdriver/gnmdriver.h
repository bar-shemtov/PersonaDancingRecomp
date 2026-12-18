// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: GnmDriver queries used by PM4 helpers. The PM4 builders stay in the host runtime.
#pragma once
#include "common/types.h"
namespace Libraries::GnmDriver {
u64 PS4_SYSV_ABI sceGnmGetGpuCoreClockFrequency();
} // namespace Libraries::GnmDriver
