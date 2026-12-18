// SPDX-License-Identifier: GPL-2.0-or-later
// Development-only SIMD/FP differential runner; never linked into the app.
//
// Built twice from this file:
//  - x86_64 (-DSIMD_DIFF_X86, run under Rosetta 2): executes each original
//    case instruction through x86_trampoline.S and writes one State record per
//    input to stdout.
//  - arm64: runs the lifter-generated C for the same case on the identical,
//    deterministically generated input, reads the x86 record from stdin and
//    compares the complete observable state.
//
// usage: runner FIRST_CASE END_CASE INPUTS
#include <inttypes.h>
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "state.h"

enum {
  CASE_X87 = 1,       // seed a 6-entry x87 stack
  CASE_MXCSR_MEM = 2, // memory operand holds a loadable MXCSR value
  CASE_FCW_MEM = 4,   // memory operand holds a loadable x87 control word
  CASE_X87_DEEP = 8,  // seed 7 x87 entries (case references ST(6))
};

// ---------------------------------------------------------------------------
// Deterministic input generation (integer-only, identical on both archs).

static uint64_t rng;
static uint64_t next64(void) {
  uint64_t z = (rng += 0x9E3779B97F4A7C15ull);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}
static uint32_t below(uint32_t n) { return (uint32_t)(next64() % n); }

static const uint8_t edge8[] = {0x00, 0x01, 0x02, 0x7e, 0x7f, 0x80, 0x81, 0xfe, 0xff};
static const uint16_t edge16[] = {
    0x0000, 0x0001, 0x0002, 0x007f, 0x0080, 0x00ff, 0x0100, 0x0101, 0x7ffe, 0x7fff,
    0x8000, 0x8001, 0xfffe, 0xffff, 0xff80, 0xff7f, 0xff00, 0xff01, 0x4000, 0xc000,
    0x3fff, 0x00fe, 0xfe00, 0x0fff};
static const uint32_t edge32[] = {
    0x00000000, 0x00000001, 0x0000007f, 0x00000080, 0x000000ff, 0x00007fff, 0x00008000,
    0x0000ffff, 0x00010000, 0xffff8000, 0xffff7fff, 0x7ffffffe, 0x7fffffff, 0x80000000,
    0x80000001, 0xfffffffe, 0xffffffff, 0x40000000, 0x00000020, 0x0000001f, 0x00000021,
    0xffff0000, 0x7fff0000, 0x80008000};
static const uint64_t edge64[] = {
    0, 1, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 255, 256,
    0x100000001ull, 0x8000000000000000ull, 0x7fffffffffffffffull, 0xffffffffffffffffull,
    0x00000000ffffffffull, 0x0000000080000000ull, 0xffffffff80000000ull, 0x000000007fffffffull,
    0xfffffffffffffffeull, 0x8000000000000001ull};
static const uint32_t edgef32[] = {
    0x00000000, 0x80000000, 0x3f800000, 0xbf800000, 0x3f000000, 0x3fc00000, 0x40200000,
    0xc0200000, 0x3effffff, 0x3f3fffff, 0x7f800000, 0xff800000, 0x7fc00000, 0xffc00000,
    0x7fa00000, 0xffa00001, 0x00000001, 0x007fffff, 0x00800000, 0x80800000, 0x7f7fffff,
    0xff7fffff, 0x4effffff, 0x4f000000, 0xcf000000, 0xcf000001, 0x5effffff, 0x5f000000,
    0xdf000000, 0x4b000000, 0x4b7fffff, 0xcb000001, 0x477fff00, 0x46fffe00, 0xc7000000,
    0x437f0000, 0x3f7fffff, 0x40400000, 0x40c00000};
