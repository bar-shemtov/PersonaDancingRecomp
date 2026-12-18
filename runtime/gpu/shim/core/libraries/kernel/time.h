// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: kernel clock queries used by PM4 timestamp writes.
#pragma once
#include "common/types.h"
namespace Libraries::Kernel {
u64 PS4_SYSV_ABI sceKernelGetTscFrequency();
u64 PS4_SYSV_ABI sceKernelReadTsc();
} // namespace Libraries::Kernel
