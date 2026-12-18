// SPDX-License-Identifier: GPL-2.0-or-later
#include "slice_api.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    SliceFault fault = SLICE_NORMAL;
    if (argc == 2) {
        if (!strcmp(argv[1], "--bad-data")) fault = SLICE_BAD_DATA;
        else if (!strcmp(argv[1], "--unaligned-data")) fault = SLICE_UNALIGNED_DATA;
        else if (!strcmp(argv[1], "--bad-return")) fault = SLICE_BAD_RETURN;
        else if (!strcmp(argv[1], "--step-limit")) fault = SLICE_STEP_LIMIT;
        else { fprintf(stderr, "unknown diagnostic option\n"); return 2; }
    } else if (argc != 1) return 2;
    uint64_t fields[4], initial;
    unsigned count = 0;
    int read;
    while ((read = scanf("%" SCNx64 " %" SCNx64 " %" SCNx64 " %" SCNx64 " %" SCNx64,
                         &fields[0], &fields[1], &fields[2], &fields[3], &initial)) == 5) {
        SliceResult result;
        if (slice_run(fields, initial, fault, &result)) {
            fprintf(stderr, "Slice failed: %s\n", result.error);
            return 2;
        }
        printf("%016" PRIx64 " %016" PRIx64 " %d %d %d %016" PRIx64 " %" PRIu64 "\n",
               result.rax, result.rflags, result.stack_ok, result.memory_ok,
               result.registers_ok, result.visited, result.steps);
        ++count;
    }
    if (read != EOF || count == 0) { fprintf(stderr, "invalid or empty fixture input\n"); return 2; }
    return 0;
}
