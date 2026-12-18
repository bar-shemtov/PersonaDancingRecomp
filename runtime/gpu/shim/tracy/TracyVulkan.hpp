// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: profiler disabled.
#pragma once
#include "Tracy.hpp"
#define TracyVkCtx void*
#define TracyVkCollect(ctx, cmdbuf)
#define TracyVkNamedZoneC(ctx, var, cmd, name, color, active)
#define TracyVkContextName(ctx, name, size)
#define TracyVkContextHostCalibrated(...) nullptr
#define TracyVkContextCalibrated(...) nullptr
#define TracyVkContext(...) nullptr
#define TracyVkDestroy(ctx)
namespace tracy {
struct VkCtxScope {
    template <class... A>
    VkCtxScope(A&&...) {}
};
} // namespace tracy
