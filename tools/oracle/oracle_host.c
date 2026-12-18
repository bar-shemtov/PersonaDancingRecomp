// SPDX-License-Identifier: GPL-2.0-or-later
// Original-byte oracle: development-only, never linked to the native app/runtime.
#include "slice_context.h"
#include "slice_generated.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct OracleResult {
    uint64_t rax, rflags;
    uint8_t stack_ok;
} OracleResult;
extern void oracle_call(const void *base, uint64_t initial, OracleResult *output);

int main(void) {
    uint8_t *memory = malloc(4096);
    if (!memory) return 2;
    uint64_t fields[4], initial;
    unsigned count = 0;
    int read;
    while ((read = scanf("%" SCNx64 " %" SCNx64 " %" SCNx64 " %" SCNx64 " %" SCNx64,
                         &fields[0], &fields[1], &fields[2], &fields[3], &initial)) == 5) {
        memset(memory, 0xa5, 4096);
        for (unsigned index = 0; index < 4; ++index) {
            if (slice_field_offsets[index] > 2048) return 2;
            memcpy(memory + 0x100 + slice_field_offsets[index], &fields[index], 8);
        }
        OracleResult result = {0};
        // Oracle addresses are host pointers under its AMD64 ABI. The AOT wrapper
        // independently uses guest offset 0x100; pointer-valued outputs are absent.
        oracle_call(memory + 0x100, initial, &result);
        printf("%016" PRIx64 " %016" PRIx64 " %u\n", result.rax, result.rflags, result.stack_ok);
        ++count;
    }
    free(memory);
    return read == EOF && count ? 0 : 2;
}
