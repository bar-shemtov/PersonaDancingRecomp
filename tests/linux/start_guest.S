// SPDX-License-Identifier: GPL-2.0-only
// Check the actual translated entry contract. The host ignores RAX at exit,
// so report each failed invariant through a distinct unresolved guest call.
.text
.globl _start
.type _start,@function
_start:
    mov $0x510000, %eax
    cmpq $2, (%rdi)
    jne .Lfail
    cmpq $2, (%rsp)
    jne .Lfail
    mov 8(%rdi), %rcx
    cmp %rcx, 8(%rsp)
    jne .Lfail
    cmpb $'/', (%rcx)
    jne .Lfail
    mov 16(%rdi), %rcx
    cmpl $0x006b6f, (%rcx)
    jne .Lfail
    cmpq $0, 24(%rdi)
    jne .Lfail
    mov $0x520000, %eax
    mov %fs:0, %rcx
    add $0x10000, %rcx
    cmp %rcx, %rdi
    jne .Lfail
    mov $0x530000, %eax
    cmpl $0x12345678, marker(%rip)
    jne .Lfail
    ret
.Lfail:
    call *%rax
    ret
.size _start, .-_start
.data
marker:
    .long 0x12345678
.section .note.GNU-stack,"",@progbits
