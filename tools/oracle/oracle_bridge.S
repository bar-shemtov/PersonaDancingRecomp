// SPDX-License-Identifier: GPL-2.0-or-later
// Development-only AMD64 ABI bridge. Original bytes are linked separately.
.text
.globl _oracle_call
.p2align 4
_oracle_call:
    pushq %rbp
    movq %rsp, %rbp
    pushq %r12
    pushq %r13
    movq %rdx, %r12
    movq %rsp, %r13
    movq %rsi, %rax
    callq _original_function
    pushfq
    popq %rdx
    movq %rax, 0(%r12)
    movq %rdx, 8(%r12)
    cmpq %r13, %rsp
    sete 16(%r12)
    popq %r13
    popq %r12
    popq %rbp
    retq
