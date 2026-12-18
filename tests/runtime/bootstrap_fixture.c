// SPDX-License-Identifier: GPL-2.0-or-later
// Synthetic service boundary fixtures; translated CPU bodies are supplied locally.
#include "recomp_runtime.h"
#include <assert.h>
#include <signal.h>

void fn_0x142e360(GuestContext *ctx);
void fn_0x282490(GuestContext *ctx);
static const uint64_t proc = 0x1000, libc_param = 0x2000;
static const uint64_t replacement = 0x3000, new_replacement = 0x4000;
static unsigned callbacks, requests, maps, registrations, new_setups, traces;
static unsigned allocations, errors;
static bool missing, named, reject, baseline;
recomp_fn_t **g_dispatch_l1[DISPATCH_LEVEL_SIZE];

uint64_t recomp_resolve_symbol(const char *module, const char *symbol) {
  assert(strcmp(module, "libc.prx") == 0);
  if (!strcmp(symbol, "z8GPiQwaAEY"))
    return missing || named ? 0 : 0x142e360;
  if (!strcmp(symbol, "_malloc_init"))
    return missing ? 0 : 0x142e360;
  // A missing _malloc_init must never fall back to C++ setup alone.
  assert(!"unexpected symbol fallback");
  return 0;
}

static void ret(GuestContext *ctx, uint64_t result) {
  ctx->rax = result;
  ctx->rsp += 8;
}
void fn_0x13d0318(GuestContext *ctx) { ret(ctx, ctx->proc_param_addr); }
void fn_0x13d03d8(GuestContext *ctx) {
  assert(ctx->rdi == 0x14afe20);
  assert(MEM_U64(ctx->rdi) == 0x2825f0);
  assert(MEM_U64(ctx->rdi + 8) == 0x282610);
  assert(callbacks == (baseline ? 1 : 0)); // libc registration precedes its init
  registrations++;
  ret(ctx, 0);
}
void fn_0x14009c0(GuestContext *ctx) {
  assert(ctx->rdi == new_replacement);
  assert(registrations == 1 && callbacks == (baseline ? 1 : 0));
  new_setups++;
  ret(ctx, 0);
}
void fn_0x1433d70(GuestContext *ctx) {
  assert(registrations == 1 && new_setups == 1 && callbacks == (baseline ? 1 : 0));
  traces++;
  ret(ctx, 0);
}
void fn_0x13d00c8(GuestContext *ctx) {
  assert(ctx->rdi == 0xa0020010 || ctx->rdi == 0xa0020014);
  errors++;
  ret(ctx, 0);
}
void fn_0x408fe0(GuestContext *ctx) { ret(ctx, 64ULL * 1024 * 1024); }
void fn_0x2958c0(GuestContext *ctx) { ret(ctx, 0); }
void fn_0x408fd0(GuestContext *ctx) {
  requests++;
  assert(ctx->rdi == 0 && ctx->rsi == 64ULL * 1024 * 1024);
  assert(ctx->rdx == 63ULL * 1024 * 1024 && ctx->rcx == 0x200000);
  assert(ctx->r8 == 0);
  if (reject || allocations) {
    ret(ctx, 0x8002000c); // bounded synthetic pool rejects a second reservation
  } else {
    allocations++;
    MEM_U64(ctx->r9) = 0;
    ret(ctx, 0);
  }
}
void fn_0x408ff0(GuestContext *ctx) {
  assert(allocations == 1 && ctx->rsi == 63ULL * 1024 * 1024);
  assert(ctx->rdx == 0x33 && ctx->rcx == 0 && ctx->r8 == 0);
  assert(ctx->r9 == 0x200000);
  maps++;
  MEM_U64(ctx->rdi) = 0x1600000;
  ret(ctx, 0);
}
void fn_0x409020(GuestContext *ctx) {
  assert(maps == 1 && ctx->rsi == 0x1600000);
  assert(ctx->rdx == 63ULL * 1024 * 1024);
  ret(ctx, 0x1000000); // synthetic allocator handle, explicit guest address
}
void fn_0x408070(GuestContext *ctx) { (void)ctx; abort(); }
static void init_callback(GuestContext *ctx) {
  callbacks++;
  fn_0x282490(ctx); // execute the real translated application init
}
static void unused_callback(GuestContext *ctx) { (void)ctx; abort(); }

// Production bootstrap and dispatch registration bodies are inserted by the runner.
#include "bootstrap_runtime.inc"
#include "bootstrap_guest.inc"

int main(int argc, char **argv) {
  assert(argc == 2);
  const char *mode = argv[1];
  GuestContext state = {0};
  GuestContext *ctx = &state;
  ctx->mem_size = 32 * 1024 * 1024;
  ctx->mem_base = calloc(1, ctx->mem_size);
  assert(ctx->mem_base);
  ctx->rsp = 0x1f00000;
  uint64_t initial_rsp = ctx->rsp;
  ctx->rax = 0xfeed;
  ctx->rip = 0xabcdef;
  if (!strncmp(mode, "shim", 4)) {
    MEM_U64(ctx->rsp) = 0x123456;
    if (!strcmp(mode, "shim-overflow")) ctx->rsp = UINT64_MAX - 3;
    recomp_unimplemented_shim(ctx, "fixture_missing_service");
    return 77;
  }
  missing = !strcmp(mode, "missing");
  named = !strcmp(mode, "named");
  reject = !strcmp(mode, "reject");
  baseline = !strcmp(mode, "duplicate");
  MEM_U64(proc) = 0x40;
  MEM_U64(proc + 0x38) = libc_param;
  MEM_U64(libc_param) = 0x90;
  MEM_U64(libc_param + 8) = 0x10000000cULL;
  MEM_U64(libc_param + 0x30) = replacement;
  MEM_U64(libc_param + 0x38) = new_replacement;
  MEM_U64(replacement) = 0x70;
  MEM_U64(replacement + 0x10) = 0x282490;
  for (uint64_t offset = 0x18; offset < 0x70; offset += 8)
    MEM_U64(replacement + offset) = 0x2825f0 + (offset - 0x20) * 4;
  if (!strcmp(mode, "invalid")) MEM_U64(replacement + 0x28) = 0;
  MEM_U64(0x5cf2f8) = 0x5000; // synthetic stack canary location
  MEM_U64(0x5000) = 0x987654;
  MEM_U64(0x14abb60) = 1; // enable the inspected C++ setup path
  recomp_register_fn(0x142e360, fn_0x142e360);
  recomp_register_fn(0x282490, init_callback);
  for (uint64_t offset = 0x18; offset < 0x70; offset += 8)
    recomp_register_fn(MEM_U64(replacement + offset), unused_callback);
  recomp_init_process_param(ctx, proc);
  assert(ctx->proc_param_addr == proc && ctx->rsp == initial_rsp);
  if (baseline) {
    assert(callbacks == 2 && requests == 2 && allocations == 1 && maps == 1);
    assert(errors == 0 && ctx->rax == 1); // libc returns callback failure directly
    puts("PASS: original bootstrap initializes twice; second constrained reservation fails, status=1 ignored");
    return 0;
  }
  assert(callbacks == 1 && requests == 1 && allocations == 1 && maps == 1);
  assert(registrations == 1 && new_setups == 1 && traces == 1 && errors == 0);
  assert(MEM_U64(0x917070) == 0x1000000);
  assert(MEM_U64(0x917078) == 63ULL * 1024 * 1024);
  puts("PASS: libc owns one app init, one reservation/map, heap API/C++/trace precede init, stack balanced");
  return 0;
}
