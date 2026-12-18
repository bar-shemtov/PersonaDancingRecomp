// SPDX-License-Identifier: GPL-2.0-or-later
// Error-injection seam only. Never linked into a game executable.
#include "ps4_videoout.h"
#include "ps4_metal_screen.h"
#include "ps4_gpu_prof.h"
#include "ps4_gpu_replay.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static int injected_status = -EIO;
static int event_posts;
/* The flip path calls these unconditionally; the fixture counts them and checks the counts. */
static int replay_flip_calls;
static int dump_calls;
static int prof_add_calls;

/* Real sources for these are the Metal/GPU backend (ps4_gnm_metal.mm, ps4_gcn_batch.mm,
 * ps4_gpu_replay.cpp, ps4_metal_screen.m); this fixture links none of them. Each stub either
 * matches the disabled state the fixture runs in, or aborts if the flip path reaches a branch
 * that needs the real backend. */
int ps4_gnm_scanout_detile(GuestContext *ctx, uint64_t guest_addr, uint64_t guest_available, uint32_t width,
                           uint32_t height, uint32_t pitch_pixels, uint32_t swap_rb, uint8_t *out, size_t out_bytes) {
    (void)ctx; (void)guest_addr; (void)guest_available; (void)width; (void)height;
    (void)pitch_pixels; (void)swap_rb; (void)out; (void)out_bytes;
    fprintf(stderr, "macos_host_videoout_fixture: GPU detile reached; fixture uses linear format only\n");
    abort();
}
int ps4_gpu_prof_enabled(void) { return 0; } /* profiler off: prof_flip must never run */
void ps4_gpu_prof_add(int slot, double value) {
    (void)slot; (void)value;
    ++prof_add_calls;
}
void ps4_gpu_prof_flip(long long flip_arg, double period_ms, double gap_ms, double flip_ms) {
    (void)flip_arg; (void)period_ms; (void)gap_ms; (void)flip_ms;
    fprintf(stderr, "macos_host_videoout_fixture: ps4_gpu_prof_flip reached while profiler disabled\n");
    abort();
}
double ps4_gpu_prof_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}
void ps4_gpu_replay_capture_flip(GuestContext *ctx, int64_t flip_arg, int32_t buffer_index, uint64_t address,
                                 uint32_t width, uint32_t height, uint32_t pitch, uint32_t format, uint32_t tmode,
                                 const uint8_t *bgra, size_t bgra_bytes) {
    (void)ctx; (void)flip_arg; (void)buffer_index; (void)address; (void)pitch; (void)tmode;
    (void)bgra; (void)bgra_bytes;
    if (format != 0x80002200u || width != 1 || height != 1) {
        fprintf(stderr, "macos_host_videoout_fixture: unexpected replay capture arguments\n");
        abort();
    }
    ++replay_flip_calls; /* capture disabled: the real function only counts flips */
}
int ps4_scanout_dump_frame(const uint8_t *bgra, int width, int height) {
    (void)bgra; (void)width; (void)height;
    ++dump_calls; /* PS4_SCANOUT_DUMP_DIR unset: the real function returns 0 without writing */
    return 0;
}
int ps4_metal_screen_init(int width, int height, const char *title) {
    assert(width == 1920 && height == 1080 && title);
    return injected_status;
}
int ps4_metal_screen_present_frame(const void *pixels, size_t pitch, int width, int height) {
    (void)pixels; (void)pitch; (void)width; (void)height;
    return -EIO;
}
int ps4_equeue_post_event(OrbisKernelEqueue eq, uint64_t ident, int16_t filter, int64_t data, void *udata) {
    (void)eq; (void)filter; (void)data; (void)udata;
    if (ident == 6) ++event_posts;
    return 0;
}
void ps4_videoout_destroy(void);
int main(void) {
    for (int i = 0; i < 16; ++i) assert(sceVideoOutOpen(0, 0, 0, NULL) == -EIO);
    injected_status = -ENXIO;
    assert(sceVideoOutOpen(0, 0, 0, NULL) == -ENXIO);
    // Synthetic success is only to inspect rollback and failure publication.
    injected_status = 0;
    int handle = sceVideoOutOpen(0, 0, 0, NULL);
    assert(handle == 1); // failed opens did not publish or consume handles
    char bytes[16] = {0};
    GuestContext ctx = {0};
    ctx.mem_base = (uint8_t *)bytes;
    ctx.mem_size = sizeof bytes; /* guest buffer addresses must lie inside this window */
    void *buffers[] = {(void *)1};
    OrbisVideoOutBufferAttribute attr = {0};
    /* Supported format; linear tiling (tmode 1) keeps the scanout on the CPU conversion path. */
    attr.width = 1; attr.height = 1; attr.pixelPitch = 1; attr.format = (int32_t)0x80002200u;
    attr.tmode = 1; /* PS4_VIDEOOUT_TILING_LINEAR (0 is TILE) */
    assert(sceVideoOutRegisterBuffers(handle, 0, buffers, 1, &attr) == 0);
    assert(sceVideoOutAddFlipEvent(1, handle, NULL) == 0);
    assert(sceVideoOutSubmitFlip(&ctx, handle, 0, 0, 99) == -EIO);
    // The flip reached detile, replay capture, dump and present exactly once each.
    assert(replay_flip_calls == 1 && dump_calls == 1 && prof_add_calls == 3);
    OrbisVideoOutFlipStatus status;
    assert(sceVideoOutGetFlipStatus(handle, &status) == 0 && status.num == 0);
    assert(event_posts == 0);
    assert(sceVideoOutClose(handle) == 0);
    ps4_videoout_destroy();
    puts("PASS UI startup failures publish no handle; presentation failure publishes no flip/event");
    return 0;
}
