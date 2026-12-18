// SPDX-License-Identifier: GPL-2.0-or-later
#include "slice_context.h"
#include "slice_api.h"
#include "slice_generated.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Noreturn void slice_fail(GuestContext *ctx, const char *reason, uint64_t operand) {
    ctx->status = 2;
    snprintf(ctx->error, sizeof(ctx->error), "%s: guest RIP=0x%" PRIx64
             " operand=0x%" PRIx64, reason, ctx->rip, operand);
    longjmp(ctx->trap, 1);
}

uint64_t *slice_u64(GuestContext *ctx, uint64_t address) {
    if (address > ctx->mem_size || 8 > ctx->mem_size - address)
        slice_fail(ctx, "guest memory out of bounds", address);
    if (address & 7)
        slice_fail(ctx, "unaligned u64 unsupported by bounded arena", address);
    return (uint64_t *)(ctx->mem_base + address);
}

void slice_step(GuestContext *ctx) {
    if (++ctx->steps > ctx->step_limit)
        slice_fail(ctx, "instruction budget exceeded", ctx->steps);
    for (unsigned index = 0; index < SLICE_INSTRUCTION_COUNT; ++index) {
        if (ctx->rip == slice_instruction_addresses[index]) {
            ctx->visited |= UINT64_C(1) << index;
            return;
        }
    }
    slice_fail(ctx, "unknown instruction address", ctx->rip);
}

void slice_return(GuestContext *ctx) {
    uint64_t target = *slice_u64(ctx, ctx->rsp);
    if (target != ctx->return_target)
        slice_fail(ctx, "unresolved guest return target", target);
    ctx->rip = target;
}

static uint64_t flags(const GuestContext *ctx) {
    return (uint64_t)ctx->cf | (uint64_t)ctx->pf << 2 | (uint64_t)ctx->af << 4 |
           (uint64_t)ctx->zf << 6 | (uint64_t)ctx->sf << 7 |
           (uint64_t)ctx->df << 10 | (uint64_t)ctx->of << 11;
}

int slice_run(const uint64_t fields[4], uint64_t initial_rax,
              SliceFault fault, SliceResult *result) {
    if (!result) return 2;
    memset(result, 0, sizeof(*result));
    if (!fields || fault < SLICE_NORMAL || fault > SLICE_STEP_LIMIT) {
        result->status = 2;
        snprintf(result->error, sizeof(result->error), "invalid native wrapper input");
        return 2;
    }
    GuestContext *ctx = calloc(1, sizeof(*ctx));
    uint8_t *memory = malloc(4096);
    uint8_t *before = malloc(4096);
    if (!ctx || !memory || !before) {
        free(ctx); free(memory); free(before);
        result->status = 2;
        snprintf(result->error, sizeof(result->error), "host arena allocation failed");
        return 2;
    }
    memset(memory, 0xa5, 4096);
    for (unsigned index = 0; index < 16; ++index)
        ctx->gpr[index] = UINT64_C(0x5a5a000000000000) + index;
    ctx->rax = initial_rax;
    ctx->rdi = 0x100;
    ctx->rsp = 4096 - 8; // Guest function entry has RSP mod 16 == 8.
    ctx->rip = SLICE_GUEST_START;
    ctx->mem_base = memory;
    ctx->mem_size = 4096;
    ctx->step_limit = 64;
    ctx->return_target = UINT64_C(0xfeedface);
    ctx->cf = ctx->pf = ctx->af = ctx->zf = ctx->sf = ctx->of = 1;
    for (unsigned index = 0; index < 4; ++index) {
        if (slice_field_offsets[index] > 2048) {
            free(ctx); free(memory); free(before);
            result->status = 2;
            snprintf(result->error, sizeof(result->error), "fixture field offset exceeds budget");
            return 2;
        }
        memcpy(memory + ctx->rdi + slice_field_offsets[index], &fields[index], 8);
    }
    uint64_t return_slot = fault == SLICE_BAD_RETURN ? UINT64_C(0xdeadbeef) : ctx->return_target;
    memcpy(memory + ctx->rsp, &return_slot, 8);
    if (fault == SLICE_BAD_DATA) ctx->rdi = UINT64_C(0x8000000000000000);
    if (fault == SLICE_UNALIGNED_DATA) ++ctx->rdi;
    if (fault == SLICE_STEP_LIMIT) ctx->step_limit = 1;
    uint64_t original_registers[16];
    memcpy(original_registers, ctx->gpr, sizeof(original_registers));
    memcpy(before, memory, 4096);
    // Mutable state lives on the heap, avoiding indeterminate automatic values
    // after a diagnostic longjmp. No guest exceptions/nonlocal control flow here.
    if (setjmp(ctx->trap) == 0) SLICE_FUNCTION(ctx);
    result->rax = ctx->rax;
    result->rflags = flags(ctx);
    result->rip = ctx->rip;
    result->rsp = ctx->rsp;
    result->steps = ctx->steps;
    result->visited = ctx->visited;
    result->stack_ok = ctx->rsp == 4096 && ctx->rip == ctx->return_target;
    result->memory_ok = memcmp(before, memory, 4096) == 0;
    result->registers_ok = 1;
    for (unsigned index = 1; index < 16; ++index) {
        if (index != 4 && ctx->gpr[index] != original_registers[index])
            result->registers_ok = 0;
    }
    result->status = ctx->status;
    memcpy(result->error, ctx->error, sizeof(result->error));
    free(ctx); free(memory); free(before);
    return result->status;
}
