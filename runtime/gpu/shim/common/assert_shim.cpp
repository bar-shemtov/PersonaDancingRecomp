// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-FileCopyrightText: 2013 Dolphin Emulator Project
// SPDX-FileCopyrightText: 2014 Citra Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: replaces common/assert.cpp. Every failed ASSERT/UNREACHABLE in the vendored GPU code
// aborts the process (fail closed) after flushing the diagnostic. There is no emulator to shut
// down; a host hook may add context (e.g. the guest submission being processed).
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include "common/assert.h"
#include "guest_memory.h"

extern "C" {
void (*ps4gpu_fatal_hook)(void) = nullptr;
}

void assert_fail_impl() {
    std::fflush(stderr);
    Ps4Gpu::PrintFatalContext();
    if (ps4gpu_fatal_hook) {
        ps4gpu_fatal_hook();
    }
    std::fprintf(stderr, "[ps4gpu] FATAL: assertion failed in vendored GPU code; aborting\n");
    std::fflush(stderr);
    std::abort();
}

[[noreturn]] void unreachable_impl() {
    assert_fail_impl();
    std::abort();
}

void assert_fail_debug_msg(const char* msg) {
    LOG_CRITICAL(Debug, "Assertion Failed!\n{}", msg);
    assert_fail_impl();
}
