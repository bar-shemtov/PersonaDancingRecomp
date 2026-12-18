// SPDX-License-Identifier: GPL-2.0-or-later
// Development-only x86_64 oracle trampoline (run under Rosetta 2). Loads the
// complete architectural state from a State, jumps to one case instruction
// (which jumps back to _simd_case_exit) and stores the resulting state.
// Offsets mirror state.h.
.intel_syntax noprefix

#define OFF_RFLAGS 0x80
#define OFF_MXCSR 0x88
#define OFF_DEPTH 0x8c
#define OFF_FCW 0x90
#define OFF_FSW 0x92
#define OFF_ST 0x98
#define OFF_YMM 0xd8

.data
.p2align 4
g_state: .quad 0
g_target: .quad 0
g_saved_rsp: .quad 0
g_tmp: .quad 0
g_cw: .word 0
.p2align 2
g_default_mxcsr: .long 0x1f80

.text
// void x86_run(State *state, void (*case_fn)(void))
.globl _x86_run
.p2align 4
_x86_run:
    push rbp
    mov rbp, rsp
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov [rip + g_state], rdi
    mov [rip + g_target], rsi
    mov [rip + g_saved_rsp], rsp

    // x87: empty stack, requested control word, then push ST(depth-1)..ST(0).
    fninit
    fldcw word ptr [rdi + OFF_FCW]
    mov ecx, dword ptr [rdi + OFF_DEPTH]
1:  test ecx, ecx
    jz 2f
    dec ecx
    fld qword ptr [rdi + OFF_ST + rcx*8]
    jmp 1b
2:
    ldmxcsr dword ptr [rdi + OFF_MXCSR]
    vmovdqu ymm0, ymmword ptr [rdi + OFF_YMM + 0*32]
    vmovdqu ymm1, ymmword ptr [rdi + OFF_YMM + 1*32]
    vmovdqu ymm2, ymmword ptr [rdi + OFF_YMM + 2*32]
    vmovdqu ymm3, ymmword ptr [rdi + OFF_YMM + 3*32]
    vmovdqu ymm4, ymmword ptr [rdi + OFF_YMM + 4*32]
    vmovdqu ymm5, ymmword ptr [rdi + OFF_YMM + 5*32]
    vmovdqu ymm6, ymmword ptr [rdi + OFF_YMM + 6*32]
    vmovdqu ymm7, ymmword ptr [rdi + OFF_YMM + 7*32]
    vmovdqu ymm8, ymmword ptr [rdi + OFF_YMM + 8*32]
    vmovdqu ymm9, ymmword ptr [rdi + OFF_YMM + 9*32]
    vmovdqu ymm10, ymmword ptr [rdi + OFF_YMM + 10*32]
    vmovdqu ymm11, ymmword ptr [rdi + OFF_YMM + 11*32]
    vmovdqu ymm12, ymmword ptr [rdi + OFF_YMM + 12*32]
    vmovdqu ymm13, ymmword ptr [rdi + OFF_YMM + 13*32]
    vmovdqu ymm14, ymmword ptr [rdi + OFF_YMM + 14*32]
    vmovdqu ymm15, ymmword ptr [rdi + OFF_YMM + 15*32]
    push qword ptr [rdi + OFF_RFLAGS]
    popfq
    mov rax, [rdi + 0*8]
    mov rcx, [rdi + 1*8]
    mov rdx, [rdi + 2*8]
    mov rbx, [rdi + 3*8]
    mov rbp, [rdi + 5*8]
    mov rsi, [rdi + 6*8]
    mov r8, [rdi + 8*8]
    mov r9, [rdi + 9*8]
    mov r10, [rdi + 10*8]
    mov r11, [rdi + 11*8]
    mov r12, [rdi + 12*8]
    mov r13, [rdi + 13*8]
    mov r14, [rdi + 14*8]
    mov r15, [rdi + 15*8]
    mov rdi, [rdi + 7*8]
    jmp qword ptr [rip + g_target]

.globl _simd_case_exit
.p2align 4
_simd_case_exit:
    pushfq
    mov [rip + g_tmp], rdi
    mov rdi, [rip + g_state]
    mov [rdi + 0*8], rax
    mov [rdi + 1*8], rcx
    mov [rdi + 2*8], rdx
    mov [rdi + 3*8], rbx
    mov [rdi + 5*8], rbp
    mov [rdi + 6*8], rsi
    mov [rdi + 8*8], r8
    mov [rdi + 9*8], r9
    mov [rdi + 10*8], r10
    mov [rdi + 11*8], r11
    mov [rdi + 12*8], r12
    mov [rdi + 13*8], r13
    mov [rdi + 14*8], r14
    mov [rdi + 15*8], r15
    mov rax, [rip + g_tmp]
    mov [rdi + 7*8], rax
    pop rax
    mov [rdi + OFF_RFLAGS], rax
    // Capture MXCSR and restore the default before any further vector moves:
    // under Rosetta 2, register/memory moves executed while a case-loaded
    // DAZ/FTZ/rounding mode is active were observed to alter data (oracle
    // artifact, not x86 semantics).
    stmxcsr dword ptr [rdi + OFF_MXCSR]
    ldmxcsr dword ptr [rip + g_default_mxcsr]
    vmovdqu ymmword ptr [rdi + OFF_YMM + 0*32], ymm0
    vmovdqu ymmword ptr [rdi + OFF_YMM + 1*32], ymm1
    vmovdqu ymmword ptr [rdi + OFF_YMM + 2*32], ymm2
    vmovdqu ymmword ptr [rdi + OFF_YMM + 3*32], ymm3
    vmovdqu ymmword ptr [rdi + OFF_YMM + 4*32], ymm4
    vmovdqu ymmword ptr [rdi + OFF_YMM + 5*32], ymm5
    vmovdqu ymmword ptr [rdi + OFF_YMM + 6*32], ymm6
    vmovdqu ymmword ptr [rdi + OFF_YMM + 7*32], ymm7
    vmovdqu ymmword ptr [rdi + OFF_YMM + 8*32], ymm8
    vmovdqu ymmword ptr [rdi + OFF_YMM + 9*32], ymm9
    vmovdqu ymmword ptr [rdi + OFF_YMM + 10*32], ymm10
    vmovdqu ymmword ptr [rdi + OFF_YMM + 11*32], ymm11
    vmovdqu ymmword ptr [rdi + OFF_YMM + 12*32], ymm12
    vmovdqu ymmword ptr [rdi + OFF_YMM + 13*32], ymm13
    vmovdqu ymmword ptr [rdi + OFF_YMM + 14*32], ymm14
    vmovdqu ymmword ptr [rdi + OFF_YMM + 15*32], ymm15

    // x87: record status/control, then pop the live stack as doubles with
    // exceptions masked so that a case-loaded control word cannot fault here.
    fnstsw ax
    mov word ptr [rdi + OFF_FSW], ax
    fnstcw word ptr [rdi + OFF_FCW]
    movzx ecx, word ptr [rdi + OFF_FCW]
    or ecx, 0x3f
    mov word ptr [rip + g_cw], cx
    fnclex
    fldcw word ptr [rip + g_cw]
    movzx ecx, ax
    shr ecx, 11
    and ecx, 7
    neg ecx
    and ecx, 7          // depth = (8 - TOP) & 7
    mov dword ptr [rdi + OFF_DEPTH], ecx
    xor edx, edx
3:  cmp edx, ecx
    jae 4f
    fstp qword ptr [rdi + OFF_ST + rdx*8]
    inc edx
    jmp 3b
4:  fninit
    mov rsp, [rip + g_saved_rsp]
    vzeroupper
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret
