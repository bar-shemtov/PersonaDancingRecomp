// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SLICE_CONTEXT_H
#define SLICE_CONTEXT_H

#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>

typedef struct GuestContext {
    union {
        struct {
            uint64_t rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi;
            uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
        };
        uint64_t gpr[16];
    };
    uint64_t rip;
    uint8_t cf, pf, af, zf, sf, of, df;
    uint8_t *mem_base;
    size_t mem_size;
    uint64_t steps, step_limit, visited, return_target;
    jmp_buf trap;
    int status;
    char error[160];
} GuestContext;

void slice_step(GuestContext *ctx);
_Noreturn void slice_fail(GuestContext *ctx, const char *reason, uint64_t operand);
uint64_t *slice_u64(GuestContext *ctx, uint64_t address);
void slice_return(GuestContext *ctx);

#define MEM_U64(address) (*slice_u64(ctx, (uint64_t)(address)))
// The bounded leaf has no unwind frames; validate its guest RET contract here.
#define RECOMP_POP_UNWIND() slice_return(ctx)

static inline void set_flags_sub_u64(GuestContext *ctx, uint64_t a,
                                      uint64_t b, uint64_t result) {
    ctx->cf = a < b;
    ctx->pf = !__builtin_parity((unsigned)(uint8_t)result);
    ctx->af = ((a ^ b ^ result) >> 4) & 1;
    ctx->zf = result == 0;
    ctx->sf = result >> 63;
    ctx->of = ((a ^ b) & (a ^ result)) >> 63;
}

#endif
