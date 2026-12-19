// SPDX-FileCopyrightText: 2013 Dolphin Emulator Project
// SPDX-FileCopyrightText: 2014 Citra Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: replaces common/thread.cpp (which names guest kernel pthreads); host threads only.
#include <pthread.h>
#include <thread>
#include "common/thread.h"

namespace Common {

void SetCurrentThreadRealtime(std::chrono::nanoseconds) {}

void SetCurrentThreadPriority(ThreadPriority) {}

void SetCurrentThreadName(const char* name) {
#if defined(__linux__)
    pthread_setname_np(pthread_self(), name);
#else
    pthread_setname_np(name);
#endif
}

void SetThreadName(void*, const char*) {}

bool AccurateSleep(std::chrono::nanoseconds duration, std::chrono::nanoseconds* remaining,
                   bool) {
    std::this_thread::sleep_for(duration);
    if (remaining) {
        *remaining = {};
    }
    return true;
}

AccurateTimer::AccurateTimer(std::chrono::nanoseconds target_interval)
    : target_interval(target_interval) {}

void AccurateTimer::Start() {
    start_time = std::chrono::high_resolution_clock::now();
}

void AccurateTimer::End() {
    const auto elapsed = std::chrono::high_resolution_clock::now() - start_time;
    if (elapsed < target_interval) {
        std::this_thread::sleep_for(target_interval - elapsed);
    }
}

std::string GetCurrentThreadName() {
    char name[64]{};
    pthread_getname_np(pthread_self(), name, sizeof name);
    return name;
}

} // namespace Common
