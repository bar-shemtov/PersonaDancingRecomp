// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Synthetic checks for the VideoOut scanout conversion (ps4_videoout_scanout.c).
 * Guest bytes are produced with ps4_tiling_tile (the same tiling math the runtime
 * uses) from a known pattern, so no game data is involved. Each output pixel is
 * compared with the expected B,G,R,A bytes. Prints "PASS name" or "FAIL name: why"
 * per check and "SUMMARY pass=N fail=M"; exits 1 when any check fails.
 */
#include "ps4_gpu_tiling.h"
#include "ps4_videoout_scanout.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

static void report(const char *name, const char *why) {
    if (why == NULL) {
        printf("PASS %s\n", name);
        g_pass++;
    } else {
        printf("FAIL %s: %s\n", name, why);
        g_fail++;
    }
}

/* Known pattern: R, G, B, A for pixel (x, y). Channels differ so a swap is visible. */
static void pattern_rgba(uint32_t x, uint32_t y, uint8_t rgba[4]) {
    rgba[0] = (uint8_t)(x * 37u + y * 11u);
    rgba[1] = (uint8_t)(x * 3u + y * 101u + 5u);
    rgba[2] = (uint8_t)((x ^ y) * 29u);
    rgba[3] = (uint8_t)(x + 2u * y + 0x80u);
}

/* Expected presented bytes: B, G, R, A. */
static void expected_bgra(uint32_t x, uint32_t y, uint8_t out[4]) {
    uint8_t p[4];
    pattern_rgba(x, y, p);
    out[0] = p[2];
    out[1] = p[1];
    out[2] = p[0];
    out[3] = p[3];
}

/* Writes pixel (x, y) in the guest byte order of `format` into dst (4 bytes). */
static void guest_pixel(uint32_t format, uint32_t x, uint32_t y, uint8_t *dst) {
    uint8_t p[4];
    pattern_rgba(x, y, p);
    if (format == PS4_VIDEOOUT_FORMAT_A8B8G8R8_SRGB) {
        memcpy(dst, p, 4);
    } else {
        expected_bgra(x, y, dst);
    }
}

static int compare_output(const uint8_t *out, uint32_t w, uint32_t h, char *why, size_t why_len) {
    uint32_t x;
    uint32_t y;
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) {
            uint8_t want[4];
            const uint8_t *got = out + ((size_t)y * w + x) * 4u;
            expected_bgra(x, y, want);
            if (memcmp(got, want, 4) != 0) {
                snprintf(why, why_len, "pixel (%u,%u) got BGRA %02x %02x %02x %02x want %02x %02x %02x %02x",
                         x, y, got[0], got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
                return 1;
            }
        }
    }
    return 0;
}

static int all_bytes_are(const uint8_t *p, size_t n, uint8_t v) {
    size_t i;
    for (i = 0; i < n; ++i) {
        if (p[i] != v) return 0;
    }
    return 1;
}

#define OUT_SENTINEL 0xC3u
#define GUEST_SENTINEL 0x5Au

