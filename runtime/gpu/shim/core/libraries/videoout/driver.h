// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: the VideoOut port subset Liverpool uses (flip-label waits). Display buffers and flips
// are owned by the host runtime and reported through ps4gpu.h.
#pragma once
#include <array>
#include <condition_variable>
#include <mutex>
#include "common/types.h"
#include "core/libraries/videoout/buffer.h"

namespace Libraries::VideoOut {

constexpr u32 Ps4GpuMaxDisplayBuffers = 16;

struct VideoOutPort {
    std::array<u64, Ps4GpuMaxDisplayBuffers> buffer_labels{}; // host-side labels (unused by P3D)
    std::mutex vo_mutex;
    std::condition_variable vo_cv;

    bool IsVoLabel(const u64* address) const {
        return address >= &buffer_labels[0] && address <= &buffer_labels[Ps4GpuMaxDisplayBuffers - 1];
    }
    void WaitVoLabel(auto&& pred) {
        std::unique_lock lk{vo_mutex};
        vo_cv.wait(lk, pred);
    }
    void SignalVoLabel() {
        std::scoped_lock lk{vo_mutex};
        vo_cv.notify_one();
    }
};

} // namespace Libraries::VideoOut