static const uint64_t edgef64[] = {
    0x0000000000000000ull, 0x8000000000000000ull, 0x3ff0000000000000ull, 0xbff0000000000000ull,
    0x3fe0000000000000ull, 0x3ff8000000000000ull, 0x4004000000000000ull, 0xc004000000000000ull,
    0x3fdfffffffffffffull, 0x7ff0000000000000ull, 0xfff0000000000000ull, 0x7ff8000000000000ull,
    0xfff8000000000000ull, 0x7ff4000000000000ull, 0xfff4000000000001ull, 0x0000000000000001ull,
    0x000fffffffffffffull, 0x0010000000000000ull, 0x7fefffffffffffffull, 0xffefffffffffffffull,
    0x41dfffffffc00000ull, 0x41dfffffffe00000ull, 0x41e0000000000000ull, 0xc1e0000000000000ull,
    0xc1e0000000100000ull, 0xc1e0000000200000ull, 0x43dfffffffffffffull, 0x43e0000000000000ull,
    0xc3e0000000000000ull, 0x4330000000000000ull, 0x47efffffe0000000ull, 0x47f0000000000000ull,
    0x36a0000000000000ull, 0x3810000000000000ull, 0x400921fb54442d18ull, 0x4059000000000000ull};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static float rand_float(void) {
  // Moderate finite values with fractions, both signs.
  int32_t i = (int32_t)(next64() % 2000001) - 1000000;
  float f = (float)i / (float)(1 + below(1000));
  return f;
}
static double rand_double(void) {
  int64_t i = (int64_t)(next64() % 2000000001ull) - 1000000000;
  return (double)i / (double)(1 + below(100000));
}

// Fill n bytes (n multiple of 8) with one of several lane-typed distributions.
static void fill(uint8_t *p, unsigned n) {
  unsigned kind = below(12);
  for (unsigned off = 0; off < n;) {
    switch (kind) {
    case 0: case 1: { uint64_t v = next64(); memcpy(p + off, &v, 8); off += 8; break; }
    case 2: { uint8_t v = below(4) ? edge8[below(COUNT(edge8))] : (uint8_t)next64(); p[off++] = v; break; }
    case 3: { uint16_t v = below(4) ? edge16[below(COUNT(edge16))] : (uint16_t)next64(); memcpy(p + off, &v, 2); off += 2; break; }
    case 4: { // small signed words: pixels, residuals, saturation boundaries
      int16_t v = (int16_t)((int32_t)below(1201) - 600);
      if (!below(3)) v = (int16_t)((int32_t)below(65) - 32 + (below(2) ? 255 : (below(2) ? 32767 : -32768)));
      memcpy(p + off, &v, 2); off += 2; break; }
    case 5: { uint32_t v = below(4) ? edge32[below(COUNT(edge32))] : (uint32_t)next64(); memcpy(p + off, &v, 4); off += 4; break; }
    case 6: { int32_t v = (int32_t)below(140001) - 70000; memcpy(p + off, &v, 4); off += 4; break; }
    case 7: { uint64_t v = below(3) ? edge64[below(COUNT(edge64))] : next64(); memcpy(p + off, &v, 8); off += 8; break; }
    case 8: { uint32_t v; if (below(2)) v = edgef32[below(COUNT(edgef32))]; else { float f = rand_float(); memcpy(&v, &f, 4); } memcpy(p + off, &v, 4); off += 4; break; }
    case 9: { uint64_t v; if (below(2)) v = edgef64[below(COUNT(edgef64))]; else { double d = rand_double(); memcpy(&v, &d, 8); } memcpy(p + off, &v, 8); off += 8; break; }
    case 10: { uint8_t v = (uint8_t)next64(); p[off++] = v; break; } // pixel bytes
    default: { uint16_t v = (uint16_t)below(256); memcpy(p + off, &v, 2); off += 2; break; } // unpacked pixels
    }
  }
}

// x87 stack seeds avoid signaling NaNs and subnormal doubles: loading those
// with FLD in the oracle trampoline quiets the NaN / raises the denormal flag
// before the case instruction runs, which is harness input distortion.
static double st_value(void) {
  for (;;) {
    uint64_t v;
    if (below(2)) v = edgef64[below(COUNT(edgef64))];
    else { double d = rand_double(); memcpy(&v, &d, 8); }
    uint64_t e = (v >> 52) & 0x7ff, f = v & 0xfffffffffffffull;
    if (e == 0 && f != 0) continue;
    if (e == 0x7ff && f != 0 && !(f >> 51)) continue;
    double d;
    memcpy(&d, &v, 8);
    return d;
  }
}

