// SPDX-License-Identifier: GPL-2.0-or-later
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#import <Cocoa/Cocoa.h>
#include <pthread.h>
#include <ucontext.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "ps4_macos_host.h"
#include "ps4_metal_screen.h"

static ucontext_t caller, fiber;
static int event_count, callback_count;
static const char *mode;
static int ordinary_stack(void *pointer) {
    uintptr_t top = (uintptr_t)pthread_get_stackaddr_np(pthread_self());
    size_t size = pthread_get_stacksize_np(pthread_self());
    uintptr_t address = (uintptr_t)pointer;
    return address >= top - size && address < top;
}
// Only input sinks are synthetic; AppKit, window, Metal and host are real.
void ps4_pad_handle_key(unsigned short keyCode, int isDown) {
    assert(pthread_main_np());
    if (keyCode == 0 && isDown == 1) ++event_count;
}
void ps4_keyboard_handle_key(unsigned short keyCode, int isDown, NSUInteger flags) {
    assert(pthread_main_np());
    (void)keyCode; (void)isDown; (void)flags;
}
void ps4_keyboard_handle_flags(NSUInteger flags) { assert(pthread_main_np()); (void)flags; }
void ps4_pad_handle_modifier(unsigned short keyCode, unsigned long flags) {
    assert(pthread_main_np());
    (void)keyCode; (void)flags;
}
void ps4_pad_release_keys(void) { assert(pthread_main_np()); }
static int nested(void *opaque) { assert(pthread_main_np()); return *(int *)opaque; }
static int callback(void *opaque) {
    int local = 41;
    assert(pthread_main_np() && ordinary_stack(&local));
    assert([NSThread callStackSymbols].count > 0);
    assert(*(int *)opaque == 73);
    assert(ps4_macos_host_main_sync(nested, &local) == 41);
    ++callback_count;
    return -EACCES;
}
static int exception_callback(void *opaque) {
    (void)opaque;
    [NSException raise:@"FixtureUIFailure" format:@"expected native failure"];
    return 0;
}
static int post_key(void *opaque) {
    (void)opaque;
    assert(pthread_main_np());
    NSEvent *event = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:0 timestamp:0 windowNumber:0 context:nil characters:@"a"
        charactersIgnoringModifiers:@"a" isARepeat:NO keyCode:0];
    [NSApp postEvent:event atStart:NO];
    return 0;
}
static int check_events(void *opaque) {
    (void)opaque;
    assert(pthread_main_np());
    return event_count;
}
static int quit_callback(void *opaque) {
    (void)opaque;
    [NSApp terminate:nil];
    return -1;
}
static void fiber_entry(void) {
    int local = 73;
    assert(!pthread_main_np() && !ordinary_stack(&local));
    assert(ps4_macos_host_main_sync(callback, &local) == -EACCES);
    assert(ps4_macos_host_main_sync(exception_callback, NULL) == -EIO);
    assert(ps4_metal_screen_init(320, 180, "Synthetic host boundary fixture") == 0);
    assert(ps4_metal_screen_get_device() && ps4_metal_screen_get_command_queue());
    assert(ps4_metal_screen_get_layer() && ps4_metal_screen_get_texture());
    if (!strcmp(mode, "quit")) {
        ps4_macos_host_main_sync(quit_callback, NULL);
        abort();
    }
    // Failure returns through the boundary, rather than a synthetic frame success.
    // A pitch shorter than one row is rejected by the screen. (A NULL pixel pointer is
    // not an error in the current screen: it presents without uploading, as upstream does.)
    unsigned char short_row[4] = {0};
    assert(ps4_metal_screen_present_frame(short_row, 1, 321, 180) == -EINVAL);
    assert(ps4_macos_host_main_sync(post_key, NULL) == 0);
    // No guest pump call here: the native host must deliver input independently.
    int delivered = 0;
    for (int i = 0; i < 100 && !delivered; ++i) {
        [NSThread sleepForTimeInterval:0.01];
        delivered = ps4_macos_host_main_sync(check_events, NULL);
    }
    assert(delivered == 1);
    ps4_metal_screen_destroy();
    assert(callback_count == 1);
    puts("PASS alternate worker stack -> ordinary native main UI; nested sync; exception; event delivery; teardown");
}
static int guest_entry(int argc, char **argv) {
    int local;
    assert(!pthread_main_np() && ordinary_stack(&local));
    assert(argc == 2 && argv[1] && !strcmp(argv[1], mode));
    assert(getcontext(&fiber) == 0);
    fiber.uc_stack.ss_sp = malloc(1024 * 1024);
    assert(fiber.uc_stack.ss_sp);
    fiber.uc_stack.ss_size = 1024 * 1024;
    fiber.uc_link = &caller;
    makecontext(&fiber, fiber_entry, 0);
    assert(swapcontext(&caller, &fiber) == 0);
    free(fiber.uc_stack.ss_sp);
    return 37;
}
static void *invalid_host_thread(void *opaque) {
    (void)opaque;
    assert(ps4_macos_host_run(0, NULL, guest_entry) == 1);
    return NULL;
}
int main(int argc, char **argv) {
    assert(argc == 2);
    mode = argv[1];
    int local = 73;
    assert(ps4_macos_host_main_sync(callback, &local) == -ENXIO);
    assert(ps4_metal_screen_init(320, 180, "inactive") == -ENXIO);
    assert(!ps4_metal_screen_get_device());
    pthread_t other;
    assert(pthread_create(&other, NULL, invalid_host_thread, NULL) == 0);
    assert(pthread_join(other, NULL) == 0);
    int status = ps4_macos_host_run(argc, argv, guest_entry);
    assert(status == 37);
    assert(ps4_macos_host_main_sync(callback, &local) == -ENXIO);
    assert(ps4_macos_host_run(argc, argv, guest_entry) == 1);
    return status;
}
