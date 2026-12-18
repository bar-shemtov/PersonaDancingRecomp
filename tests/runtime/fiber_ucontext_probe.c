// SPDX-License-Identifier: GPL-2.0-or-later
#define _XOPEN_SOURCE 700
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <ucontext.h>

static ucontext_t caller, fiber;
static unsigned progress;
static char stack[65536];
static void entry(void) {
    volatile unsigned preserved = 41;
    progress = 1;
    if (swapcontext(&fiber, &caller)) abort();
    if (preserved != 41 || progress != 2) abort();
    progress = 3;
    if (swapcontext(&fiber, &caller)) abort();
    abort();
}
int main(void) {
    errno = 0;
    int result = getcontext(&fiber);
    printf("getcontext result=%d errno=%d\n", result, errno);
    if (result) return 1;
    fiber.uc_stack.ss_sp = stack;
    fiber.uc_stack.ss_size = sizeof(stack);
    fiber.uc_link = &caller;
    makecontext(&fiber, entry, 0);
    if (swapcontext(&caller, &fiber) || progress != 1) abort();
    progress = 2;
    if (swapcontext(&caller, &fiber) || progress != 3) abort();
    puts("PASS makecontext/swapcontext yield/resume preserves C frame");
    return 0;
}
