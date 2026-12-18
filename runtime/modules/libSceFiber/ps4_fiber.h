// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PS4_FIBER_H
#define PS4_FIBER_H
#include "recomp_context.h"
#ifdef __cplusplus
extern "C" {
#endif
void shim_sceFiberInitialize(GuestContext *ctx);
void shim_sceFiberInitializeWithInternalOptionImpl(GuestContext *ctx);
void shim_sceFiberOptParamInitialize(GuestContext *ctx);
void shim_sceFiberFinalize(GuestContext *ctx);
void shim_sceFiberRun(GuestContext *ctx);
void shim_sceFiberSwitch(GuestContext *ctx);
void shim_sceFiberReturnToThread(GuestContext *ctx);
void shim_sceFiberGetSelf(GuestContext *ctx);
void shim_sceFiberAttachContextAndRun(GuestContext *ctx);
void shim_sceFiberAttachContextAndSwitch(GuestContext *ctx);
void shim_sceFiberGetInfo(GuestContext *ctx);
void shim_sceFiberRename(GuestContext *ctx);
void shim_sceFiberStartContextSizeCheck(GuestContext *ctx);
void shim_sceFiberStopContextSizeCheck(GuestContext *ctx);
void shim_sceFiberGetThreadFramePointerAddress(GuestContext *ctx);
#ifdef __cplusplus
}
#endif
#endif
