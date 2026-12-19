// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef __linux__
#define _GNU_SOURCE
#endif
#include "ps4_fiber.h"
#if defined(__linux__) && defined(__x86_64__)
#include "guest_memory.h"
#define LINUX_FIBER_FIXTURE 1
#endif
#include <assert.h>
#include <setjmp.h>
#include <signal.h>

recomp_fn_t **g_dispatch_l1[DISPATCH_LEVEL_SIZE];
_Thread_local GuestContext *g_current_ctx;
static recomp_fn_t *level2[DISPATCH_LEVEL_SIZE];
static recomp_fn_t level3[DISPATCH_LEVEL_SIZE];
static pthread_mutex_t guest_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t original_thread;
static unsigned steps;
static const char *mode;

static void invoke(GuestContext *ctx, recomp_fn_t shim) {
    uint64_t before = ctx->rsp;
    ctx->rsp -= 8;
    MEM_U64(ctx->rsp) = 0xabc;
    shim(ctx);
    assert(ctx->rsp == before);
}
static void ok(GuestContext *ctx, recomp_fn_t shim) {
    invoke(ctx, shim);
    assert(ctx->rax == 0);
}
static void yield(GuestContext *ctx, uint64_t value, uint64_t out) {
    ctx->rdi = value; ctx->rsi = out;
    ok(ctx, shim_sceFiberReturnToThread);
}
static void identity(GuestContext *ctx, uint64_t address) {
    assert(pthread_equal(original_thread, pthread_self()));
    assert(g_current_ctx == ctx);
    assert(ctx->thread_id == 123 && ctx->fs_base == 0x8000);
    ctx->rdi = 0x4100;
    ok(ctx, shim_sceFiberGetSelf);
    assert(MEM_U64(0x4100) == address);
    ctx->rdi = 0x4108;
    ok(ctx, shim_sceFiberGetThreadFramePointerAddress);
    assert(MEM_U64(0x4108) == 0xfeed);
}
static void nested_a(GuestContext *ctx) {
    volatile uint64_t host_local = UINT64_C(0xa123456789);
    UnwindFrame frame = { .fn_start = 0x1000 };
    ctx->unwind_frame = &frame;
    ctx->r12 = 0xaaaa;
    ctx->xmm[5].u64[1] = 0xa5a5;
    ctx->cf = 1; ctx->fpu_cw = 0x27f; ctx->mxcsr = 0x1f80;
    ctx->rsp -= 32;
    uint64_t local_guest = ctx->rsp;
    MEM_U64(local_guest) = 0x123456;
    assert(pthread_mutex_lock(&guest_lock) == 0);
    yield(ctx, 21, 0x4000);
    assert(MEM_U64(0x4000) == 22);
    assert(host_local == UINT64_C(0xa123456789));
    assert(ctx->unwind_frame == &frame && ctx->r12 == 0xaaaa);
    assert(ctx->xmm[5].u64[1] == 0xa5a5 && ctx->cf == 1);
    assert(ctx->fpu_cw == 0x27f && ctx->mxcsr == 0x1f80);
    assert(MEM_U64(local_guest) == 0x123456);
    identity(ctx, 0x2000);
    if (!strcmp(mode, "attach-switch")) {
        ctx->rdi = 0x2100; ctx->rsi = 0x20000; ctx->rdx = 0x10000; ctx->rcx = 33; ctx->r8 = 0x4008;
        ok(ctx, shim_sceFiberAttachContextAndSwitch);
    } else {
        ctx->rdi = 0x2100; ctx->rsi = 33; ctx->rdx = 0x4008;
        ok(ctx, shim_sceFiberSwitch);
    }
    assert(MEM_U64(0x4008) == 44 && ctx->r12 == 0xaaaa);
    assert(ctx->unwind_frame == &frame && host_local == UINT64_C(0xa123456789));
    assert(ctx->tls_keys[7] == 777);
    assert(pthread_mutex_unlock(&guest_lock) == 0);
    ++steps;
    yield(ctx, 55, 0x4018);
    assert(MEM_U64(0x4018) == 88);
    ++steps;
    for (;;) yield(ctx, 99, 0);
}
static void callback_a(GuestContext *ctx) {
    if (!strcmp(mode, "returning")) { ctx->rsp += 8; return; }
    assert(ctx->rdi == 0x123 && ctx->rsi == 11);
    assert((ctx->rsp & 15) == 8 && ctx->rsp == 0x1fff8);
    assert(MEM_U64(ctx->rsp) == 0);
    assert(ctx->fpu_cw == 0x37f && ctx->mxcsr == 0x9fc0);
    if (!strcmp(mode, "overflow")) MEM_U64(0x10000) = 0;
    if (!strcmp(mode, "active-finalize")) {
        ctx->rdi = 0x2000;
        invoke(ctx, shim_sceFiberFinalize);
        assert(ctx->rax == 0x80590006u);
    }
    identity(ctx, 0x2000);
    ctx->rdi = 0x2000; ctx->rsi = 0; ctx->rdx = 0;
    invoke(ctx, shim_sceFiberRun); assert(ctx->rax == 0x80590005u);
    invoke(ctx, shim_sceFiberSwitch); assert(ctx->rax == 0x80590006u);
    ++steps;
    nested_a(ctx);
    abort();
}
#if defined(__aarch64__) || defined(LINUX_FIBER_FIXTURE)
uint64_t fixture_callee_saved(void (*function)(void *), void *argument, uint64_t seed);
#if defined(__aarch64__)
// uint64_t fixture_callee_saved(void (*function)(void *), void *argument, uint64_t seed):
// loads seed+1..seed+18 into x19-x28 and d8-d15, calls function(argument) and
// returns how many of the eighteen registers no longer hold their value.
#define FIXTURE_STR2(x) #x
#define FIXTURE_STR(x) FIXTURE_STR2(x)
#define FIXTURE_SYM FIXTURE_STR(__USER_LABEL_PREFIX__) "fixture_callee_saved"
__asm__(
    ".text\n"
    ".p2align 2\n"
    ".globl " FIXTURE_SYM "\n"
    FIXTURE_SYM ":\n"
    "    sub sp, sp, #176\n"
    "    stp x29, x30, [sp, #0]\n"
    "    mov x29, sp\n"
    "    stp x19, x20, [sp, #16]\n"
    "    stp x21, x22, [sp, #32]\n"
    "    stp x23, x24, [sp, #48]\n"
    "    stp x25, x26, [sp, #64]\n"
    "    stp x27, x28, [sp, #80]\n"
    "    stp d8, d9, [sp, #96]\n"
    "    stp d10, d11, [sp, #112]\n"
    "    stp d12, d13, [sp, #128]\n"
    "    stp d14, d15, [sp, #144]\n"
    "    str x2, [sp, #160]\n"
    "    mov x9, x0\n"
    "    mov x0, x1\n"
    "    add x19, x2, #1\n"
    "    add x20, x2, #2\n"
    "    add x21, x2, #3\n"
    "    add x22, x2, #4\n"
    "    add x23, x2, #5\n"
    "    add x24, x2, #6\n"
    "    add x25, x2, #7\n"
    "    add x26, x2, #8\n"
    "    add x27, x2, #9\n"
    "    add x28, x2, #10\n"
    "    add x10, x2, #11\n"
    "    fmov d8, x10\n"
    "    add x10, x2, #12\n"
    "    fmov d9, x10\n"
    "    add x10, x2, #13\n"
    "    fmov d10, x10\n"
    "    add x10, x2, #14\n"
    "    fmov d11, x10\n"
    "    add x10, x2, #15\n"
    "    fmov d12, x10\n"
    "    add x10, x2, #16\n"
    "    fmov d13, x10\n"
    "    add x10, x2, #17\n"
    "    fmov d14, x10\n"
    "    add x10, x2, #18\n"
    "    fmov d15, x10\n"
    "    blr x9\n"
    "    ldr x2, [sp, #160]\n"
    "    mov x0, #0\n"
    "    add x10, x2, #1\n"
    "    cmp x19, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #2\n"
    "    cmp x20, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #3\n"
    "    cmp x21, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #4\n"
    "    cmp x22, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #5\n"
    "    cmp x23, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #6\n"
    "    cmp x24, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #7\n"
    "    cmp x25, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #8\n"
    "    cmp x26, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #9\n"
    "    cmp x27, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #10\n"
    "    cmp x28, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #11\n"
    "    fmov x11, d8\n"
    "    cmp x11, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #12\n"
    "    fmov x11, d9\n"
    "    cmp x11, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #13\n"
    "    fmov x11, d10\n"
    "    cmp x11, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #14\n"
    "    fmov x11, d11\n"
    "    cmp x11, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #15\n"
    "    fmov x11, d12\n"
    "    cmp x11, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #16\n"
    "    fmov x11, d13\n"
    "    cmp x11, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #17\n"
    "    fmov x11, d14\n"
    "    cmp x11, x10\n"
    "    cinc x0, x0, ne\n"
    "    add x10, x2, #18\n"
    "    fmov x11, d15\n"
    "    cmp x11, x10\n"
    "    cinc x0, x0, ne\n"
    "    ldp x19, x20, [sp, #16]\n"
    "    ldp x21, x22, [sp, #32]\n"
    "    ldp x23, x24, [sp, #48]\n"
    "    ldp x25, x26, [sp, #64]\n"
    "    ldp x27, x28, [sp, #80]\n"
    "    ldp d8, d9, [sp, #96]\n"
    "    ldp d10, d11, [sp, #112]\n"
    "    ldp d12, d13, [sp, #128]\n"
    "    ldp d14, d15, [sp, #144]\n"
    "    ldp x29, x30, [sp, #0]\n"
    "    add sp, sp, #176\n"
    "    ret\n");