// Structured blocks first (exhaustive byte pairs, word/dword/float/double edge
// pairs between operand registers of different parity), then mixed random.
static void generate(State *s, unsigned flags, unsigned c, unsigned input) {
  rng = 0x5eed000000000000ull ^ ((uint64_t)c << 32) ^ input;
  memset(s, 0, sizeof(*s));
  for (int r = 0; r < 16; ++r) {
    uint64_t v = below(3) ? edge64[below(COUNT(edge64))] : next64();
    if (!below(4)) v = (uint64_t)(int64_t)(int32_t)edge32[below(COUNT(edge32))];
    s->gpr[r] = v;
  }
  s->gpr[4] = 0;
  s->gpr[15] = MEM_GUEST + MEM_BASE_OFFSET;
  s->rflags = 0x202 | (next64() & 0x8d5);
  s->mxcsr = 0x1f80;
  s->fcw = 0x027f;
  for (int r = 0; r < 16; ++r) fill(s->ymm[r], 32);
  fill(s->mem, MEM_SIZE);

  unsigned block = input;
  if (block < 4096) {
    // Every (a, b) byte pair appears in some lane of registers with odd and even numbers.
    for (int r = 0; r < 16; ++r)
      for (int j = 0; j < 16; ++j) {
        unsigned p = block * 16 + j;
        s->ymm[r][j] = (uint8_t)((r & 1) ? p : (p >> 8));
      }
    for (int j = 0; j < 16; ++j) {
      unsigned p = block * 16 + j;
      s->mem[MEM_BASE_OFFSET + 0x20 + j] = (uint8_t)(p >> 8);
    }
  } else if ((block -= 4096) < 80) {
    for (int r = 0; r < 16; ++r)
      for (int j = 0; j < 16; ++j) {
        unsigned p = block * 16 + j, n = COUNT(edge16);
        uint16_t v = edge16[(r & 1) ? p % n : (p / n) % n];
        memcpy(&s->ymm[r][j * 2], &v, 2);
        if (j < 8 && r == 2) memcpy(&s->mem[MEM_BASE_OFFSET + 0x20 + j * 2], &v, 2);
      }
  } else if ((block -= 80) < 160) {
    for (int r = 0; r < 16; ++r)
      for (int j = 0; j < 8; ++j) {
        unsigned p = block * 8 + j, n = COUNT(edge32);
        uint32_t v = edge32[(r & 1) ? p % n : (p / n) % n];
        memcpy(&s->ymm[r][j * 4], &v, 4);
        if (j < 4 && r == 2) memcpy(&s->mem[MEM_BASE_OFFSET + 0x20 + j * 4], &v, 4);
      }
  } else if ((block -= 160) < 200) {
    for (int r = 0; r < 16; ++r)
      for (int j = 0; j < 8; ++j) {
        unsigned p = block * 8 + j, n = COUNT(edgef32);
        uint32_t v = edgef32[(r & 1) ? p % n : (p / n) % n];
        memcpy(&s->ymm[r][j * 4], &v, 4);
        if (j < 8 && r == 2) memcpy(&s->mem[MEM_BASE_OFFSET + 0x20 + j * 4], &v, 4);
      }
  } else if ((block -= 200) < 330) {
    for (int r = 0; r < 16; ++r)
      for (int j = 0; j < 4; ++j) {
        unsigned p = block * 4 + j, n = COUNT(edgef64);
        uint64_t v = edgef64[(r & 1) ? p % n : (p / n) % n];
        memcpy(&s->ymm[r][j * 8], &v, 8);
        if (r == 2) memcpy(&s->mem[MEM_BASE_OFFSET + 0x20 + j * 8], &v, 8);
      }
  }
  if (flags & CASE_X87) {
    s->x87_depth = (flags & CASE_X87_DEEP) ? 7 : 6;
    for (unsigned i = 0; i < s->x87_depth; ++i) s->st[i] = st_value();
    // Memory operands for x87 loads: mostly meaningful floats/doubles/ints.
    if (below(2)) {
      double d = st_value();
      float f = (float)d;
      if (below(2)) memcpy(&s->mem[MEM_BASE_OFFSET + 0x20], &d, 8);
      else memcpy(&s->mem[MEM_BASE_OFFSET + 0x20], &f, 4);
    }
  }
  if (flags & CASE_MXCSR_MEM) {
    uint32_t v = 0x1f80 | (uint32_t)(next64() & 0xe07f);
    memcpy(&s->mem[MEM_BASE_OFFSET + 0x20], &v, 4);
  }
  if (flags & CASE_FCW_MEM) {
    uint16_t v = (uint16_t)(0x007f | (next64() & 0x0f00));
    memcpy(&s->mem[MEM_BASE_OFFSET + 0x20], &v, 2);
  }
}

static unsigned parse(const char *s) { return (unsigned)strtoul(s, NULL, 0); }

#ifdef SIMD_DIFF_X86
// ---------------------------------------------------------------------------
#ifndef __x86_64__
#error x86 oracle requires x86_64
#endif
#include "x86_cases.inc"
extern void x86_run(State *state, void (*fn)(void));

static sigjmp_buf fault_jmp;
static void on_fault(int sig) { siglongjmp(fault_jmp, sig); }

