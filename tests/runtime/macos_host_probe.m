// SPDX-License-Identifier: GPL-2.0-or-later
// Deliberately unsafe development-only reproduction; never linked into the app.
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#import <Cocoa/Cocoa.h>
#include <ucontext.h>
#include <stdlib.h>
#include <stdio.h>

static ucontext_t caller, fiber;
static void entry(void) {
    @autoreleasepool {
        fprintf(stderr, "probe: AppKit initialization on main-thread alternate stack\n");
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp finishLaunching];
        NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 320, 180)
            styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
        [window makeKeyAndOrderFront:nil];
        // AppKit diagnostics may request a native backtrace while initializing.
        NSLog(@"probe stack: %@", [NSThread callStackSymbols]);
        fprintf(stderr, "probe: alternate-stack window initialized\n");
    }
}
int main(void) {
    if (getcontext(&fiber)) return 2;
    fiber.uc_stack.ss_sp = malloc(1024 * 1024);
    if (!fiber.uc_stack.ss_sp) return 2;
    fiber.uc_stack.ss_size = 1024 * 1024;
    fiber.uc_link = &caller;
    makecontext(&fiber, entry, 0);
    if (swapcontext(&caller, &fiber)) return 2;
    return 0;
}
