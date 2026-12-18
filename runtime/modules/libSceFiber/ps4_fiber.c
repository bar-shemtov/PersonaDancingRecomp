// SPDX-FileCopyrightText: Copyright 2024-2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ABI definitions adapted from Copyright 2024-2025 shadPS4 Emulator Project.
// ABI evidence: shadPS4 c9018ee9635ee631520c96188c98660c78c1ee53,
// src/core/libraries/fiber/{fiber.h,fiber.cpp,fiber_error.h} (GPL-2.0-or-later).
// Project-owned continuation implementation; no reference assembly is reused.
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "ps4_fiber.h"
#include <stdatomic.h>

// Host continuations. AArch64 hosts (macOS, iOS, the iOS simulator) use the
// statically assembled switch below: iOS has no working getcontext (it fails
// at run time), so ucontext cannot be the Apple implementation. Other hosts,
// and builds with PS4_FIBER_UCONTEXT, keep getcontext/makecontext/swapcontext.
#if defined(__aarch64__) && !defined(PS4_FIBER_UCONTEXT)
#if defined(__arm64e__) || (defined(__has_feature) && __has_feature(ptrauth_calls))
#error "libSceFiber: the host switch does not sign return addresses; arm64e is unsupported"
#endif
// AAPCS64 callee-saved state: x19-x28, x29 (frame pointer), x30 (link
// register), sp and the low halves of v8-v15. x18 is reserved on Apple
// platforms and is never read or written. FPCR/FPSR stay host-thread state,
// as they did with ucontext. Every fiber runs on the host thread that started
// it, so thread-local storage and pthread identity do not change.
typedef struct {
    uint64_t x19_x28[10];
    uint64_t fp, lr, sp, reserved;
    uint64_t d8_d15[8];
} HostContext;
_Static_assert(sizeof(HostContext) == 176, "host continuation layout");
_Static_assert(offsetof(HostContext, fp) == 80 && offsetof(HostContext, sp) == 96 &&
               offsetof(HostContext, d8_d15) == 112, "host continuation offsets");
#define HOST_STR2(x) #x
#define HOST_STR(x) HOST_STR2(x)
#define HOST_SYM(name) HOST_STR(__USER_LABEL_PREFIX__) #name
#ifdef __APPLE__
#define HOST_LOCAL(name) ".private_extern " HOST_SYM(name) "\n"
#else
#define HOST_LOCAL(name) ".hidden " HOST_SYM(name) "\n"
#endif
void ps4_fiber_host_switch(HostContext *from, const HostContext *to);
void ps4_fiber_host_start(void);
__asm__(
    ".text\n"
    ".p2align 2\n"
    ".globl " HOST_SYM(ps4_fiber_host_switch) "\n"
    HOST_LOCAL(ps4_fiber_host_switch)
    HOST_SYM(ps4_fiber_host_switch) ":\n"
    "    stp x19, x20, [x0, #0]\n"
    "    stp x21, x22, [x0, #16]\n"
    "    stp x23, x24, [x0, #32]\n"
    "    stp x25, x26, [x0, #48]\n"
    "    stp x27, x28, [x0, #64]\n"
    "    stp x29, x30, [x0, #80]\n"
    "    mov x9, sp\n"
    "    str x9, [x0, #96]\n"
    "    stp d8, d9, [x0, #112]\n"
    "    stp d10, d11, [x0, #128]\n"
    "    stp d12, d13, [x0, #144]\n"
    "    stp d14, d15, [x0, #160]\n"
    "    ldp x19, x20, [x1, #0]\n"
    "    ldp x21, x22, [x1, #16]\n"
    "    ldp x23, x24, [x1, #32]\n"
    "    ldp x25, x26, [x1, #48]\n"
    "    ldp x27, x28, [x1, #64]\n"
    "    ldp x29, x30, [x1, #80]\n"
    "    ldr x9, [x1, #96]\n"
    "    ldp d8, d9, [x1, #112]\n"
    "    ldp d10, d11, [x1, #128]\n"
    "    ldp d12, d13, [x1, #144]\n"
    "    ldp d14, d15, [x1, #160]\n"
    "    mov sp, x9\n"
    "    ret\n"
    // First activation of a continuation: x19 holds the C entry function.
    // A zero frame pointer and link register end host backtraces here.
    ".p2align 2\n"
    ".globl " HOST_SYM(ps4_fiber_host_start) "\n"
    HOST_LOCAL(ps4_fiber_host_start)
    HOST_SYM(ps4_fiber_host_start) ":\n"
    "    mov x29, #0\n"
    "    mov x30, #0\n"
    "    blr x19\n"
    "    brk #0x1\n");
