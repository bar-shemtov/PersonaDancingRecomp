// SPDX-License-Identifier: GPL-2.0-or-later
// Project-owned synthetic instruction oracle; never linked into the app.
#include <inttypes.h>
#include "recomp_context.h"

enum { ADD, SUB, ADC, SBB, AND, OR, XOR, INC, DEC };
enum { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, OF = 2048 };
static uint64_t cases;

#ifdef INTEGER_FLAGS_ORACLE
#ifndef __x86_64__
#error The original-instruction oracle requires x86_64
#endif
#define BINARY_CASE(id, insn) case id:                                          \
  __asm__ volatile("btq $0, %3\n\t" insn " %2, %0\n\tpushfq\n\tpopq %1"       \
                   : "+&r"(r), "=r"(flags) : "r"(b), "r"(carry)               \
                   : "cc", "memory"); break
#define UNARY_CASE(id, insn) case id:                                           \
  __asm__ volatile("btq $0, %2\n\t" insn " %0\n\tpushfq\n\tpopq %1"           \
                   : "+&r"(r), "=r"(flags) : "r"(carry)                       \
                   : "cc", "memory"); break
#define ORACLE(bits, type, suffix)                                             \
static uint64_t oracle_##bits(unsigned op, type a, type b, uint64_t carry,       \
                              uint64_t *out_flags) {                            \
  type r = a; uint64_t flags;                                                   \
  switch (op) {                                                               \
    BINARY_CASE(ADD, "add" suffix); BINARY_CASE(SUB, "sub" suffix);              \
    BINARY_CASE(ADC, "adc" suffix); BINARY_CASE(SBB, "sbb" suffix);              \
    BINARY_CASE(AND, "and" suffix); BINARY_CASE(OR, "or" suffix);                \
    BINARY_CASE(XOR, "xor" suffix);                                            \
    UNARY_CASE(INC, "inc" suffix); UNARY_CASE(DEC, "dec" suffix);                \
    default: abort();                                                         \
  }                                                                          \
  *out_flags = flags; return r;                                                \
}
ORACLE(8, uint8_t, "b")
ORACLE(16, uint16_t, "w")
ORACLE(32, uint32_t, "l")
ORACLE(64, uint64_t, "q")
#else
#include "integer_flags_lifted.inc"
#define HELPERS(bits, type)                                                    \
static uint64_t helper_##bits(GuestContext *ctx, unsigned op, type a, type b,    \
                              uint8_t carry) {                                 \
  type r;                                                                    \
  switch (op) {                                                               \
  case ADD: r = a + b; set_flags_add_u##bits(ctx, a, b, r); break;               \
  case SUB: r = a - b; set_flags_sub_u##bits(ctx, a, b, r); break;               \
  case ADC: r = a + b + carry; set_flags_adc_u##bits(ctx, a, b, carry, r); break;\
  case SBB: r = a - b - carry; set_flags_sbb_u##bits(ctx, a, b, carry, r); break;\
  case AND: r = a & b; set_flags_logic_u##bits(ctx, r); break;                  \
  case OR: r = a | b; set_flags_logic_u##bits(ctx, r); break;                    \
  case XOR: r = a ^ b; set_flags_logic_u##bits(ctx, r); break;                   \
  case INC: r = a + 1; set_flags_inc_u##bits(ctx, a, r); break;                  \
  case DEC: r = a - 1; set_flags_dec_u##bits(ctx, a, r); break;                  \
  default: abort();                                                          \
  } return r;                                                                \
}
HELPERS(8, uint8_t)
HELPERS(16, uint16_t)
HELPERS(32, uint32_t)
HELPERS(64, uint64_t)
static uint64_t pack(const GuestContext *ctx) {
  return ctx->cf | (ctx->pf << 2) | (ctx->af << 4) | (ctx->zf << 6) |
         (ctx->sf << 7) | (ctx->of << 11);
}
#endif

static void fail(unsigned bits, unsigned op, uint64_t a, uint64_t b,
                 unsigned carry, const char *reason) {
  fprintf(stderr, "FAIL bits=%u op=%u a=%" PRIx64 " b=%" PRIx64
          " carry=%u: %s\n", bits, op, a, b, carry, reason);
  exit(1);
}

