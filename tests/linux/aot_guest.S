// SPDX-License-Identifier: GPL-2.0-only
// Synthetic AMD64 guest. Positive path updates *RDI and returns the sum in RAX.
// The negative path calls the guest address supplied in RDX.
.text
.globl _start
.type _start,@function
_start:
    test %rdx, %rdx
    jnz .Lcall
    mov (%rdi), %rax
    add %rsi, %rax
    mov %rax, (%rdi)
    ret
.Lcall:
    push %rbx
    call *%rdx
    pop %rbx
    ret
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