static void run_tiled(uint32_t w, uint32_t h, uint32_t format) {
    char name[160];
    char why[256];
    Ps4TiledSurface s;
    uint8_t *linear;
    uint8_t *guest;
    uint8_t *snapshot;
    uint8_t *out;
    size_t linear_bytes = (size_t)w * 4u * h;
    size_t slack = 4096;
    uint32_t x;
    uint32_t y;
    int rc;

    snprintf(name, sizeof(name), "tiled %ux%u format=0x%08x", w, h, format);
    if (ps4_tiling_surface_init(&s, 10, 32, w, h, 1) != PS4_TILING_OK) {
        report(name, "ps4_tiling_surface_init rejected the geometry");
        return;
    }
    linear = malloc(linear_bytes);
    guest = malloc((size_t)s.size_bytes + slack);
    snapshot = malloc((size_t)s.size_bytes + slack);
    out = malloc((size_t)w * h * 4u);
    if (!linear || !guest || !snapshot || !out) {
        report(name, "allocation failed");
        return;
    }
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) guest_pixel(format, x, y, linear + ((size_t)y * w + x) * 4u);
    }
    memset(guest, GUEST_SENTINEL, (size_t)s.size_bytes + slack);
    if (ps4_tiling_tile(&s, linear, (size_t)w * 4u, guest) != PS4_TILING_OK) {
        report(name, "ps4_tiling_tile failed");
        return;
    }
    memcpy(snapshot, guest, (size_t)s.size_bytes + slack);
    memset(out, OUT_SENTINEL, (size_t)w * h * 4u);

    rc = ps4_videoout_scanout_to_bgra8(guest, (size_t)s.size_bytes + slack, format,
                                       PS4_VIDEOOUT_TILING_TILE, w, h, w, out, (size_t)w * h * 4u);
    if (rc != PS4_SCANOUT_OK) {
        snprintf(why, sizeof(why), "convert returned %d", rc);
        report(name, why);
    } else if (compare_output(out, w, h, why, sizeof(why))) {
        report(name, why);
    } else if (memcmp(guest, snapshot, (size_t)s.size_bytes + slack) != 0) {
        report(name, "conversion modified guest memory");
    } else {
        report(name, NULL);
    }

    snprintf(name, sizeof(name), "tiled %ux%u format=0x%08x guest one byte short", w, h, format);
    memset(out, OUT_SENTINEL, (size_t)w * h * 4u);
    rc = ps4_videoout_scanout_to_bgra8(guest, (size_t)s.size_bytes - 1u, format,
                                       PS4_VIDEOOUT_TILING_TILE, w, h, w, out, (size_t)w * h * 4u);
    if (rc != PS4_SCANOUT_ERR_BOUNDS) {
        snprintf(why, sizeof(why), "expected BOUNDS, got %d", rc);
        report(name, why);
    } else if (!all_bytes_are(out, (size_t)w * h * 4u, OUT_SENTINEL)) {
        report(name, "output written on the error path");
    } else {
        report(name, NULL);
    }
    free(linear);
    free(guest);
    free(snapshot);
    free(out);
}

static void run_linear(uint32_t w, uint32_t h, uint32_t pitch, uint32_t format) {
    char name[160];
    char why[256];
    size_t guest_bytes = (size_t)pitch * 4u * h;
    uint8_t *guest = malloc(guest_bytes);
    uint8_t *out = malloc((size_t)w * h * 4u);
    uint32_t x;
    uint32_t y;
    int rc;

    snprintf(name, sizeof(name), "linear %ux%u pitch=%u format=0x%08x", w, h, pitch, format);
    if (!guest || !out) {
        report(name, "allocation failed");
        return;
    }
    memset(guest, GUEST_SENTINEL, guest_bytes);
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) guest_pixel(format, x, y, guest + ((size_t)y * pitch + x) * 4u);
    }
    memset(out, OUT_SENTINEL, (size_t)w * h * 4u);
    rc = ps4_videoout_scanout_to_bgra8(guest, guest_bytes, format, PS4_VIDEOOUT_TILING_LINEAR,
                                       w, h, pitch, out, (size_t)w * h * 4u);
    if (rc != PS4_SCANOUT_OK) {
        snprintf(why, sizeof(why), "convert returned %d", rc);
        report(name, why);
    } else if (compare_output(out, w, h, why, sizeof(why))) {
        report(name, why);
    } else {
        report(name, NULL);
    }

    snprintf(name, sizeof(name), "linear %ux%u pitch=%u format=0x%08x guest one byte short", w, h, pitch, format);
    memset(out, OUT_SENTINEL, (size_t)w * h * 4u);
    rc = ps4_videoout_scanout_to_bgra8(guest, guest_bytes - 1u, format, PS4_VIDEOOUT_TILING_LINEAR,
                                       w, h, pitch, out, (size_t)w * h * 4u);
    if (rc != PS4_SCANOUT_ERR_BOUNDS) {
        snprintf(why, sizeof(why), "expected BOUNDS, got %d", rc);
        report(name, why);
    } else if (!all_bytes_are(out, (size_t)w * h * 4u, OUT_SENTINEL)) {
        report(name, "output written on the error path");
    } else {
        report(name, NULL);
    }
    free(guest);
    free(out);
}

static void expect_error(const char *name, const uint8_t *guest, size_t guest_available,
                         uint32_t format, uint32_t tiling, uint32_t w, uint32_t h, uint32_t pitch,
                         uint8_t *out, size_t out_bytes, int want) {
    char why[128];
    int rc;
    memset(out, OUT_SENTINEL, out_bytes);
    rc = ps4_videoout_scanout_to_bgra8(guest, guest_available, format, tiling, w, h, pitch, out, out_bytes);
    if (rc != want) {
        snprintf(why, sizeof(why), "expected %d, got %d", want, rc);
        report(name, why);
    } else if (!all_bytes_are(out, out_bytes, OUT_SENTINEL)) {
        report(name, "output written on the error path");
    } else {
        report(name, NULL);
    }
}

