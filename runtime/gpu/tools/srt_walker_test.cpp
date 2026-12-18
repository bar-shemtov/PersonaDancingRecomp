// SPDX-License-Identifier: GPL-2.0-or-later
// Unit test for the portable SRT walker interpreter (shader_recompiler/ir/passes/srt_walker.cpp):
// hand-written programs over synthetic guest memory with hand-computed expected values,
// including null/unreadable pointers and malformed programs. No game data.
#include <sys/mman.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include "guest_memory.h"
#include "shader_recompiler/ir/passes/srt.h"

using Shader::SrtOp;

namespace {
int g_fail = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);                             \
            ++g_fail;                                                                              \
        }                                                                                          \
    } while (0)

constexpr u64 kWin = 1ull << 32;
u8* g_mem;
u64 g_unreadable_begin = 0, g_unreadable_end = 0;
bool Readable(u64 a, u64 n, void*) {
    return !(a < g_unreadable_end && a + n > g_unreadable_begin);
}
void Put32(u64 a, u32 v) {
    std::memcpy(g_mem + a, &v, 4);
}
void Put64(u64 a, u64 v) {
    std::memcpy(g_mem + a, &v, 8);
}
u32 W(SrtOp op) {
    return static_cast<u32>(op);
}
} // namespace

int main() {
    g_mem = static_cast<u8*>(mmap(nullptr, kWin, PROT_READ | PROT_WRITE,
                                  MAP_ANON | MAP_PRIVATE | MAP_NORESERVE, -1, 0));
    Ps4Gpu::GuestMemoryConfig cfg;
    cfg.guest_base = g_mem;
    cfg.guest_size = kWin;
    cfg.is_readable = Readable;
    Ps4Gpu::InitGuestMemory(cfg);

    // Table at 0x10000 (pointed to by s[2:3], upper bits set as games do: masked to 48 bits).
    // table[0..1] = 0x11, 0x22 ; table[2..3] = pointer to 0x20000 ; table[6] = index 3
    // 0x20000[5] = 0x55 (reached via a dynamic offset flat[16] + 4 = 0x11 + 4... see below)
    Put32(0x10000, 0x11);
    Put32(0x10004, 0x22);
    Put64(0x10008, 0xABCD000000020000ull); // upper 16 bits must be masked off
    Put32(0x10018, 3);
    Put32(0x20000 + 4 * 0x15, 0x5555);
    Put32(0x20000 + 4 * 7, 0x7777);

    std::vector<u32> ud(16, 0);
    ud[2] = 0x10000;
    ud[3] = 0xFFFF0000; // high bits above 48 ignored
    {
        // copies: flat16 = t[0], flat17 = t[1], flat18 = t[6]
        // child at t[2..3]: flat19 = c[flat16 + 4] = c[0x15]; flat20 = c[(flat18 << 1) + 1] = c[7]
        const std::vector<u32> prog = {
            W(SrtOp::PushRoot), 2,
            W(SrtOp::Copy), 16, W(SrtOp::Imm), 0, W(SrtOp::ExprEnd),
            W(SrtOp::Copy), 17, W(SrtOp::Imm), 1, W(SrtOp::ExprEnd),
            W(SrtOp::Copy), 18, W(SrtOp::Imm), 6, W(SrtOp::ExprEnd),
            W(SrtOp::PushPtr), W(SrtOp::Imm), 2, W(SrtOp::ExprEnd),
            W(SrtOp::Copy), 19, W(SrtOp::Flat), 16, W(SrtOp::Imm), 4, W(SrtOp::Add), W(SrtOp::ExprEnd),
            W(SrtOp::Copy), 20, W(SrtOp::Flat), 18, W(SrtOp::Imm), 1, W(SrtOp::Shl), W(SrtOp::Imm), 1,
            W(SrtOp::Add), W(SrtOp::ExprEnd),
            W(SrtOp::Pop), W(SrtOp::Pop), W(SrtOp::End)};
        std::vector<u32> flat(21, 0xDEAD);
        std::memcpy(flat.data(), ud.data(), 64);
        const auto r = Shader::RunSrtWalker(prog, ud.data(), flat.data(), 21);
        CHECK(!r.malformed);
        CHECK(r.faulted_reads == 0);
        CHECK(flat[16] == 0x11);
        CHECK(flat[17] == 0x22);
        CHECK(flat[18] == 3);
        CHECK(flat[19] == 0x5555);
        CHECK(flat[20] == 0x7777);
    }
    {
        // Operators: (0xF0 >> 4) = 0xF ; shift counts use [4:0]: 1 << 33 -> 1 << 1 = 2 ;
        // BFE(0xABCD, 4, 8) = 0xBC ; BFE count 32 -> mask 0 -> 0 ; UMin/UMax ; Sub wraps ; Not
        auto eval = [&](std::vector<u32> expr) {
            std::vector<u32> prog = {W(SrtOp::PushRoot), 2, W(SrtOp::Copy), 16};
            prog.insert(prog.end(), expr.begin(), expr.end());
            prog.push_back(W(SrtOp::ExprEnd));
            prog.push_back(W(SrtOp::Pop));
            prog.push_back(W(SrtOp::End));
            // Read t[expr] where t = identity table at 0x10000 written below.
            std::vector<u32> flat(17, 0);
            std::memcpy(flat.data(), ud.data(), 64);
            const auto r = Shader::RunSrtWalker(prog, ud.data(), flat.data(), 17);
            return std::make_pair(r, flat[16]);
        };
        for (u32 i = 0; i < 0x100; ++i) {
            Put32(0x10000 + 4 * i, 0x1000 + i); // t[i] = 0x1000 + i
        }
        CHECK(eval({W(SrtOp::Imm), 0xF0, W(SrtOp::Imm), 4, W(SrtOp::Shr)}).second == 0x100F);
        CHECK(eval({W(SrtOp::Imm), 1, W(SrtOp::Imm), 33, W(SrtOp::Shl)}).second == 0x1002);
        CHECK(eval({W(SrtOp::Imm), 0xABCD, W(SrtOp::Imm), 4, W(SrtOp::Imm), 8, W(SrtOp::Bfe)}).second ==
              0x1000 + 0xBC);
        CHECK(eval({W(SrtOp::Imm), 0xABCD, W(SrtOp::Imm), 4, W(SrtOp::Imm), 32, W(SrtOp::Bfe)}).second ==
              0x1000);
        CHECK(eval({W(SrtOp::Imm), 9, W(SrtOp::Imm), 7, W(SrtOp::UMin)}).second == 0x1007);
        CHECK(eval({W(SrtOp::Imm), 9, W(SrtOp::Imm), 7, W(SrtOp::UMax)}).second == 0x1009);
        CHECK(eval({W(SrtOp::Imm), 9, W(SrtOp::Imm), 7, W(SrtOp::Sub)}).second == 0x1002);
        CHECK(eval({W(SrtOp::Imm), 3, W(SrtOp::Imm), 5, W(SrtOp::Mul), W(SrtOp::Imm), 0xF, W(SrtOp::And),
                    W(SrtOp::Imm), 0x10, W(SrtOp::Or), W(SrtOp::Imm), 0x1, W(SrtOp::Xor)})
                  .second == 0x1000 + 0x1E); // ((3*5) & 0xF | 0x10) ^ 1 = 0x1E
        // Not: ~0xFFFFFFF0 = 0xF
        CHECK(eval({W(SrtOp::Imm), 0xFFFFFFF0u, W(SrtOp::Not)}).second == 0x100F);
        // Restore the first table words for later cases.
        Put32(0x10000, 0x11);
        Put32(0x10004, 0x22);
        Put64(0x10008, 0xABCD000000020000ull);
    }
    {
        // Null root pointer: copies read zero and are counted as faulted.
        std::vector<u32> ud0(16, 0);
        const std::vector<u32> prog = {W(SrtOp::PushRoot), 4, W(SrtOp::Copy), 16, W(SrtOp::Imm), 0,
                                       W(SrtOp::ExprEnd), W(SrtOp::Pop), W(SrtOp::End)};
        std::vector<u32> flat(17, 0xDEAD);
        const auto r = Shader::RunSrtWalker(prog, ud0.data(), flat.data(), 17);
        CHECK(!r.malformed);
        CHECK(r.faulted_reads == 1);
        CHECK(flat[16] == 0);
    }
    {
        // Unreadable child table: pointer chase lands in a rejected range -> zero + fault count.
        g_unreadable_begin = 0x20000;
        g_unreadable_end = 0x21000;
        const std::vector<u32> prog = {W(SrtOp::PushRoot), 2, W(SrtOp::PushPtr), W(SrtOp::Imm), 2,
                                       W(SrtOp::ExprEnd), W(SrtOp::Copy), 16, W(SrtOp::Imm), 7,
                                       W(SrtOp::ExprEnd), W(SrtOp::Pop), W(SrtOp::Pop), W(SrtOp::End)};
        std::vector<u32> flat(17, 0xDEAD);
        const auto r = Shader::RunSrtWalker(prog, ud.data(), flat.data(), 17);
        CHECK(!r.malformed);
        CHECK(r.faulted_reads == 1);
        CHECK(r.first_fault_addr == 0x20000 + 4 * 7);
        CHECK(flat[16] == 0);
        g_unreadable_begin = g_unreadable_end = 0;
    }
    {
        // Malformed programs are rejected.
        std::vector<u32> flat(17, 0);
        CHECK(Shader::RunSrtWalker({W(SrtOp::Pop), W(SrtOp::End)}, ud.data(), flat.data(), 17).malformed);
        CHECK(Shader::RunSrtWalker({W(SrtOp::PushRoot), 2, W(SrtOp::Copy), 99, W(SrtOp::Imm), 0,
                                    W(SrtOp::ExprEnd), W(SrtOp::Pop), W(SrtOp::End)},
                                   ud.data(), flat.data(), 17)
                  .malformed); // dst out of range
        CHECK(Shader::RunSrtWalker({W(SrtOp::PushRoot), 2}, ud.data(), flat.data(), 17).malformed); // no End
        CHECK(Shader::RunSrtWalker({W(SrtOp::PushRoot), 2, W(SrtOp::End)}, ud.data(), flat.data(), 17)
                  .malformed); // unbalanced
        CHECK(Shader::RunSrtWalker({W(SrtOp::PushRoot), 15, W(SrtOp::Pop), W(SrtOp::End)}, ud.data(),
                                   flat.data(), 17)
                  .malformed); // sgpr pair out of range
        CHECK(Shader::RunSrtWalker({W(SrtOp::PushRoot), 2, W(SrtOp::Copy), 16, W(SrtOp::Add),
                                    W(SrtOp::ExprEnd), W(SrtOp::Pop), W(SrtOp::End)},
                                   ud.data(), flat.data(), 17)
                  .malformed); // stack underflow
        CHECK(Shader::RunSrtWalker({W(SrtOp::PushRoot), 2, W(SrtOp::Copy), 16, W(SrtOp::Flat), 40,
                                    W(SrtOp::ExprEnd), W(SrtOp::Pop), W(SrtOp::End)},
                                   ud.data(), flat.data(), 17)
                  .malformed); // flat index out of range
    }
    std::printf("srt_walker_test: %s (%d failure(s))\n", g_fail ? "FAILED" : "passed", g_fail);
    return g_fail ? 1 : 0;
}