int main(int argc, char **argv) {
  if (argc != 4) return 2;
  unsigned first = parse(argv[1]), end = parse(argv[2]), inputs = parse(argv[3]);
  if (end > CASE_COUNT || first > end) return 2;
  struct sigaction sa = {0};
  sa.sa_handler = on_fault;
  sa.sa_flags = SA_NODEFER;
  sigaction(SIGILL, &sa, NULL);
  sigaction(SIGSEGV, &sa, NULL);
  sigaction(SIGBUS, &sa, NULL);
  sigaction(SIGFPE, &sa, NULL);
  static State s __attribute__((aligned(64)));
  for (unsigned c = first; c < end; ++c) {
    for (unsigned i = 0; i < inputs; ++i) {
      generate(&s, case_flags[c], c, i);
      s.gpr[15] = (uint64_t)(uintptr_t)(s.mem + MEM_BASE_OFFSET);
      int sig = sigsetjmp(fault_jmp, 1);
      if (sig == 0) {
        x86_run(&s, x86_cases[c]);
        s.pad = 0;
      } else {
        s.pad = (uint32_t)sig;
      }
      s.gpr[15] = MEM_GUEST + MEM_BASE_OFFSET;
      s.gpr[4] = 0;
      if (fwrite(&s, sizeof(s), 1, stdout) != 1) return 3;
    }
  }
  return fflush(stdout) ? 3 : 0;
}

#else
// ---------------------------------------------------------------------------
#include "recomp_context.h"
#include "lifted_cases.inc"

static uint8_t guest_space[MEM_GUEST + MEM_SIZE + 4096];
static GuestContext ctx_storage;

static void to_ctx(GuestContext *ctx, const State *s) {
  memset(ctx, 0, sizeof(*ctx));
  uint64_t *g[16] = {&ctx->rax, &ctx->rcx, &ctx->rdx, &ctx->rbx, &ctx->rsp, &ctx->rbp, &ctx->rsi, &ctx->rdi,
                     &ctx->r8, &ctx->r9, &ctx->r10, &ctx->r11, &ctx->r12, &ctx->r13, &ctx->r14, &ctx->r15};
  for (int i = 0; i < 16; ++i) *g[i] = s->gpr[i];
  ctx->cf = s->rflags & 1; ctx->pf = (s->rflags >> 2) & 1; ctx->af = (s->rflags >> 4) & 1;
  ctx->zf = (s->rflags >> 6) & 1; ctx->sf = (s->rflags >> 7) & 1; ctx->df = (s->rflags >> 10) & 1;
  ctx->of = (s->rflags >> 11) & 1;
  for (int r = 0; r < 16; ++r) {
    memcpy(&ctx->xmm[r], s->ymm[r], 16);
    memcpy(&ctx->ymmh[r], s->ymm[r] + 16, 16);
  }
  ctx->mxcsr = s->mxcsr;
  ctx->fpu_cw = s->fcw;
  ctx->fpu_top = (int)((8 - s->x87_depth) & 7);
  for (unsigned i = 0; i < s->x87_depth; ++i) ctx->fpu_stack[(ctx->fpu_top + i) & 7] = s->st[i];
  ctx->fpu_sw = (uint16_t)(ctx->fpu_top << 11);
  memset(guest_space, 0xcc, sizeof(guest_space));
  memcpy(guest_space + MEM_GUEST, s->mem, MEM_SIZE);
  ctx->mem_base = guest_space;
  ctx->mem_size = sizeof(guest_space);
}

static void from_ctx(State *s, const GuestContext *ctx) {
  const uint64_t *g[16] = {&ctx->rax, &ctx->rcx, &ctx->rdx, &ctx->rbx, &ctx->rsp, &ctx->rbp, &ctx->rsi, &ctx->rdi,
                           &ctx->r8, &ctx->r9, &ctx->r10, &ctx->r11, &ctx->r12, &ctx->r13, &ctx->r14, &ctx->r15};
  for (int i = 0; i < 16; ++i) s->gpr[i] = *g[i];
  s->gpr[4] = 0;
  s->rflags = 0x202 | (uint64_t)(ctx->cf & 1) | ((uint64_t)(ctx->pf & 1) << 2) | ((uint64_t)(ctx->af & 1) << 4) |
              ((uint64_t)(ctx->zf & 1) << 6) | ((uint64_t)(ctx->sf & 1) << 7) | ((uint64_t)(ctx->df & 1) << 10) |
              ((uint64_t)(ctx->of & 1) << 11);
  for (int r = 0; r < 16; ++r) {
    memcpy(s->ymm[r], &ctx->xmm[r], 16);
    memcpy(s->ymm[r] + 16, &ctx->ymmh[r], 16);
  }
  s->mxcsr = ctx->mxcsr;
  s->fcw = ctx->fpu_cw;
  s->fsw = ctx->fpu_sw;
  s->x87_depth = (uint32_t)((8 - ctx->fpu_top) & 7);
  for (unsigned i = 0; i < 8; ++i) s->st[i] = i < s->x87_depth ? ctx->fpu_stack[(ctx->fpu_top + i) & 7] : 0.0;
  memcpy(s->mem, guest_space + MEM_GUEST, MEM_SIZE);
}