#endif
static volatile sig_atomic_t host_faults;
static uint8_t *host_fault_page;
static volatile uintptr_t host_fault_sp;
static bool on_thread_stack(uintptr_t address) {
#ifdef __APPLE__
    uintptr_t top = (uintptr_t)pthread_get_stackaddr_np(pthread_self());
    return address <= top && address > top - pthread_get_stacksize_np(pthread_self());
#elif defined(LINUX_FIBER_FIXTURE)
    pthread_attr_t attr;
    void *base;
    size_t size;
    assert(!pthread_getattr_np(pthread_self(), &attr));
    assert(!pthread_attr_getstack(&attr, &base, &size));
    assert(!pthread_attr_destroy(&attr));
    return address >= (uintptr_t)base && address - (uintptr_t)base < size;
#else
    (void)address;
    return false;
#endif
}
static void host_fault(int number, siginfo_t *info, void *context) {
    (void)number; (void)context;
    volatile char marker = 0;
    if ((uint8_t *)info->si_addr < host_fault_page || (uint8_t *)info->si_addr >= host_fault_page + 16384) abort();
    host_fault_sp = (uintptr_t)&marker;
    ++host_faults;
    if (mprotect(host_fault_page, 16384, PROT_READ | PROT_WRITE)) abort();
}
static void host_yield(void *opaque) { yield(opaque, 1, 0); }
static void host_switch(void *opaque) {
    GuestContext *ctx = opaque;
    uint64_t self;
    ctx->rdi = 0x4100; ok(ctx, shim_sceFiberGetSelf);
    self = MEM_U64(0x4100);
    ctx->rdi = self == 0x2000 ? 0x2100 : 0x2000; ctx->rsi = 0; ctx->rdx = 0;
    ok(ctx, shim_sceFiberSwitch);
}
static void host_jump(jmp_buf *target, unsigned depth) {
    volatile char frame[256];
    frame[0] = (char)depth;
    if (depth) host_jump(target, depth - 1);
    else longjmp(*target, 7);
    frame[1] = frame[0];
}
static uint64_t host_depth(unsigned depth) {
    volatile uint64_t frame[128];
    frame[0] = depth;
    uint64_t below = depth ? host_depth(depth - 1) : 0;
    return frame[0] + below;
}
// Host-side contract of the continuation switch: own host stack, 16-byte
// alignment, host callee-saved registers, longjmp inside a fiber, a
// fault handled on the fiber stack and one MiB of usable host stack.
static void callback_host_a(GuestContext *ctx) {
    volatile char marker = 0;
    assert(!on_thread_stack((uintptr_t)&marker));
    assert(((uintptr_t)__builtin_frame_address(0) & 15) == 0);
    identity(ctx, 0x2000);
    assert(fixture_callee_saved(host_yield, ctx, 0x1000) == 0);
    ++steps;
    assert(fixture_callee_saved(host_switch, ctx, 0x2000) == 0);
    ++steps;
    host_switch(ctx);
    jmp_buf target;
    volatile unsigned jumps = 0;
    if (setjmp(target) == 7) jumps = jumps + 1;
    else host_jump(&target, 16);
    assert(jumps == 1 && !on_thread_stack((uintptr_t)&marker));
    host_fault_page = mmap(NULL, 16384, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    assert(host_fault_page != MAP_FAILED);
    struct sigaction action = {0}, old_segv, old_bus;
    action.sa_flags = SA_SIGINFO;
    action.sa_sigaction = host_fault;
    assert(!sigaction(SIGSEGV, &action, &old_segv) && !sigaction(SIGBUS, &action, &old_bus));
    *(volatile uint8_t *)(host_fault_page + 5) = 0x5a;
    assert(!sigaction(SIGSEGV, &old_segv, NULL) && !sigaction(SIGBUS, &old_bus, NULL));
    assert(host_faults == 1 && host_fault_page[5] == 0x5a);
    assert(host_fault_sp && !on_thread_stack(host_fault_sp));
    munmap(host_fault_page, 16384);
    assert(host_depth(1023) == 1023u * 1024u / 2u);
    assert(fixture_callee_saved(host_yield, ctx, 0x3000) == 0);
    ++steps;
    for (;;) yield(ctx, 1, 0);
}
static void callback_host_b(GuestContext *ctx) {
    volatile char marker = 0;
    assert(!on_thread_stack((uintptr_t)&marker));
    identity(ctx, 0x2100);
    assert(fixture_callee_saved(host_switch, ctx, 0x4000) == 0);
    ++steps;
    for (;;) host_switch(ctx);
}
static void run(GuestContext *ctx, uint64_t address, uint64_t arg, uint64_t expected);
static void host_run(void *opaque) { run(opaque, 0x2000, 0, 1); }
#endif
static void callback_b(GuestContext *ctx) {
    volatile uint64_t host_local = 0xbbbb;
    assert(ctx->rdi == 0x456 && ctx->rsi == 33);
    assert(ctx->rsp == 0x2fff8);
    identity(ctx, 0x2100);
    ctx->r12 = 0xbbbb;
    ctx->xmm[5].u64[1] = 0xb5b5;
    ctx->tls_keys[7] = 777;
    ctx->rdi = 0x2000; ctx->rsi = 44; ctx->rdx = 0x4010;
    ok(ctx, shim_sceFiberSwitch);
    assert(MEM_U64(0x4010) == 66);
    assert(ctx->r12 == 0xbbbb && ctx->xmm[5].u64[1] == 0xb5b5);
    assert(host_local == 0xbbbb);
    identity(ctx, 0x2100);
    ++steps;
    for (;;) yield(ctx, 77, 0);
}
static void init(GuestContext *ctx, uint64_t address, uint64_t entry, uint64_t arg, uint64_t stack) {
    ctx->rdi = address; ctx->rsi = 0x3000; ctx->rdx = entry; ctx->rcx = arg;
    ctx->r8 = stack; ctx->r9 = stack ? 0x10000 : 0;
    MEM_U64(ctx->rsp) = 0; // becomes seventh argument after invoke pushes return slot
    MEM_U64(ctx->rsp + 8) = 0x4500000;
    ok(ctx, shim_sceFiberInitialize);
}
static void run(GuestContext *ctx, uint64_t address, uint64_t arg, uint64_t expected) {
    ctx->rdi = address; ctx->rsi = arg; ctx->rdx = 0x4200;
    uint64_t rsp = ctx->rsp, rbp = ctx->rbp, r12 = ctx->r12;
    UnwindFrame *unwind = ctx->unwind_frame;
    ok(ctx, shim_sceFiberRun);
    assert(MEM_U64(0x4200) == expected);
    assert(ctx->rsp == rsp && ctx->rbp == rbp && ctx->r12 == r12);
    assert(ctx->unwind_frame == unwind);
}
static void *migrate(void *opaque) {
    GuestContext *ctx = opaque;
    run(ctx, 0x2000, 22, 0);
    return NULL;
}
static int fixture(int argc, char **argv, GuestContext *ctx) {
    assert(argc == 2);
    mode = argv[1];
    ctx->rsp = 0xf0000; ctx->rbp = 0xfeed; ctx->r12 = 0xdddd;
    ctx->thread_id = 123; ctx->fs_base = 0x8000;
    g_current_ctx = ctx;
    original_thread = pthread_self();
    memcpy(ctx->mem_base + 0x3000, "synthetic fiber", 16);
    g_dispatch_l1[0] = level2; level2[0] = level3;
    level3[0x1000] = callback_a; level3[0x1100] = callback_b;
    if (!strcmp(mode, "host")) {
#if defined(__aarch64__) || defined(LINUX_FIBER_FIXTURE)
        volatile char marker = 0;
        assert(on_thread_stack((uintptr_t)&marker));
        level3[0x1300] = callback_host_a; level3[0x1400] = callback_host_b;
        init(ctx, 0x2000, 0x1300, 0, 0x10000);
        init(ctx, 0x2100, 0x1400, 0, 0x20000);
        // The thread keeps different values in the same registers while the
        // fibers run, so a switch that loses a register cannot pass.
        assert(fixture_callee_saved(host_run, ctx, 0x5000) == 0);
        assert(steps == 0);
        assert(fixture_callee_saved(host_run, ctx, 0x6000) == 0);
        assert(steps == 3);
        assert(fixture_callee_saved(host_run, ctx, 0x7000) == 0);
        assert(steps == 4);
        for (unsigned i = 0; i < 100; ++i) assert(fixture_callee_saved(host_run, ctx, 0x8000 + i) == 0);
        assert(on_thread_stack((uintptr_t)&marker));
        ctx->rdi = 0x2000; ok(ctx, shim_sceFiberFinalize);
        ctx->rdi = 0x2100; ok(ctx, shim_sceFiberFinalize);
        puts("PASS host continuation: own stack, alignment, callee-saved registers, longjmp, fault on fiber stack, 1 MiB depth");
        return 0;
#else
        puts("SKIP host continuation case: not an AArch64 host");
        return 77;
#endif
    }
    if (!strcmp(mode, "invalid")) {
        ctx->rdi = 0; invoke(ctx, shim_sceFiberOptParamInitialize); assert(ctx->rax == 0x80590001u);
        ctx->rdi = 0x3001; invoke(ctx, shim_sceFiberOptParamInitialize); assert(ctx->rax == 0x80590002u);
        ctx->rdi = ctx->mem_size; invoke(ctx, shim_sceFiberOptParamInitialize); assert(ctx->rax == 0x80590004u);
        ctx->rdi = 0x3100; ok(ctx, shim_sceFiberOptParamInitialize); assert(MEM_U32(0x3100) == 0xbb40e64du);
        ctx->rdi = 0x2000; ctx->rsi = 0x3000; ctx->rdx = 0x1000; ctx->r8 = 0x10001; ctx->r9 = 512;
        invoke(ctx, shim_sceFiberInitialize); assert(ctx->rax == 0x80590002u);
        ctx->r8 = 0x10000; ctx->r9 = 256;
        invoke(ctx, shim_sceFiberInitialize); assert(ctx->rax == 0x80590003u);
        ctx->r9 = 513; invoke(ctx, shim_sceFiberInitialize); assert(ctx->rax == 0x80590004u);
        ctx->r8 = 0; ctx->r9 = 512; invoke(ctx, shim_sceFiberInitialize); assert(ctx->rax == 0x80590004u);
        ctx->rdi = 0x4100; invoke(ctx, shim_sceFiberGetSelf); assert(ctx->rax == 0x80590005u);
        invoke(ctx, shim_sceFiberReturnToThread); assert(ctx->rax == 0x80590005u);
        ctx->rdi = 0x2000; invoke(ctx, shim_sceFiberRun); assert(ctx->rax == 0x80590004u);
        ctx->rdi = 0x2200; ctx->rsi = 0x3000; ctx->rdx = 0x1000;
        ctx->rcx = 0x789; ctx->r8 = 0x30000; ctx->r9 = 512;
        MEM_U64(ctx->rsp) = 0x3108; MEM_U64(ctx->rsp + 8) = 0;
        invoke(ctx, shim_sceFiberInitialize); assert(ctx->rax == 0x80590004u);
        MEM_U64(ctx->rsp) = 0x3100;
        ok(ctx, shim_sceFiberInitialize);
        assert(MEM_U32(0x2250) == 0); // flags: old SDK, context check disabled
        assert(MEM_U64(0x2210) == 0x789 && MEM_U64(0x30000) == UINT64_C(0x7149f2ca7149f2ca));
        ctx->rdi = 0x2200; ok(ctx, shim_sceFiberFinalize);
        ctx->rdi = 0x2200; ctx->rsi = 0x3000; ctx->rdx = 0x1000;
        MEM_U64(ctx->rsp) = 0x3100; MEM_U64(ctx->rsp + 8) = 0x10; MEM_U64(ctx->rsp + 16) = 0x3500000;
        ok(ctx, shim_sceFiberInitializeWithInternalOptionImpl);
        assert(MEM_U32(0x2250) == 0x110 && MEM_U64(0x30008) == UINT64_C(0xdeadbeefdeadbeef));
        ctx->rdi = 0x2200; ok(ctx, shim_sceFiberFinalize);
        puts("PASS invalid inputs and outside-fiber permissions");
        return 0;
    }
    ctx->rdi = 0; ok(ctx, shim_sceFiberStartContextSizeCheck);
    init(ctx, 0x2000, !strcmp(mode, "missing") ? 0x1200 : 0x1000, 0x123,
         !strcmp(mode, "contextless") || !strcmp(mode, "attach") ? 0 : 0x10000);
    init(ctx, 0x2100, 0x1100, 0x456, !strcmp(mode, "attach-switch") ? 0 : 0x20000);
    ok(ctx, shim_sceFiberStopContextSizeCheck);
    assert(MEM_U32(0x2000) == 0xdef1649cu && MEM_U32(0x2004) == 2);
    ctx->rdi = 0x2000; ctx->rsi = 0x4300; MEM_U64(0x4300) = 128;
    ok(ctx, shim_sceFiberGetInfo);
    assert(MEM_U64(0x4308) == 0x1000 || !strcmp(mode, "missing"));
    if (!strcmp(mode, "attach")) {
        ctx->rdi = 0x2000; ctx->rsi = 0x10000; ctx->rdx = 0x10000; ctx->rcx = 11; ctx->r8 = 0x4200;
        ok(ctx, shim_sceFiberAttachContextAndRun);
        assert(MEM_U64(0x4200) == 21);
    } else run(ctx, 0x2000, 11, 21);
    if (!strcmp(mode, "migration")) {
        pthread_t thread;
        assert(!pthread_create(&thread, NULL, migrate, ctx));
        pthread_join(thread, NULL);
        abort();
    }
    run(ctx, 0x2000, 22, 55);
    run(ctx, 0x2100, 66, 77);
    run(ctx, 0x2000, 88, 99);
    for (unsigned i = 0; i < 1000; ++i) run(ctx, 0x2000, i, 99);
    assert(steps == 4);
    assert(ctx->tls_keys[7] == 777);
    ctx->rdi = 0x2000; ok(ctx, shim_sceFiberFinalize);
    assert(MEM_U32(0x2004) == 3);
    ctx->rdi = 0x2000; invoke(ctx, shim_sceFiberRun); assert(ctx->rax == 0x80590006u);
    invoke(ctx, shim_sceFiberFinalize); assert(ctx->rax == 0x80590006u);
    ctx->rdi = 0x2100; ok(ctx, shim_sceFiberFinalize);
    puts("PASS callback/yield/resume/switch: native frames, guest registers/stack/memory, thread TLS and lock ownership");
    return 0;
}
int main(int argc, char **argv) {
    GuestContext ctx = {.mem_size = 0x100000};
#ifdef LINUX_FIBER_FIXTURE
    LinuxGuestMemory memory = {0};
    assert(!linux_guest_create(&memory, ctx.mem_size));
    ctx.mem_base = memory.cpu;
#else
    ctx.mem_base = calloc(1, ctx.mem_size);
    assert(ctx.mem_base);
#endif
    int result = fixture(argc, argv, &ctx);
#ifdef LINUX_FIBER_FIXTURE
    assert(!memcmp(memory.cpu, memory.backing, memory.size));
    assert(!linux_guest_destroy(&memory));
#else
    free(ctx.mem_base);
#endif
    return result;
}
