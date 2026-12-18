// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SLICE_API_H
#define SLICE_API_H

#include <stdint.h>

typedef enum SliceFault {
    SLICE_NORMAL, SLICE_BAD_DATA, SLICE_UNALIGNED_DATA,
    SLICE_BAD_RETURN, SLICE_STEP_LIMIT
} SliceFault;

typedef struct SliceResult {
    uint64_t rax, rflags, rip, rsp, steps, visited;
    int stack_ok, memory_ok, registers_ok, status;
    char error[160];
} SliceResult;

// Inputs are values, not pointers. The wrapper constructs an explicit guest arena.
int slice_run(const uint64_t fields[4], uint64_t initial_rax,
              SliceFault fault, SliceResult *result);

#endif