static bool host_make(HostContext *native, void *stack, size_t size, void (*function)(void)) {
    uintptr_t top = ((uintptr_t)stack + size) & ~(uintptr_t)15;
    memset(native, 0, sizeof(*native));
    native->x19_x28[0] = (uint64_t)(uintptr_t)function;
    native->lr = (uint64_t)(uintptr_t)ps4_fiber_host_start;
    native->sp = top;
    return true;
}
static bool host_switch(HostContext *from, HostContext *to) {
    ps4_fiber_host_switch(from, to);
    return true;
}
#else
#include <ucontext.h>
typedef ucontext_t HostContext;
static bool host_make(HostContext *native, void *stack, size_t size, void (*function)(void)) {
    if (getcontext(native)) return false;
    native->uc_stack.ss_sp = stack;
    native->uc_stack.ss_size = size;
    native->uc_stack.ss_flags = 0;
    native->uc_link = NULL;
    makecontext(native, function, 0);
    return true;
}
static bool host_switch(HostContext *from, HostContext *to) {
    return swapcontext(from, to) == 0;
}
#endif

#define F_NULL 0x80590001u
#define F_ALIGN 0x80590002u
#define F_RANGE 0x80590003u
#define F_INVALID 0x80590004u
#define F_PERMISSION 0x80590005u
#define F_STATE 0x80590006u
#define MAGIC_START 0xdef1649cu
#define MAGIC_END 0xb37592a0u
#define OPT_MAGIC 0xbb40e64du
#define STACK_MAGIC UINT64_C(0x7149f2ca7149f2ca)
#define STACK_FILL UINT64_C(0xdeadbeefdeadbeef)
#define HOST_STACK_SIZE (2u * 1024u * 1024u)

typedef struct {
    uint32_t magic, state;
    uint64_t entry, init_arg, stack, stack_size;
    char name[32];
    uint64_t context;
    uint32_t flags, pad;
    uint64_t context_start, context_end;
    uint32_t magic_end, pad_end;
} FiberObject;
_Static_assert(sizeof(FiberObject) == 112, "guest fiber layout");
_Static_assert(offsetof(FiberObject, magic_end) == 104, "guest fiber signature offset");

typedef struct {
    unsigned char cpu[offsetof(GuestContext, mem_base)];
    UnwindFrame *unwind;
} GuestSave;
typedef struct Fiber Fiber;
struct Fiber {
    Fiber *next;
    uint8_t *memory;
    uint64_t address;
    FiberObject object;
    GuestContext *owner;
    pthread_t host_thread;
    HostContext native;
    GuestSave guest;
    void *mapping;
    size_t mapping_size;
    uint64_t incoming;
    bool started;
};
typedef struct {
    HostContext native;
    GuestSave guest;
    GuestContext *ctx;
    Fiber *current;
    uint64_t returned;
} FiberSession;
static pthread_mutex_t fibers_lock = PTHREAD_MUTEX_INITIALIZER;
static Fiber *fibers;
static _Thread_local FiberSession *session;
static atomic_bool size_check;

