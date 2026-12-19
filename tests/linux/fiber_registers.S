// SPDX-License-Identifier: GPL-2.0-only
// SysV AMD64: call function(argument) with distinct values in each preserved
// integer register. Keep the seed on the stack across the continuation switch.
.text
.globl fixture_callee_saved
.type fixture_callee_saved, @function
fixture_callee_saved:
    push %rbp
    push %rbx
    push %r12
    push %r13
    push %r14
    push %r15
    push %rdx
    mov %rdi, %rax
    mov %rsi, %rdi
    lea 1(%rdx), %rbp
    lea 2(%rdx), %rbx
    lea 3(%rdx), %r12
    lea 4(%rdx), %r13
    lea 5(%rdx), %r14
    lea 6(%rdx), %r15
    call *%rax
    pop %rdx
    xor %eax, %eax
    .irp reg, rbp, rbx, r12, r13, r14, r15
        inc %rdx
        cmp %rdx, %\reg
        setne %cl
        movzbl %cl, %ecx
        add %ecx, %eax
    .endr
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbx
    pop %rbp
    ret
.size fixture_callee_saved, .-fixture_callee_saved
.section .note.GNU-stack,"",@progbits
