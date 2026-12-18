// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: access-violation dispatch. The host runtime's SIGSEGV/SIGBUS handler calls
// ps4gpu_handle_fault(), which translates the host fault address to a guest address and
// dispatches here (handlers receive guest addresses).
#pragma once

#include <set>
#include "common/singleton.h"
#include "common/types.h"

namespace Core {

using AccessViolationHandler = bool (*)(void* context, void* fault_address);
using IllegalInstructionHandler = bool (*)(void* context);

class SignalDispatch {
public:
    void RemoveHandlers() {}
    void RegisterAccessViolationHandler(const AccessViolationHandler& handler, u32 priority) {
        access_violation_handlers.emplace(HandlerEntry{handler, priority});
    }
    void RegisterIllegalInstructionHandler(const IllegalInstructionHandler&, u32) {}
    bool DispatchAccessViolation(void* context, void* guest_fault_address) const {
        for (const auto& e : access_violation_handlers) {
            if (e.handler(context, guest_fault_address)) {
                return true;
            }
        }
        return false;
    }

private:
    struct HandlerEntry {
        AccessViolationHandler handler;
        u32 priority;
        bool operator<(const HandlerEntry& r) const {
            return priority < r.priority || (priority == r.priority && handler < r.handler);
        }
    };
    std::set<HandlerEntry> access_violation_handlers;
};

using Signals = Common::Singleton<SignalDispatch>;

} // namespace Core