static const char *const gpr_names[16] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
                                          "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};

static int is_nan32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return (v & 0x7f800000) == 0x7f800000 && (v & 0x7fffff); }
static int is_nan64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return (v & 0x7ff0000000000000ull) == 0x7ff0000000000000ull && (v & 0xfffffffffffffull); }

// Byte-region diff: returns 1 when it differs; *nan_only stays 1 while every
// differing aligned dword/qword holds a NaN on both sides.
static int region_differs(const uint8_t *e, const uint8_t *a, unsigned n, int *nan_only) {
  int diff = 0;
  for (unsigned off = 0; off < n; off += 4) {
    if (memcmp(e + off, a + off, 4) == 0) continue;
    diff = 1;
    int nan = is_nan32(e + off) && is_nan32(a + off);
    unsigned q = off & ~7u;
    // A double NaN differs in its high dword (sign/quiet bit) or in both; a
    // differing low dword alone under an equal high dword is a float lane.
    if (!nan && q + 8 <= n && is_nan64(e + q) && is_nan64(a + q))
      nan = off != q || memcmp(e + q + 4, a + q + 4, 4) != 0;
    if (!nan) *nan_only = 0;
  }
  return diff;
}

static void hex(const char *label, const uint8_t *p, unsigned n) {
  fprintf(stderr, "      %-10s", label);
  for (unsigned i = n; i > 0; i -= 8) {
    uint64_t v;
    memcpy(&v, p + i - 8, 8);
    fprintf(stderr, " %016" PRIx64, v);
  }
  fputc('\n', stderr);
}

#define RFLAGS_MASK 0xcd5ull  // CF PF AF ZF SF DF OF
#define MXCSR_MASK (~0x3fu)   // sticky exception flags are not modeled

// Returns 0 equal, 1 value mismatch, 2 NaN-encoding-only mismatch.
static int compare(const State *in, const State *e, const State *a, int verbose) {
  int diff = 0, nan_only = 1;
  for (int i = 0; i < 16; ++i)
    if (e->gpr[i] != a->gpr[i]) {
      diff = 1; nan_only = 0;
      if (verbose) fprintf(stderr, "      %-10s in %016" PRIx64 " exp %016" PRIx64 " act %016" PRIx64 "\n",
                           gpr_names[i], in->gpr[i], e->gpr[i], a->gpr[i]);
    }
  if ((e->rflags ^ a->rflags) & RFLAGS_MASK) {
    diff = 1; nan_only = 0;
    if (verbose) fprintf(stderr, "      rflags     in %03" PRIx64 " exp %03" PRIx64 " act %03" PRIx64 " (mask cd5)\n",
                         in->rflags & RFLAGS_MASK, e->rflags & RFLAGS_MASK, a->rflags & RFLAGS_MASK);
  }
  if ((e->mxcsr ^ a->mxcsr) & MXCSR_MASK) {
    diff = 1; nan_only = 0;
    if (verbose) fprintf(stderr, "      mxcsr      in %08x exp %08x act %08x\n", in->mxcsr, e->mxcsr, a->mxcsr);
  }
  if (e->x87_depth != a->x87_depth) {
    diff = 1; nan_only = 0;
    if (verbose) fprintf(stderr, "      x87 depth  in %u exp %u act %u\n", in->x87_depth, e->x87_depth, a->x87_depth);
  } else {
    for (unsigned i = 0; i < e->x87_depth; ++i) {
      // An x87 slot is one double, so a NaN payload that differs only in the
      // low dword is still an encoding-only difference (region_differs treats
      // a lone low dword as a float lane and must not be used here).
      if (memcmp(&e->st[i], &a->st[i], 8)) {
        diff = 1;
        if (!(is_nan64((const uint8_t *)&e->st[i]) && is_nan64((const uint8_t *)&a->st[i]))) nan_only = 0;
        if (verbose) fprintf(stderr, "      st(%u)      exp %.17g (%016" PRIx64 ") act %.17g (%016" PRIx64 ")\n", i,
                             e->st[i], *(const uint64_t *)&e->st[i], a->st[i], *(const uint64_t *)&a->st[i]);
      }
    }
  }
  for (int r = 0; r < 16; ++r)
    if (region_differs(e->ymm[r], a->ymm[r], 32, &nan_only)) {
      diff = 1;
      if (verbose) {
        char label[16];
        snprintf(label, sizeof label, "ymm%d in", r);
        hex(label, in->ymm[r], 32);
        hex("    exp", e->ymm[r], 32);
        hex("    act", a->ymm[r], 32);
      }
    }
  if (region_differs(e->mem, a->mem, MEM_SIZE, &nan_only)) {
    diff = 1;
    if (verbose) {
      for (unsigned off = 0; off < MEM_SIZE; off += 32)
        if (memcmp(e->mem + off, a->mem + off, 32)) {
          char label[24];
          snprintf(label, sizeof label, "mem+%02x in", off);
          hex(label, in->mem + off, 32);
          hex("    exp", e->mem + off, 32);
          hex("    act", a->mem + off, 32);
        }
    }
  }
  if (!diff) return 0;
  return nan_only ? 2 : 1;
}

