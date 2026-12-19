// SPDX-License-Identifier: GPL-2.0-only
#include "guest_memory.h"
#include "recomp_runtime.h"

#include <assert.h>

void recomp_init_dispatch_chunk_0(void);

enum { ENTRY = 0x401000, TARGET = 0x500000, DATA = 0x8000, STACK = 0x10000 };

static void check_add(const LinuxGuestMemory *m, uint64_t a, uint64_t b, uint64_t sum,
                      unsigned carry, unsigned overflow, unsigned sign, unsigned zero) {
    GuestContext guest = {.mem_base = m->cpu, .mem_size = m->size, .rsp = STACK,
                          .rdi = DATA, .rsi = b, .rbx = 0xabcd};
    memcpy(m->backing + DATA, &a, sizeof(a));
    m->backing[DATA - 1] = 0x12;
    m->backing[DATA + 8] = 0x34;
    recomp_call_guest(&guest, ENTRY);
    assert(guest.rax == sum && !memcmp(m->backing + DATA, &sum, sizeof(sum)));
    assert(m->backing[DATA - 1] == 0x12 && m->backing[DATA + 8] == 0x34);
    assert(guest.cf == carry && guest.of == overflow && guest.sf == sign && guest.zf == zero);
    assert(guest.rsp == STACK && guest.rbx == 0xabcd && !guest.unwind_frame);
}

int main(int argc, char **argv) {
    LinuxGuestMemory memory = {0};
    assert(!linux_guest_create(&memory, 0x800000));
    recomp_init_dispatch_chunk_0();
    if (argc == 2) {
        GuestContext guest = {.mem_base = memory.cpu, .mem_size = memory.size, .rsp = STACK, .rdx = TARGET};
        if (!strcmp(argv[1], "import")) {
            recomp_register_unresolved(TARGET, "fixture", "fixtureMissing", "libFixture");
            recomp_register_fn(TARGET, shim_unresolved_stub);
        } else {
            assert(!strcmp(argv[1], "dispatch"));
        }
        recomp_call_guest(&guest, ENTRY);
        return 1; // An unsupported call must abort before returning.
    }
    check_add(&memory, 17, 25, 42, 0, 0, 0, 0);
    check_add(&memory, UINT64_MAX, 1, 0, 1, 0, 0, 1);
    check_add(&memory, INT64_MAX, 1, UINT64_C(1) << 63, 0, 1, 1, 0);
    check_add(&memory, UINT64_C(1) << 63, UINT64_C(1) << 63, 0, 1, 1, 0, 1);
    assert(!linux_guest_destroy(&memory));
    puts("PASS translated addition, flags, backing memory, stack and unwind state");
}
