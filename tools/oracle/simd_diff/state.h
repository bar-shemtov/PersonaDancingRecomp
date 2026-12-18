// SPDX-License-Identifier: GPL-2.0-or-later
// Shared development-only oracle state. Field offsets are mirrored in
// x86_trampoline.S; the static asserts below keep them in sync.
#ifndef SIMD_DIFF_STATE_H
#define SIMD_DIFF_STATE_H

#include <stddef.h>
#include <stdint.h>

#define MEM_SIZE 256u
// The memory operand base register (r15) points MEM_BASE_OFFSET bytes into the
// window; synthesized operands use [r15+0x20], i.e. window bytes 0xA0..0xBF
// for 32-byte operands, with untouched guard bytes on both sides.
#define MEM_BASE_OFFSET 0x80u
#define MEM_GUEST 0x10000u

typedef struct State {
  uint64_t gpr[16];   // rax rcx rdx rbx rsp rbp rsi rdi r8..r15 (rsp unused)
  uint64_t rflags;    // 0x00
  uint32_t mxcsr;     // 0x88
  uint32_t x87_depth; // 0x8c: valid x87 stack entries, ST(0)..ST(depth-1)
  uint16_t fcw;       // 0x90
  uint16_t fsw;       // 0x92 (output only; informational)
  uint32_t pad;       // 0x94
  double st[8];       // 0x98: st[i] = ST(i) as IEEE double
  uint8_t ymm[16][32]; // 0xd8
  uint8_t mem[MEM_SIZE]; // 0x2d8
} State;

_Static_assert(offsetof(State, rflags) == 0x80, "rflags");
_Static_assert(offsetof(State, mxcsr) == 0x88, "mxcsr");
_Static_assert(offsetof(State, x87_depth) == 0x8c, "x87_depth");
_Static_assert(offsetof(State, fcw) == 0x90, "fcw");
_Static_assert(offsetof(State, fsw) == 0x92, "fsw");
_Static_assert(offsetof(State, st) == 0x98, "st");
_Static_assert(offsetof(State, ymm) == 0xd8, "ymm");
_Static_assert(offsetof(State, mem) == 0x2d8, "mem");

#endif