static void show_inputs(const State *in) {
  // Operand registers used by synthesized cases.
  static const int regs[] = {1, 2, 3, 4, 9, 10, 11, 12};
  for (unsigned k = 0; k < sizeof regs / sizeof regs[0]; ++k) {
    char label[16];
    snprintf(label, sizeof label, "in ymm%d", regs[k]);
    hex(label, in->ymm[regs[k]], 32);
  }
  hex("in mem+a0", in->mem + 0xa0, 32);
  fprintf(stderr, "      in gpr     rcx %016" PRIx64 " rdx %016" PRIx64 " r9 %016" PRIx64 " r11 %016" PRIx64 "\n",
          in->gpr[1], in->gpr[2], in->gpr[9], in->gpr[11]);
  if (in->x87_depth) {
    fprintf(stderr, "      in st     ");
    for (unsigned i = 0; i < in->x87_depth; ++i) fprintf(stderr, " %.17g", in->st[i]);
    fputc('\n', stderr);
  }
}

int main(int argc, char **argv) {
  if (argc != 4 && argc != 5) return 2;
  unsigned first = parse(argv[1]), end = parse(argv[2]), inputs = parse(argv[3]);
  unsigned detail = argc == 5 ? parse(argv[4]) : 3;
  if (end > CASE_COUNT || first > end) return 2;
  static State in, expected, actual;
  int status = 0;
  for (unsigned c = first; c < end; ++c) {
    unsigned mismatches = 0, nan_only = 0, faults = 0, shown = 0;
    for (unsigned i = 0; i < inputs; ++i) {
      if (fread(&expected, sizeof(expected), 1, stdin) != 1) {
        fprintf(stderr, "short x86 stream at case %u input %u\n", c, i);
        return 3;
      }
      generate(&in, case_flags[c], c, i);
      if (expected.pad) { ++faults; continue; }
      if (!lifted_cases[c]) continue;
      to_ctx(&ctx_storage, &in);
      lifted_cases[c](&ctx_storage);
      memcpy(&actual, &in, sizeof(actual));
      from_ctx(&actual, &ctx_storage);
      int r = compare(&in, &expected, &actual, 0);
      if (r == 0) continue;
      if (r == 2) ++nan_only; else ++mismatches;
      if (shown < detail && (r == 1 || shown == 0)) {
        ++shown;
        fprintf(stderr, "case %u input %u %s: %s\n", c, i, r == 2 ? "NAN-ONLY" : "MISMATCH", case_names[c]);
        show_inputs(&in);
        compare(&in, &expected, &actual, 1);
      }
    }
    const char *verdict = !lifted_cases[c] ? "UNLIFTED" : faults == inputs ? "X86-FAULT"
                        : mismatches ? "FAIL" : nan_only ? "NAN-ONLY" : "PASS";
    if (strcmp(verdict, "PASS")) status = 1;
    printf("%u\t%s\t%u\t%u\t%u\t%u\t%s\n", c, verdict, inputs, mismatches, nan_only, faults, case_names[c]);
  }
  return status;
}
#endif