static _Noreturn void fail(GuestContext *ctx, const char *reason) {
    fprintf(stderr, "FATAL: libSceFiber: %s (RIP=0x%llx fiber=0x%llx)\n",
            reason, (unsigned long long)ctx->rip,
            (unsigned long long)(session && session->current ? session->current->address : ctx->rdi));
    recomp_dump_guest_context(ctx);
    abort();
}
static bool range(GuestContext *ctx, uint64_t address, uint64_t size) {
    return ctx->mem_base && address && address <= ctx->mem_size && size <= ctx->mem_size - address;
}
static bool output(GuestContext *ctx, uint64_t address) {
    return !address || range(ctx, address, 8);
}
static void write64(GuestContext *ctx, uint64_t address, uint64_t value) {
    if (address) memcpy(ctx->mem_base + address, &value, 8);
}
static uint64_t read64(GuestContext *ctx, uint64_t address) {
    uint64_t value;
    if (!range(ctx, address, 8)) fail(ctx, "invalid guest stack argument");
    memcpy(&value, ctx->mem_base + address, 8);
    return value;
}
static uint64_t stack_arg(GuestContext *ctx, unsigned index) {
    uint64_t delta = 8u * (index + 1u);
    if (ctx->rsp > UINT64_MAX - delta) fail(ctx, "guest stack argument overflow");
    return read64(ctx, ctx->rsp + delta);
}
static void finish(GuestContext *ctx, uint32_t status) {
    ctx->rax = status;
    if (!range(ctx, ctx->rsp, 8)) fail(ctx, "invalid shim return slot");
    ctx->rsp += 8;
}
static void save(GuestContext *ctx, GuestSave *state) {
    memcpy(state->cpu, ctx, sizeof(state->cpu));
    state->unwind = ctx->unwind_frame;
}
static void load(GuestContext *ctx, const GuestSave *state) {
    uint64_t fs = ctx->fs_base, gs = ctx->gs_base;
    memcpy(ctx, state->cpu, sizeof(state->cpu));
    ctx->fs_base = fs;
    ctx->gs_base = gs;
    ctx->unwind_frame = state->unwind;
}
static void publish(Fiber *fiber) {
    memcpy(fiber->memory + fiber->address, &fiber->object, sizeof(fiber->object));
}
static Fiber *find(GuestContext *ctx, uint64_t address) {
    for (Fiber *f = fibers; f; f = f->next)
        if (f->memory == ctx->mem_base && f->address == address) return f;
    return NULL;
}
static uint32_t validate(GuestContext *ctx, uint64_t address, Fiber **result) {
    if (!address) return F_NULL;
    if (address & 7) return F_ALIGN;
    if (!range(ctx, address, sizeof(FiberObject))) return F_INVALID;
    Fiber *f = find(ctx, address);
    if (!f) return F_INVALID;
    FiberObject obj;
    memcpy(&obj, ctx->mem_base + address, sizeof(obj));
    if (obj.magic != MAGIC_START || obj.magic_end != MAGIC_END) return F_INVALID;
    *result = f;
    return 0;
}
static uint32_t context_valid(GuestContext *ctx, uint64_t stack, uint64_t size) {
    if (stack & 15) return F_ALIGN;
    if (size && size < 512) return F_RANGE;
    if ((size & 15) || (!stack != !size)) return F_INVALID;
    if (size && !range(ctx, stack, size)) return F_INVALID;
    return 0;
}
static void set_stack(GuestContext *ctx, Fiber *f, uint64_t stack, uint64_t size) {
    f->object.stack = f->object.context_start = stack;
    f->object.stack_size = size;
    f->object.context_end = stack + size;
    if (stack) {
        write64(ctx, stack, STACK_MAGIC);
        if (f->object.flags & 0x10)
            for (uint64_t i = 8; i < size; i += 8) write64(ctx, stack + i, STACK_FILL);
    }
}
static uint32_t name_copy(GuestContext *ctx, uint64_t address, char name[32]) {
    if (!address) return F_NULL;
    memset(name, 0, 32);
    for (unsigned i = 0; i < 31; ++i) {
        if (!range(ctx, address, 1)) return F_INVALID;
        name[i] = (char)ctx->mem_base[address++];
        if (!name[i]) break;
    }
    return 0;
}
static void initialize(GuestContext *ctx, bool internal) {
    uint64_t address = ctx->rdi, opt = stack_arg(ctx, 0);
    uint32_t flags = internal ? (uint32_t)stack_arg(ctx, 1) : 0;
    uint32_t version = (uint32_t)stack_arg(ctx, internal ? 2 : 1);
    uint32_t error = 0;
    char name[32];
    if (!address || !ctx->rsi || !ctx->rdx) error = F_NULL;
    else if ((address & 7) || (opt & 7)) error = F_ALIGN;
    else if (!range(ctx, address, sizeof(FiberObject))) error = F_INVALID;
    else error = context_valid(ctx, ctx->r8, ctx->r9);
    if (!error) error = name_copy(ctx, ctx->rsi, name);
    if (!error && opt) {
        uint32_t magic = 0;
        if (!range(ctx, opt, 4)) error = F_INVALID;
        else memcpy(&magic, ctx->mem_base + opt, 4);
        if (magic != OPT_MAGIC) error = F_INVALID;
    }
    if (error) { finish(ctx, error); return; }
    if (flags & ~0x111u) fail(ctx, "unsupported internal initialize flags");
    pthread_mutex_lock(&fibers_lock);
    Fiber *old = find(ctx, address);
    if (old && old->object.state != 3) {
        pthread_mutex_unlock(&fibers_lock);
        finish(ctx, F_STATE);
        return;
    }
    if (old) {
        Fiber **link = &fibers;
        while (*link != old) link = &(*link)->next;
        *link = old->next;
        free(old);
    }
    Fiber *f = calloc(1, sizeof(*f));
    if (!f) fail(ctx, "host metadata allocation failed");
    f->address = address;
    f->memory = ctx->mem_base;
    f->object.magic = MAGIC_START;
    f->object.magic_end = MAGIC_END;
    f->object.state = 2;
    f->object.entry = ctx->rdx;
    f->object.init_arg = ctx->rcx;
    f->object.flags = flags | (version >= 0x3500000u ? 0x100u : 0) |
                      (atomic_load(&size_check) ? 0x10u : 0);
    memcpy(f->object.name, name, 32);
    set_stack(ctx, f, ctx->r8, ctx->r9);
    publish(f);
    f->next = fibers;
    fibers = f;
    pthread_mutex_unlock(&fibers_lock);
    finish(ctx, 0);
}
void shim_sceFiberInitialize(GuestContext *ctx) { initialize(ctx, false); }
void shim_sceFiberInitializeWithInternalOptionImpl(GuestContext *ctx) { initialize(ctx, true); }
void shim_sceFiberOptParamInitialize(GuestContext *ctx) {
    uint32_t status = !ctx->rdi ? F_NULL : (ctx->rdi & 7) ? F_ALIGN :
                      !range(ctx, ctx->rdi, 4) ? F_INVALID : 0;
    if (!status) { uint32_t magic = OPT_MAGIC; memcpy(ctx->mem_base + ctx->rdi, &magic, 4); }
    finish(ctx, status);
}
void shim_sceFiberFinalize(GuestContext *ctx) {
    pthread_mutex_lock(&fibers_lock);
    Fiber *f = NULL;
    uint32_t status = validate(ctx, ctx->rdi, &f);
    if (!status && f->object.state != 2) status = F_STATE;
    if (!status && f->owner && (f->owner != ctx || !pthread_equal(f->host_thread, pthread_self())))
        fail(ctx, "cross-thread finalize of suspended continuation unsupported");
    if (!status) {
        f->object.state = 3;
        publish(f);
        if (f->mapping) munmap(f->mapping, f->mapping_size);
        f->mapping = NULL;
        f->owner = NULL;
    }
    pthread_mutex_unlock(&fibers_lock);
    finish(ctx, status);
}
static void check_stack(GuestContext *ctx, Fiber *f) {
    if (read64(ctx, f->object.stack) != STACK_MAGIC) fail(ctx, "guest fiber stack overflow");
    if (ctx->rsp < f->object.stack + 8 || ctx->rsp > f->object.context_end)
        fail(ctx, "guest RSP outside fiber context");
}
static void entry(void) {
    Fiber *f = session->current;
    GuestContext *ctx = session->ctx;
    ctx->rdi = f->object.init_arg;
    ctx->rsi = f->incoming;
    ctx->rsp = f->object.context_end;
    ctx->rbp = 0;
    ctx->unwind_frame = NULL;
    if (f->object.flags & 0x100) {
        ctx->fpu_cw = 0x037f;
        ctx->mxcsr = 0x9fc0;
    }
    recomp_call_guest(ctx, f->object.entry);
    fail(ctx, "fiber entry returned; Orbis entry must yield or switch");
}
static void prepare(GuestContext *ctx, Fiber *f) {
    if (!f->object.stack) fail(ctx, "contextless fiber execution unsupported");
    if (f->owner && (f->owner != ctx || !pthread_equal(f->host_thread, pthread_self())))
        fail(ctx, "cross-thread fiber migration unsupported");
    if (f->started) return;
    f->owner = ctx;
    f->host_thread = pthread_self();
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    f->mapping_size = HOST_STACK_SIZE + page * 2;
    f->mapping = mmap(NULL, f->mapping_size, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (f->mapping == MAP_FAILED) fail(ctx, "host continuation stack allocation failed");
    void *stack = (uint8_t *)f->mapping + page;
    if (mprotect(stack, HOST_STACK_SIZE, PROT_READ | PROT_WRITE)) fail(ctx, "host stack protection failed");
    if (!host_make(&f->native, stack, HOST_STACK_SIZE, entry)) fail(ctx, "host continuation setup failed");
    save(ctx, &f->guest);
    f->started = true;
}
static uint32_t acquire(GuestContext *ctx, uint64_t address, uint64_t stack, uint64_t size, Fiber **result) {
    uint32_t status = validate(ctx, address, result);
    Fiber *f = *result;
    if (!status && f->object.state != 2) status = F_STATE;
    if (!status && (stack || size)) {
        status = context_valid(ctx, stack, size);
        if (!status && f->object.stack) status = F_INVALID;
        if (!status) set_stack(ctx, f, stack, size);
    }
    if (!status) {
        prepare(ctx, f);
        f->object.state = 1;
        publish(f);
    }
    return status;
}
static void run(GuestContext *ctx, bool attach) {
    uint64_t address = ctx->rdi, arg = attach ? ctx->rcx : ctx->rsi;
    uint64_t out = attach ? ctx->r8 : ctx->rdx;
    if (session) { finish(ctx, F_PERMISSION); return; }
    if (!output(ctx, out)) { finish(ctx, F_INVALID); return; }
    Fiber *f = NULL;
    pthread_mutex_lock(&fibers_lock);
    uint32_t status = acquire(ctx, address, attach ? ctx->rsi : 0, attach ? ctx->rdx : 0, &f);
    pthread_mutex_unlock(&fibers_lock);
    if (status) { finish(ctx, status); return; }
    FiberSession local = { .ctx = ctx, .current = f };
    save(ctx, &local.guest);
    session = &local;
    f->incoming = arg;
    load(ctx, &f->guest);
    if (!host_switch(&local.native, &f->native)) fail(ctx, "host switch to fiber failed");
    load(ctx, &local.guest);
    session = NULL;
    write64(ctx, out, local.returned);
    finish(ctx, 0);
}
void shim_sceFiberRun(GuestContext *ctx) { run(ctx, false); }
void shim_sceFiberAttachContextAndRun(GuestContext *ctx) { run(ctx, true); }
static void switch_fiber(GuestContext *ctx, bool attach) {
    if (!session || session->ctx != ctx) { finish(ctx, F_PERMISSION); return; }
    uint64_t out = attach ? ctx->r8 : ctx->rdx;
    uint64_t arg = attach ? ctx->rcx : ctx->rsi;
    if (!output(ctx, out)) { finish(ctx, F_INVALID); return; }
    Fiber *from = session->current, *to = NULL;
    check_stack(ctx, from);
    pthread_mutex_lock(&fibers_lock);
    uint32_t status = acquire(ctx, ctx->rdi, attach ? ctx->rsi : 0, attach ? ctx->rdx : 0, &to);
    if (!status) { from->object.state = 2; publish(from); }
    pthread_mutex_unlock(&fibers_lock);
    if (status) { finish(ctx, status); return; }
    save(ctx, &from->guest);
    to->incoming = arg;
    session->current = to;
    load(ctx, &to->guest);
    if (!host_switch(&from->native, &to->native)) fail(ctx, "host switch between fibers failed");
    write64(ctx, out, from->incoming);
    finish(ctx, 0);
}
void shim_sceFiberSwitch(GuestContext *ctx) { switch_fiber(ctx, false); }
void shim_sceFiberAttachContextAndSwitch(GuestContext *ctx) { switch_fiber(ctx, true); }
void shim_sceFiberReturnToThread(GuestContext *ctx) {
    if (!session || session->ctx != ctx) { finish(ctx, F_PERMISSION); return; }
    uint64_t out = ctx->rsi;
    if (!output(ctx, out)) { finish(ctx, F_INVALID); return; }
    Fiber *f = session->current;
    check_stack(ctx, f);
    session->returned = ctx->rdi;
    save(ctx, &f->guest);
    pthread_mutex_lock(&fibers_lock);
    f->object.state = 2;
    publish(f);
    pthread_mutex_unlock(&fibers_lock);
    if (!host_switch(&f->native, &session->native)) fail(ctx, "host switch to thread failed");
    write64(ctx, out, f->incoming);
    finish(ctx, 0);
}
void shim_sceFiberGetSelf(GuestContext *ctx) {
    uint32_t status = !ctx->rdi ? F_NULL : !range(ctx, ctx->rdi, 8) ? F_INVALID :
                      !session || session->ctx != ctx ? F_PERMISSION : 0;
    if (!status) write64(ctx, ctx->rdi, session->current->address);
    finish(ctx, status);
}
void shim_sceFiberGetThreadFramePointerAddress(GuestContext *ctx) {
    uint32_t status = !ctx->rdi ? F_NULL : !range(ctx, ctx->rdi, 8) ? F_INVALID :
                      !session || session->ctx != ctx ? F_PERMISSION : 0;
    if (!status) {
        uint64_t rbp;
        memcpy(&rbp, session->guest.cpu + offsetof(GuestContext, rbp), 8);
        write64(ctx, ctx->rdi, rbp);
    }
    finish(ctx, status);
}
void shim_sceFiberRename(GuestContext *ctx) {
    pthread_mutex_lock(&fibers_lock);
    Fiber *f = NULL;
    uint32_t status = validate(ctx, ctx->rdi, &f);
    char name[32];
    if (!status) status = name_copy(ctx, ctx->rsi, name);
    if (!status) { memcpy(f->object.name, name, 32); publish(f); }
    pthread_mutex_unlock(&fibers_lock);
    finish(ctx, status);
}
void shim_sceFiberGetInfo(GuestContext *ctx) {
    pthread_mutex_lock(&fibers_lock);
    Fiber *f = NULL;
    uint32_t status = validate(ctx, ctx->rdi, &f);
    if (!status && !ctx->rsi) status = F_NULL;
    if (!status && (ctx->rsi & 7)) status = F_ALIGN;
    if (!status && (!range(ctx, ctx->rsi, 128) || read64(ctx, ctx->rsi) != 128)) status = F_INVALID;
    if (!status) {
        uint64_t out = ctx->rsi;
        write64(ctx, out + 8, f->object.entry);
        write64(ctx, out + 16, f->object.init_arg);
        write64(ctx, out + 24, f->object.stack);
        write64(ctx, out + 32, f->object.stack_size);
        memcpy(ctx->mem_base + out + 40, f->object.name, 32);
        uint64_t margin = UINT64_MAX;
        if ((f->object.flags & 0x10) && f->object.stack) {
            margin = 0;
            if (read64(ctx, f->object.stack) == STACK_MAGIC)
                while (margin + 8 < f->object.stack_size &&
                       read64(ctx, f->object.stack + 8 + margin) == STACK_FILL) margin += 8;
        }
        write64(ctx, out + 72, margin);
    }
    pthread_mutex_unlock(&fibers_lock);
    finish(ctx, status);
}
void shim_sceFiberStartContextSizeCheck(GuestContext *ctx) {
    bool expected = false;
    uint32_t status = (uint32_t)ctx->rdi ? F_INVALID :
        atomic_compare_exchange_strong(&size_check, &expected, true) ? 0 : F_STATE;
    finish(ctx, status);
}
void shim_sceFiberStopContextSizeCheck(GuestContext *ctx) {
    bool expected = true;
    finish(ctx, atomic_compare_exchange_strong(&size_check, &expected, false) ? 0 : F_STATE);
}
