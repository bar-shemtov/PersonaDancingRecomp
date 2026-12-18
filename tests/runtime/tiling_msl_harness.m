// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Development-only check that the Metal Shading Language copy of the PS4 tiling
 * offset function (ps4_tiling_msl_source) compiles with the Metal compiler and
 * produces the same offsets as the C implementation for every logical element.
 *
 * Build and run through tests/runtime/tiling_test.py, or directly:
 *   clang -fobjc-arc -framework Metal -framework Foundation -I<impl dir> \
 *       tiling_msl_harness.m <impl dir>/ps4_gpu_tiling.c -o tiling_msl_harness
 *   ./tiling_msl_harness 10:32:3840:2160 ...
 */

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ps4_gpu_tiling.h"

_Static_assert(sizeof(Ps4TiledSurface) == 88, "Ps4TiledSurface must match the MSL struct (88 bytes)");
_Static_assert(offsetof(Ps4TiledSurface, size_bytes) == 80, "size_bytes must sit at offset 80 for MSL ulong");

static const char kKernelSource[] =
    "kernel void ps4_tiling_check(constant Ps4TiledSurface &s [[buffer(0)]],\n"
    "                             device ulong *out [[buffer(1)]],\n"
    "                             uint gid [[thread_position_in_grid]]) {\n"
    "    uint x = gid % s.pitch_elements;\n"
    "    uint y = gid / s.pitch_elements;\n"
    "    out[gid] = ps4_tile_element_offset(s, x, y);\n"
    "}\n";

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

int main(int argc, char **argv) {
    @autoreleasepool {
        int failures = 0;
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (device == nil) {
            printf("MSL FAIL no Metal device\n");
            return 2;
        }

        NSString *source = [NSString stringWithFormat:@"%s\n%s", ps4_tiling_msl_source(), kKernelSource];
        NSError *error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:source options:nil error:&error];
        if (library == nil) {
            printf("MSL FAIL compile: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        id<MTLFunction> function = [library newFunctionWithName:@"ps4_tiling_check"];
        id<MTLComputePipelineState> pipeline = [device newComputePipelineStateWithFunction:function error:&error];
        if (pipeline == nil) {
            printf("MSL FAIL pipeline: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        id<MTLCommandQueue> queue = [device newCommandQueue];
        printf("MSL device=%s compiled=ok\n", device.name.UTF8String);

        for (int arg = 1; arg < argc; ++arg) {
            uint32_t mode, bpe, pitch, height;
            Ps4TiledSurface s;
            int rc;
            int depth = argv[arg][0] == 'd';
            if (parse_config(depth ? argv[arg] + 1 : argv[arg], &mode, &bpe, &pitch, &height) != 0) {
                printf("MSL FAIL bad config '%s'\n", argv[arg]);
                failures++;
                continue;
            }
            rc = depth ? ps4_tiling_depth_surface_init(&s, mode, bpe, mode, pitch, height)
                       : ps4_tiling_surface_init(&s, mode, bpe, pitch, height, 1);
            if (rc != PS4_TILING_OK) {
                printf("MSL FAIL config=%s init=%s\n", argv[arg], ps4_tiling_error_string(rc));
                failures++;
                continue;
            }

            uint64_t points = (uint64_t)pitch * height;
            id<MTLBuffer> sbuf = [device newBufferWithBytes:&s length:sizeof s options:MTLResourceStorageModeShared];
            id<MTLBuffer> obuf = [device newBufferWithLength:(NSUInteger)(points * sizeof(uint64_t))
                                                     options:MTLResourceStorageModeShared];
            id<MTLCommandBuffer> cb = [queue commandBuffer];
            id<MTLComputeCommandEncoder> enc = [cb computeCommandEncoder];
            [enc setComputePipelineState:pipeline];
            [enc setBuffer:sbuf offset:0 atIndex:0];
            [enc setBuffer:obuf offset:0 atIndex:1];
            NSUInteger width = pipeline.maxTotalThreadsPerThreadgroup < 256 ? pipeline.maxTotalThreadsPerThreadgroup : 256;
            [enc dispatchThreads:MTLSizeMake((NSUInteger)points, 1, 1)
           threadsPerThreadgroup:MTLSizeMake(width, 1, 1)];
            [enc endEncoding];
            [cb commit];
            [cb waitUntilCompleted];
            if (cb.error != nil) {
                printf("MSL FAIL config=%s gpu error: %s\n", argv[arg], cb.error.localizedDescription.UTF8String);
                failures++;
                continue;
            }

            const uint64_t *gpu = (const uint64_t *)obuf.contents;
            uint64_t mismatches = 0;
            for (uint64_t gid = 0; gid < points; ++gid) {
                uint32_t x = (uint32_t)(gid % pitch);
                uint32_t y = (uint32_t)(gid / pitch);
                uint64_t want = ps4_tiling_element_offset(&s, x, y);
                if (gpu[gid] != want) {
                    if (mismatches < 5) {
                        printf("  mismatch (%u,%u): msl %llu c %llu\n", x, y, (unsigned long long)gpu[gid],
                               (unsigned long long)want);
                    }
                    mismatches++;
                }
            }
            if (mismatches != 0) {
                failures++;
            }
            printf("%s msl config=%s points=%llu mismatches=%llu\n", mismatches == 0 ? "PASS" : "FAIL",
                   argv[arg], (unsigned long long)points, (unsigned long long)mismatches);
        }

        printf("MSL_HARNESS result=%s failures=%d\n", failures == 0 ? "PASS" : "FAIL", failures);
        return failures == 0 ? 0 : 1;
    }
}
