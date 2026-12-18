// SPDX-License-Identifier: GPL-2.0-or-later
#import <Cocoa/Cocoa.h>
#include "slice_context.h"
#include "slice_api.h"
#include "slice_generated.h"
#include <stdio.h>
#include <string.h>

static int any_nonzero(const uint64_t fields[4]) {
    for (int index = 0; index < 4; ++index) if (fields[index]) return 1;
    return 0;
}

static int append_report(char *report, size_t capacity, const char *line) {
    size_t used = strlen(report);
    int wrote = snprintf(report + used, capacity - used, "%s\n", line);
    return wrote > 0 && (size_t)wrote < capacity - used;
}

static int execute_slice(char *report, size_t capacity) {
    const uint64_t cases[][5] = {
        {0, 0, 0, 0, 0x1122334455667788ULL},
        {1, 0, 0, 0, 0x1122334455667788ULL},
        {0, 0, 0, 1ULL << 63, 0},
        {0, 0xff, 0, 0, 0xffffffffffffffffULL},
    };
    snprintf(report, capacity,
             "P3D CUSA12636 slice\nGuest function 0x%llx-0x%llx\nELF %s\n",
             (unsigned long long)SLICE_GUEST_START,
             (unsigned long long)SLICE_GUEST_END, SLICE_ELF_SHA256);
    int passed = 0;
    for (unsigned index = 0; index < 4; ++index) {
        SliceResult result;
        uint64_t fields[4] = {cases[index][0], cases[index][1], cases[index][2], cases[index][3]};
        if (slice_run(fields, cases[index][4], SLICE_NORMAL, &result) ||
            !result.stack_ok || !result.memory_ok || !result.registers_ok ||
            (result.rax & 0xff) != (uint64_t)any_nonzero(fields) ||
            (result.rax & ~0xffULL) != (cases[index][4] & ~0xffULL)) {
            append_report(report, capacity, "FAIL: translated function did not match expected AL/RAX");
            return 2;
        }
        char line[160];
        snprintf(line, sizeof(line), "case %u: RAX 0x%016llx  steps %llu  PASS",
                 index, (unsigned long long)result.rax, (unsigned long long)result.steps);
        if (!append_report(report, capacity, line)) return 2;
        ++passed;
    }
    char summary[80];
    snprintf(summary, sizeof(summary), "Executed translated fn_0x%llx: %d/4 fixtures passed",
             (unsigned long long)SLICE_GUEST_START, passed);
    append_report(report, capacity, summary);
    return 0;
}

static void save_report(const char *report) {
    FILE *file = fopen("/tmp/PersonaDancingSlice.last-run.txt", "w");
    if (file) { fputs(report, file); fclose(file); }
}

@interface SliceApp : NSObject <NSApplicationDelegate>
@property(retain) NSWindow *window;
@end

@implementation SliceApp
- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    char report[2048] = {0};
    int status = execute_slice(report, sizeof(report));
    save_report(report);
    fputs(report, stdout);
    fflush(stdout);
    NSTextView *text = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 640, 320)];
    text.editable = NO;
    text.string = [NSString stringWithUTF8String:report];
    text.font = [NSFont monospacedSystemFontOfSize:13 weight:NSFontWeightRegular];
    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 640, 320)];
    scroll.documentView = text;
    scroll.hasVerticalScroller = YES;
    self.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 640, 320)
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
                                                backing:NSBackingStoreBuffered defer:NO];
    self.window.title = status ? @"P3D Slice — failed" : @"P3D Slice — running";
    self.window.contentView = scroll;
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (status) [NSApp terminate:nil];
}
@end

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--run-and-exit") == 0) {
        char report[2048] = {0};
        int status = execute_slice(report, sizeof(report));
        save_report(report);
        fputs(report, stdout);
        return status;
    }
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        SliceApp *delegate = [SliceApp new];
        app.delegate = delegate;
        app.activationPolicy = NSApplicationActivationPolicyRegular;
        [app run];
    }
    return 0;
}