static void run_negative(void) {
    /* 256x64 tiled-size guest so unsupported formats/tilings are rejected before any read. */
    Ps4TiledSurface s;
    uint8_t *guest;
    uint8_t *out;
    size_t out_bytes = 256u * 64u * 4u;
    const uint32_t bad_formats[] = {0x88060000u, 0x88000000u, 0x88740000u, 0xC1060000u, 0x00000000u};
    char name[160];
    size_t i;

    if (ps4_tiling_surface_init(&s, 10, 32, 256, 64, 1) != PS4_TILING_OK) {
        report("negative setup", "surface init failed");
        return;
    }
    guest = calloc((size_t)s.size_bytes, 1);
    out = malloc(out_bytes);
    if (!guest || !out) {
        report("negative setup", "allocation failed");
        return;
    }
    for (i = 0; i < sizeof(bad_formats) / sizeof(bad_formats[0]); ++i) {
        snprintf(name, sizeof(name), "reject format 0x%08x tiled", bad_formats[i]);
        expect_error(name, guest, (size_t)s.size_bytes, bad_formats[i], PS4_VIDEOOUT_TILING_TILE,
                     256, 64, 256, out, out_bytes, PS4_SCANOUT_ERR_FORMAT);
        snprintf(name, sizeof(name), "reject format 0x%08x linear", bad_formats[i]);
        expect_error(name, guest, (size_t)s.size_bytes, bad_formats[i], PS4_VIDEOOUT_TILING_LINEAR,
                     256, 64, 256, out, out_bytes, PS4_SCANOUT_ERR_FORMAT);
    }
    expect_error("reject tilingMode 2", guest, (size_t)s.size_bytes, PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB,
                 2u, 256, 64, 256, out, out_bytes, PS4_SCANOUT_ERR_TILING);
    expect_error("reject tilingMode 0xffffffff", guest, (size_t)s.size_bytes,
                 PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB, 0xffffffffu, 256, 64, 256, out, out_bytes,
                 PS4_SCANOUT_ERR_TILING);
    expect_error("reject width 0", guest, (size_t)s.size_bytes, PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB,
                 PS4_VIDEOOUT_TILING_LINEAR, 0, 64, 256, out, out_bytes, PS4_SCANOUT_ERR_ARG);
    expect_error("reject pitch smaller than width", guest, (size_t)s.size_bytes,
                 PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB, PS4_VIDEOOUT_TILING_LINEAR, 256, 64, 128, out,
                 out_bytes, PS4_SCANOUT_ERR_ARG);
    expect_error("reject NULL guest pointer", NULL, (size_t)s.size_bytes,
                 PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB, PS4_VIDEOOUT_TILING_TILE, 256, 64, 256, out,
                 out_bytes, PS4_SCANOUT_ERR_ARG);
    expect_error("reject output one byte short", guest, (size_t)s.size_bytes,
                 PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB, PS4_VIDEOOUT_TILING_TILE, 256, 64, 256, out,
                 out_bytes - 1u, PS4_SCANOUT_ERR_ARG);
    expect_error("reject tiled geometry with unsupported pitch", guest, (size_t)s.size_bytes,
                 PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB, PS4_VIDEOOUT_TILING_TILE, 100, 64, 100, out,
                 100u * 64u * 4u, PS4_SCANOUT_ERR_TILING);
    free(guest);
    free(out);
}

int main(void) {
    char summary[64];
    run_tiled(3840, 2160, PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB);
    run_tiled(3840, 2160, PS4_VIDEOOUT_FORMAT_A8B8G8R8_SRGB);
    run_tiled(256, 64, PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB);
    run_tiled(256, 64, PS4_VIDEOOUT_FORMAT_A8B8G8R8_SRGB);
    run_linear(3840, 2160, 3840, PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB);
    run_linear(3840, 2160, 3840, PS4_VIDEOOUT_FORMAT_A8B8G8R8_SRGB);
    run_linear(200, 50, 256, PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB);
    run_linear(200, 50, 256, PS4_VIDEOOUT_FORMAT_A8B8G8R8_SRGB);
    run_negative();
    snprintf(summary, sizeof(summary), "SUMMARY pass=%d fail=%d", g_pass, g_fail);
    puts(summary);
    return g_fail == 0 ? 0 : 1;
}
