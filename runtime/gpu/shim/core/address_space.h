// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: the guest address space is owned by the host runtime (one window at guest_base). The
// GPU code only needs page protection for its CPU-write tracking; Protect() changes the host
// protection of the guest pages (16 KiB host pages, see page_manager.h).
#pragma once

#include <boost/icl/interval_set.hpp>
#include "common/enum.h"
#include "common/types.h"

namespace Core {

enum class MemoryPermission : u32 {
    None = 0,
    Read = 1 << 0,
    Write = 1 << 1,
    ReadWrite = Read | Write,
    Execute = 1 << 2,
    ReadWriteExecute = Read | Write | Execute,
};
DECLARE_ENUM_FLAG_OPERATORS(MemoryPermission)

class AddressSpace {
public:
    // Fails closed (aborts) on a range outside the guest window or an mprotect failure.
    void Protect(VAddr virtual_addr, u64 size, MemoryPermission perms);
    boost::icl::interval_set<VAddr> GetUsableRegions() {
        return {};
    }
};

} // namespace Core