// Independent integer model: wide signed/unsigned arithmetic and nibble arithmetic,
// rather than the helpers' bitwise OF/AF formulas. All wide values fit __int128.
static void check(unsigned bits, unsigned op, uint64_t a, uint64_t b, unsigned carry) {
  uint64_t mask = UINT64_MAX >> (64 - bits), sign = UINT64_C(1) << (bits - 1);
  a &= mask; b &= mask;
  __int128 modulus = (__int128)1 << bits;
  __int128 sa = (a & sign) ? (__int128)a - modulus : a;
  __int128 sb = (b & sign) ? (__int128)b - modulus : b;
  __int128 signed_result = 0, wide = 0;
  unsigned cf = 0, af = 0, of = 0;
  unsigned cin = (op == ADC || op == SBB) ? carry : 0;
  if (op == ADD || op == ADC) {
    wide = (__int128)a + b + cin; signed_result = sa + sb + cin;
    cf = wide >= modulus; af = (a & 15) + (b & 15) + cin >= 16;
  } else if (op == SUB || op == SBB) {
    wide = (__int128)a - b - cin; signed_result = sa - sb - cin;
    cf = wide < 0; af = (a & 15) < (b & 15) + cin;
  } else if (op == INC || op == DEC) {
    int delta = op == INC ? 1 : -1;
    wide = (__int128)a + delta; signed_result = sa + delta;
    cf = carry; af = op == INC ? (a & 15) == 15 : (a & 15) == 0;
  } else {
    wide = op == AND ? (a & b) : op == OR ? (a | b) : (a ^ b);
  }
  if (op < AND || op >= INC)
    of = signed_result < -(__int128)sign || signed_result >= (__int128)sign;
  uint64_t expected = (uint64_t)wide & mask;
  unsigned ones = 0;
  for (unsigned i = 0; i < 8; ++i) ones += (expected >> i) & 1;
  uint64_t expected_flags = cf | ((!(ones & 1)) << 2) | (af << 4) |
                            ((expected == 0) << 6) | (!!(expected & sign) << 7) | (of << 11);
  uint64_t defined = CF | PF | AF | ZF | SF | OF;
  if (op >= AND && op <= XOR) defined &= ~AF;
  uint64_t result, flags;
#ifdef INTEGER_FLAGS_ORACLE
  switch (bits) {
  case 8: result = oracle_8(op, a, b, carry, &flags); break;
  case 16: result = oracle_16(op, a, b, carry, &flags); break;
  case 32: result = oracle_32(op, a, b, carry, &flags); break;
  case 64: result = oracle_64(op, a, b, carry, &flags); break;
  default: abort();
  }
#else
  // Both initial AF values and PF values are covered via carry=0/1.
  GuestContext ctx = {0};
  ctx.cf = ctx.pf = ctx.af = ctx.zf = ctx.sf = ctx.of = carry;
  ctx.df = 1; ctx.rcx = UINT64_C(0x123456789abcdef0);
  GuestContext translated = ctx;
  translated.rax = UINT64_C(0xfaceb00c11220000) | a;
  translated.rbx = b;
  uint64_t initial_rax = translated.rax;
  switch (bits) {
  case 8: result = helper_8(&ctx, op, a, b, carry); break;
  case 16: result = helper_16(&ctx, op, a, b, carry); break;
  case 32: result = helper_32(&ctx, op, a, b, carry); break;
  case 64: result = helper_64(&ctx, op, a, b, carry); break;
  default: abort();
  }
  // For 32/64 bits the destination must contain exactly a before lifting.
  if (bits >= 32) translated.rax = initial_rax = a;
  lifted(&translated, bits, op);
  flags = pack(&ctx);
  uint64_t written = bits < 32 ? (initial_rax & ~mask) | result : result;
  if (translated.rax != written || pack(&translated) != flags || translated.rbx != b)
    fail(bits, op, a, b, carry, "executed lifter differs from helper/register contract");
  if (ctx.df != 1 || translated.df != 1 || translated.rcx != ctx.rcx)
    fail(bits, op, a, b, carry, "unaffected state changed");
  if (op >= AND && op <= XOR && (ctx.af != carry || translated.af != carry))
    fail(bits, op, a, b, carry, "undefined logic AF must be retained");
#endif
  if (result != expected || (flags & defined) != (expected_flags & defined)) {
    fprintf(stderr, "result=%" PRIx64 " expected=%" PRIx64 " flags=%" PRIx64
            " expected_flags=%" PRIx64 " mask=%" PRIx64 "\n",
            result, expected, flags, expected_flags, defined);
    fail(bits, op, a, b, carry, "independent arithmetic model mismatch");
  }
  uint64_t record[2] = {result, flags & defined};
  if (fwrite(record, sizeof(record), 1, stdout) != 1) abort();
  ++cases;
}

static uint64_t random_state = UINT64_C(0x13579bdf2468ace0);
static uint64_t random_value(void) {
  random_state ^= random_state << 13;
  random_state ^= random_state >> 7;
  random_state ^= random_state << 17;
  return random_state;
}
int main(void) {
  for (unsigned op = 0; op <= DEC; ++op)
    for (unsigned carry = 0; carry <= 1; ++carry)
      for (unsigned a = 0; a < 256; ++a)
        for (unsigned b = 0; b < (op >= INC ? 1U : 256U); ++b)
          check(8, op, a, b, carry);
  for (unsigned bits = 16; bits <= 64; bits *= 2) {
    uint64_t mask = UINT64_MAX >> (64 - bits), sign = UINT64_C(1) << (bits - 1);
    uint64_t edges[] = {0, 1, 2, 7, 8, 15, 16, 17, 127, 128, 255, 256,
                        sign - 1, sign, sign + 1, mask - 1, mask};
    for (unsigned op = 0; op <= DEC; ++op)
      for (unsigned carry = 0; carry <= 1; ++carry) {
        for (unsigned i = 0; i < sizeof(edges)/sizeof(edges[0]); ++i)
          for (unsigned j = 0; j < sizeof(edges)/sizeof(edges[0]); ++j)
            check(bits, op, edges[i], edges[j], carry);
        for (unsigned i = 0; i < 10000; ++i) {
          uint64_t a = random_value(), b = random_value();
          check(bits, op, a, b, carry);
        }
      }
  }
  fprintf(stderr, "PASS: %" PRIu64 " integer flag cases\n", cases);
  return 0;
}
