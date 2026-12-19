// SPDX-License-Identifier: GPL-2.0-only
// Linked against exactly the runtime objects used by the generated entry point.
#include "ps4_direct_mem.h"
#include "ps4_sysmodule.h"
#include <assert.h>
#include <errno.h>

void shim_pthread_sigmask(GuestContext *ctx);

int main(int argc, char **argv) {
    GuestContext *ctx = recomp_init_runtime(128ULL << 20, NULL, 0, NULL);
    assert(ctx && ctx->mem_base == ctx->linux_memory.cpu);
    if (argc == 2 && !strcmp(argv[1], "signal")) {
        shim_pthread_sigmask(ctx);
        return 1; // Linux cannot use the guest scalar signal mask directly.
    }

    static const RecompModuleExport exports[] = {
        {.name = "QgK80Y2Oeuk#A#B", .addr = 0x405000}, {0}
    };
    recomp_module_register("fixture.prx", exports);
    assert(recomp_resolve_symbol("fixture", "fixture_export") == 0x405000);
    assert(!recomp_resolve_symbol("fixture", "fixture_other"));

    uint64_t addr = recomp_vm_alloc(ctx, 2 * GUEST_PAGE_SIZE);
    assert(addr && addr <= ctx->mem_size - 2 * GUEST_PAGE_SIZE);
    uint8_t *alias = ctx->linux_memory.backing + addr;
    memset(alias, 0x7b, 2 * GUEST_PAGE_SIZE);
    assert(!sceKernelMemoryPoolDecommit(ctx, (void *)(uintptr_t)addr, GUEST_PAGE_SIZE, 0));
    assert(sceKernelMemoryPoolDecommit(ctx, (void *)(uintptr_t)UINT64_MAX, GUEST_PAGE_SIZE, 0) == -EINVAL);
    for (size_t i = 0; i < GUEST_PAGE_SIZE; ++i) {
        assert(!ctx->mem_base[addr + i] && alias[GUEST_PAGE_SIZE + i] == 0x7b);
    }
    assert(!recomp_vm_free(ctx, addr, 2 * GUEST_PAGE_SIZE));
    assert(recomp_vm_alloc(ctx, 2 * GUEST_PAGE_SIZE) == addr);
    for (size_t i = 0; i < 2 * GUEST_PAGE_SIZE; ++i) assert(!alias[i] && !ctx->mem_base[addr + i]);
    recomp_free_runtime(ctx);
    puts("PASS symbol lookup, pool decommit and zeroed VM reuse through both views");
}
