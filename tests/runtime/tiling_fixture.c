// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Synthetic self-check for the PS4 surface tiling math (ps4_gpu_tiling.c).
 *
 * For each configuration "mode:bpe:pitch:height" (or the built-in P3D list):
 *   - bijection: every element slot of the padded surface is hit exactly once;
 *   - round trip: tile(linear) then detile() reproduces a synthetic pattern and
 *     writes every byte of the tiled surface;
 *   - reference agreement: the surface size and every logical (x, y) match
 *     tiling_reference.c (written from shadPS4's tiling.comp, tiling.cpp and tile.h);
 *   - negative paths: unsupported tile modes, bits, fragments and geometry fail
 *     closed with the documented error codes.
 *
 * Only synthetic data is used. Build with tests/runtime/tiling_test.py.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ps4_gpu_tiling.h"

#define TILING_REFERENCE_UNCOVERED UINT64_MAX

/* tiling_reference.c: depth surfaces use tile modes 0-4 there, as in the hardware table. */
uint64_t tiling_reference_offset(uint32_t tile_mode, uint32_t bpp, uint32_t pitch, uint32_t height,
                                 uint32_t x, uint32_t y);
uint64_t tiling_reference_size(uint32_t tile_mode, uint32_t bpp, uint32_t pitch, uint32_t height);

static const char *kDefaultConfigs[] = {
    "10:32:3840:2160", /* P3D main render target / scanout: 8_8_8_8, 2_10_10_10, 10_11_11 */
    "10:32:1920:1080", /* pyramid level, pitch 0x0ef -> 1920 */
    "10:32:1024:768",  /* pyramid level, pitch 0x07f -> 1024 */
    "10:8:512:256",
    "10:16:512:256",
    "10:64:1024:512",
    "14:32:3840:2160",
    "14:8:512:256",
    "14:64:512:256",
    "14:128:512:256",
    "13:32:3840:2160",
    "13:8:256:64",
    "8:32:3840:2160",  /* linear aligned */
    "d0:32:3840:2160", /* P3D depth (DB_Z_INFO 0xa0000003): tile mode 0, 64-byte tile split */
    "d2:32:1024:768",  /* tile mode 2, 256-byte split: no slices */
    "d1:32:1920:1080", /* tile mode 1, 128-byte split */
    "d0:16:512:256",   /* Z16 with a 64-byte split */
    "d4:32:1024:512",  /* tile mode 4, 1 KiB split, 256-byte tile */
};

static long checks = 0;
static long failures = 0;

#define CHECK(cond, ...)                 \
    do {                                 \
        checks++;                        \
        if (!(cond)) {                   \
            failures++;                  \
            fprintf(stderr, __VA_ARGS__); \
            fputc('\n', stderr);         \
        }                                \
    } while (0)

static int parse_config(const char *spec, uint32_t *mode, uint32_t *bpe, uint32_t *pitch, uint32_t *height) {
    unsigned long v[4];
    char *end = NULL;
    const char *p = spec;
    for (int i = 0; i < 4; ++i) {
        v[i] = strtoul(p, &end, 10);
        if (end == p) {
            return -1;
        }
        p = end;
        if (i < 3) {
            if (*p != ':') {
                return -1;
            }
            p++;
        }
    }
    if (*p != '\0') {
        return -1;
    }
    *mode = (uint32_t)v[0];
    *bpe = (uint32_t)v[1];
    *pitch = (uint32_t)v[2];
    *height = (uint32_t)v[3];
    return 0;
}

static uint8_t pattern_byte(uint32_t x, uint32_t y, uint32_t b) {
    uint32_t v = x * 131u + y * 197u + b * 29u + (x ^ y) * 7u + 1u;
    return (uint8_t)(1u + (v % 255u)); /* never zero, so unwritten bytes are detectable */
}

static void check_config(const char *spec) {
    uint32_t mode, bpe, pitch, height;
    Ps4TiledSurface s, p;
    int rc;
    uint32_t elem, ph;
    uint64_t n;
    uint8_t *seen;
    uint8_t *lin = NULL, *tiled = NULL, *back = NULL;
    size_t lin_pitch, back_pitch;
    long mismatches = 0;
    uint64_t reference_compared = 0;
    uint32_t x, y;
    uint64_t i;
    int depth = spec[0] == 'd';
    const char *body = depth ? spec + 1 : spec;

    if (parse_config(body, &mode, &bpe, &pitch, &height) != 0) {
        fprintf(stderr, "bad config '%s' (want mode:bpe:pitch:height)\n", spec);
        failures++;
        return;
    }

    rc = depth ? ps4_tiling_depth_surface_init(&s, mode, bpe, mode, pitch, height)
               : ps4_tiling_surface_init(&s, mode, bpe, pitch, height, 1);
    CHECK(rc == PS4_TILING_OK, "%s: init failed: %s", spec, ps4_tiling_error_string(rc));
    if (rc != PS4_TILING_OK) {
        printf("FAIL config=%s init=%s\n", spec, ps4_tiling_error_string(rc));
        return;
    }
    ph = s.padded_height_elements;
    rc = depth ? ps4_tiling_depth_surface_init(&p, mode, bpe, mode, pitch, ph)
               : ps4_tiling_surface_init(&p, mode, bpe, pitch, ph, 1);
    CHECK(rc == PS4_TILING_OK && p.padded_height_elements == ph, "%s: padded re-init mismatch", spec);

    elem = bpe / 8u;
    n = (uint64_t)pitch * ph;
    CHECK(p.size_bytes == n * elem, "%s: size %llu != %llu", spec, (unsigned long long)p.size_bytes,
          (unsigned long long)(n * elem));

    {
        uint64_t rsz = tiling_reference_size(mode, bpe, pitch, height);
        CHECK(rsz == s.size_bytes, "%s: reference size %llu != impl %llu", spec, (unsigned long long)rsz,
              (unsigned long long)s.size_bytes);
    }

    /* Bijection over the padded surface: every slot is hit exactly once. */
    seen = calloc((size_t)n, 1);
    CHECK(seen != NULL, "out of memory for %s", spec);
    if (seen == NULL) {
        return;
    }
    for (y = 0; y < ph; ++y) {
        for (x = 0; x < pitch; ++x) {
            uint64_t off = ps4_tiling_element_offset(&p, x, y);
            if (off == UINT64_MAX || off % elem != 0 || off + elem > p.size_bytes) {
                CHECK(0, "%s: (%u,%u) offset %llu out of range", spec, x, y, (unsigned long long)off);
                continue;
            }
            CHECK(!seen[off / elem], "%s: (%u,%u) offset %llu collides", spec, x, y, (unsigned long long)off);
            seen[off / elem] = 1;
        }
    }
    for (i = 0; i < n; ++i) {
        if (!seen[i]) {
            CHECK(0, "%s: element slot %llu never addressed", spec, (unsigned long long)i);
            break;
        }
    }
    free(seen);

    /* Reference agreement over the logical surface. */
    for (y = 0; y < height; ++y) {
        for (x = 0; x < pitch; ++x) {
            uint64_t got = ps4_tiling_element_offset(&s, x, y);
            uint64_t ref = tiling_reference_offset(mode, bpe, pitch, height, x, y);
            if (ref == TILING_REFERENCE_UNCOVERED) {
                continue;
            }
            reference_compared++;
            if (ref != got) {
                if (mismatches < 5) {
                    fprintf(stderr, "%s: reference mismatch at (%u,%u): impl %llu reference %llu\n", spec, x, y,
                            (unsigned long long)got, (unsigned long long)ref);
                }
                mismatches++;
            }
        }
    }
    CHECK(mismatches == 0, "%s: %ld reference mismatches", spec, mismatches);
    CHECK(reference_compared == (uint64_t)pitch * height, "%s: reference covered %llu of %llu points", spec,
          (unsigned long long)reference_compared, (unsigned long long)((uint64_t)pitch * height));

    /* Round trip over the padded surface, with a row pitch larger than the image. */
    lin_pitch = (size_t)pitch * elem;
    lin = malloc((size_t)n * elem);
    tiled = calloc((size_t)p.size_bytes, 1);
    back_pitch = lin_pitch + 16;
    back = malloc((size_t)back_pitch * ph);
    if (lin == NULL || tiled == NULL || back == NULL) {
        CHECK(0, "%s: out of memory for round trip", spec);
    } else {
        long zeros = 0;
        long bad = 0;
        for (y = 0; y < ph; ++y) {
            for (x = 0; x < pitch; ++x) {
                uint32_t b;
                for (b = 0; b < elem; ++b) {
                    lin[(size_t)y * lin_pitch + (size_t)x * elem + b] = pattern_byte(x, y, b);
                }
            }
        }
        rc = ps4_tiling_tile(&p, lin, lin_pitch, tiled);
        CHECK(rc == PS4_TILING_OK, "%s: tile rc=%d", spec, rc);
        for (i = 0; i < p.size_bytes; ++i) {
            if (tiled[i] == 0) {
                zeros++;
            }
        }
        CHECK(zeros == 0, "%s: %ld tiled bytes were never written", spec, zeros);
        memset(back, 0, (size_t)back_pitch * ph);
        rc = ps4_tiling_detile(&p, tiled, back, back_pitch);
        CHECK(rc == PS4_TILING_OK, "%s: detile rc=%d", spec, rc);
        for (y = 0; y < ph; ++y) {
            if (memcmp(lin + (size_t)y * lin_pitch, back + (size_t)y * back_pitch, lin_pitch) != 0) {
                bad++;
            }
        }
        CHECK(bad == 0, "%s: round trip differs in %ld rows", spec, bad);
    }
    free(lin);
    free(tiled);
    free(back);

    printf("%s config=%s points=%llu padded_h=%u size=%llu reference_checked=%llu mismatches=%ld\n",
           failures == 0 ? "PASS" : "FAIL", spec, (unsigned long long)((uint64_t)pitch * height), ph,
           (unsigned long long)p.size_bytes, (unsigned long long)reference_compared, mismatches);
}

static void expect_rc(const char *name, int got, int want) {
    CHECK(got == want, "negative %s: rc=%d want %d (%s)", name, got, want, ps4_tiling_error_string(got));
    printf("%s negative %s rc=%d (%s)\n", got == want ? "PASS" : "FAIL", name, got,
           ps4_tiling_error_string(got));
}

static void negative_paths(void) {
    Ps4TiledSurface s;
    static const uint32_t bad_modes[] = {0, 1, 2, 5, 7, 9, 11, 12, 15, 16, 19, 22, 25, 31, 32, 255};
    size_t i;

    for (i = 0; i < sizeof bad_modes / sizeof bad_modes[0]; ++i) {
        char name[32];
        snprintf(name, sizeof name, "tile_mode_%u", bad_modes[i]);
        expect_rc(name, ps4_tiling_surface_init(&s, bad_modes[i], 32, 256, 256, 1), PS4_TILING_ERR_TILE_MODE);
    }
    expect_rc("bits_12", ps4_tiling_surface_init(&s, 10, 12, 3840, 2160, 1), PS4_TILING_ERR_BITS);
    expect_rc("display_128bpp", ps4_tiling_surface_init(&s, 10, 128, 3840, 2160, 1), PS4_TILING_ERR_BITS);
    expect_rc("fragments_2", ps4_tiling_surface_init(&s, 10, 32, 3840, 2160, 2), PS4_TILING_ERR_FRAGMENTS);
    expect_rc("fragments_0", ps4_tiling_surface_init(&s, 10, 32, 3840, 2160, 0), PS4_TILING_ERR_FRAGMENTS);
    expect_rc("macro_pitch_unaligned", ps4_tiling_surface_init(&s, 10, 32, 100, 64, 1), PS4_TILING_ERR_GEOMETRY);
    expect_rc("micro_pitch_unaligned", ps4_tiling_surface_init(&s, 13, 32, 100, 64, 1), PS4_TILING_ERR_GEOMETRY);
    expect_rc("zero_pitch", ps4_tiling_surface_init(&s, 10, 32, 0, 64, 1), PS4_TILING_ERR_ARG);
    expect_rc("oversized_height", ps4_tiling_surface_init(&s, 10, 32, 256, 70000, 1), PS4_TILING_ERR_ARG);
    expect_rc("null_surface", ps4_tiling_surface_init(NULL, 10, 32, 256, 256, 1), PS4_TILING_ERR_ARG);
    /* Depth init: only 2D thin depth modes 0..4 with 16/32 bits and a matching TILE_SPLIT. */
    expect_rc("depth_mode_5", ps4_tiling_depth_surface_init(&s, 5, 32, 5, 256, 256), PS4_TILING_ERR_TILE_MODE);
    expect_rc("depth_mode_6_prt", ps4_tiling_depth_surface_init(&s, 6, 32, 6, 256, 256), PS4_TILING_ERR_TILE_MODE);
    expect_rc("depth_bits_8", ps4_tiling_depth_surface_init(&s, 0, 8, 0, 256, 256), PS4_TILING_ERR_BITS);
    expect_rc("depth_split_mismatch", ps4_tiling_depth_surface_init(&s, 0, 32, 2, 256, 256), PS4_TILING_ERR_TILE_SPLIT);
    expect_rc("depth_pitch_unaligned", ps4_tiling_depth_surface_init(&s, 0, 32, 0, 100, 64), PS4_TILING_ERR_GEOMETRY);

    /* A failed init leaves the surface unusable: every offset is UINT64_MAX. */
    CHECK(ps4_tiling_element_offset(&s, 0, 0) == UINT64_MAX, "failed surface still addresses");
    printf("%s negative failed_surface_fails_closed\n",
           ps4_tiling_element_offset(&s, 0, 0) == UINT64_MAX ? "PASS" : "FAIL");

    /* Out-of-range coordinates on a valid surface. */
    CHECK(ps4_tiling_surface_init(&s, 10, 32, 3840, 2160, 1) == PS4_TILING_OK, "init for range check");
    CHECK(ps4_tiling_element_offset(&s, 3840, 0) == UINT64_MAX, "x == pitch must be rejected");
    CHECK(ps4_tiling_element_offset(&s, 0, 2160) == UINT64_MAX, "y == height must be rejected");
    printf("%s negative out_of_range_coordinates\n",
           ps4_tiling_element_offset(&s, 3840, 0) == UINT64_MAX &&
                   ps4_tiling_element_offset(&s, 0, 2160) == UINT64_MAX
               ? "PASS"
               : "FAIL");
}

int main(int argc, char **argv) {
    size_t i;
    if (argc > 1) {
        for (i = 1; i < (size_t)argc; ++i) {
            check_config(argv[i]);
        }
    } else {
        for (i = 0; i < sizeof kDefaultConfigs / sizeof kDefaultConfigs[0]; ++i) {
            check_config(kDefaultConfigs[i]);
        }
    }
    negative_paths();
    printf("TILING_FIXTURE checks=%ld failures=%ld result=%s\n", checks, failures,
           failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
