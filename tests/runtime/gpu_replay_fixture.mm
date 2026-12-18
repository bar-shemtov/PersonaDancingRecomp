// SPDX-License-Identifier: GPL-2.0-or-later
// Synthetic capture source for gpu_replay_test.py. No game bytes: hand-encoded GFX7 shaders and PM4.
//
// Runs two "flips" through the production command processor with PS4_GPU_REPLAY_CAPTURE armed:
//   flip 1: one submission with a compute dispatch (64 lanes store 0x1234abcd through a V# into window B)
//           and a RECTLIST draw whose PS exports (0, 1, 0, 1) into a 256x128 COLOR_8_8_8_8 ALT target
//           (tile mode 10) in window B;
//   flip 2: the CPU rewrites the PS to export (1, 0, 0, 1) (a delta the capture must record) and
//           submits the same draw again, with a blend that keeps 1 * src + 0 * dst.
// Each flip detiles the target as a 256x128 scanout through ps4_gnm_scanout_detile and checks the
// presented BGRA bytes against the independently known colour before handing them to the capture.
#include "ps4_gnm_metal.h"
#include "ps4_gpu_replay.h"

#include <sys/mman.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

constexpr uint64_t kTarget = 0x1000100000ull;  // window B
constexpr uint64_t kOut = 0x1000200000ull;     // compute output, window B
constexpr uint32_t kVsAddr = 0x6000, kPsAddr = 0x6100, kCsAddr = 0x6200, kDcb = 0x10000;
constexpr uint32_t kEndpgm = 0xBF810000u;

uint32_t pm4(uint32_t opcode, uint32_t body_dw) { return 0xc0000000u | ((body_dw - 1) << 16) | (opcode << 8); }
uint32_t vMovInline(uint32_t vdst, uint32_t code) { return 0x7E000000u | (vdst << 17) | (1u << 9) | code; }
uint32_t vop1(uint32_t vdst, uint32_t op, uint32_t src0) { return 0x7E000000u | (vdst << 17) | (op << 9) | src0; }
uint32_t vop2(uint32_t op, uint32_t vdst, uint32_t vsrc1, uint32_t src0) {
    return (op << 25) | (vdst << 17) | (vsrc1 << 9) | src0;
}
void Exp(uint32_t en, uint32_t target, const uint32_t src[4], uint32_t *w0, uint32_t *w1) {
    *w0 = 0xF8000000u | en | (target << 4) | 0x800u | 0x1000u;
    *w1 = src[0] | (src[1] << 8) | (src[2] << 16) | (src[3] << 24);
}
uint32_t Regs(uint32_t *w, uint32_t n, uint32_t opcode, uint32_t reg, uint32_t count, const uint32_t *vals) {
    w[n++] = pm4(opcode, 1 + count);
    w[n++] = reg;
    for (uint32_t i = 0; i < count; ++i) w[n++] = vals[i];
    return n;
}

// PS exporting (r, g, 0, 1) as inline constants (128 = 0.0, 242 = 1.0).
void WritePs(uint8_t *mem, bool red) {
    uint32_t *ps = reinterpret_cast<uint32_t *>(mem + kPsAddr);
    uint32_t p = 0, w0, w1;
    ps[p++] = vMovInline(4, red ? 242 : 128);
    ps[p++] = vMovInline(5, red ? 128 : 242);
    ps[p++] = vMovInline(6, 128);
    ps[p++] = vMovInline(7, 242);
    const uint32_t src[4] = {4, 5, 6, 7};
    Exp(0xF, 0, src, &w0, &w1);
    ps[p++] = w0;
    ps[p++] = w1;
    ps[p++] = kEndpgm;
}

uint32_t BuildDcb(uint8_t *mem, uint32_t blend) {
    uint32_t *vs = reinterpret_cast<uint32_t *>(mem + kVsAddr);
    uint32_t m = 0, w0, w1;
    vs[m++] = vop1(4, 6, 256 + 0);                          // v4 = float(vid)
    vs[m++] = vop2(3, 5, 4, 255); vs[m++] = 0xBF800000u;   // v5 = v4 - 1
    vs[m++] = vop2(8, 6, 5, 256 + 4);                      // v6 = v4 * v5
    vs[m++] = vop2(3, 7, 6, 255); vs[m++] = 0xBF800000u;   // x = v6 - 1
    vs[m++] = vop2(3, 8, 4, 255); vs[m++] = 0xC0000000u;   // v8 = v4 - 2
    vs[m++] = vop2(8, 9, 8, 256 + 4);                      // v9 = v4 * v8
    vs[m++] = vop2(8, 10, 9, 255); vs[m++] = 0xC0000000u;  // v10 = -2 * v9
    vs[m++] = vop2(3, 11, 10, 255); vs[m++] = 0xBF800000u; // y = v10 - 1
    vs[m++] = vop1(12, 1, 255); vs[m++] = 0x3F000000u;     // z = 0.5
    vs[m++] = vMovInline(13, 242);                         // w = 1
    const uint32_t pos[4] = {7, 11, 12, 13};
    Exp(0xF, 12, pos, &w0, &w1);
    vs[m++] = w0;
    vs[m++] = w1;
    vs[m++] = kEndpgm;
    // Compute: v_mov_b32 v1, s4 ; buffer_store_dword v1, v0, s[0:3], 0 idxen ; s_endpgm.
    uint32_t *cs = reinterpret_cast<uint32_t *>(mem + kCsAddr);
    cs[0] = (0x3Fu << 25) | (1u << 17) | (1u << 9) | 4u;
    cs[1] = (0x38u << 26) | (28u << 18) | (1u << 13);
    cs[2] = (128u << 24) | (0u << 16) | (1u << 8) | 0u;
    cs[3] = kEndpgm;

    uint32_t *w = reinterpret_cast<uint32_t *>(mem + kDcb);
    uint32_t n = 0;
    const uint32_t vdesc[4] = {uint32_t(kOut), uint32_t(kOut >> 32) | (4u << 16), 64u, 0u};
    w[n++] = pm4(0x76, 3); w[n++] = 0x20c; w[n++] = kCsAddr >> 8; w[n++] = 0;
    w[n++] = pm4(0x76, 3); w[n++] = 0x212; w[n++] = 0; w[n++] = 5u << 1;
    w[n++] = pm4(0x76, 4); w[n++] = 0x207; w[n++] = 64; w[n++] = 1; w[n++] = 1;
    w[n++] = pm4(0x76, 6); w[n++] = 0x240;
    for (uint32_t v : vdesc) w[n++] = v;
    w[n++] = 0x1234abcdu;
    w[n++] = pm4(0x15, 4); w[n++] = 1; w[n++] = 1; w[n++] = 1; w[n++] = 1;

    const float vp[6] = {128.0f, 128.0f, -64.0f, 64.0f, 0.5f, 0.5f};
    uint32_t vpw[6];
    std::memcpy(vpw, vp, sizeof vpw);
    const uint32_t target[6] = {uint32_t(kTarget >> 8), 31u, 511u, 0u, 0x80008828u, 10u};
    const uint32_t sh_ps[4] = {kPsAddr >> 8, 0u, 1u, 0u}, sh_vs[4] = {kVsAddr >> 8, 0u, 3u, 0u};
    n = Regs(w, n, 0x69, 0x10f, 6, vpw);
    { const uint32_t v[2] = {0, 256u | (128u << 16)}; n = Regs(w, n, 0x69, 0x00c, 2, v); }
    { const uint32_t v[1] = {0x43f}; n = Regs(w, n, 0x69, 0x206, 1, v); }
    { const uint32_t v[1] = {0x240}; n = Regs(w, n, 0x69, 0x205, 1, v); }
    { const uint32_t v[1] = {0x00cc0010u}; n = Regs(w, n, 0x69, 0x202, 1, v); }
    { const uint32_t v[2] = {0xf, 0xf}; n = Regs(w, n, 0x69, 0x08e, 2, v); }
    { const uint32_t v[1] = {blend}; n = Regs(w, n, 0x69, 0x1e0, 1, v); }
    n = Regs(w, n, 0x69, 0x318, 6, target);
    n = Regs(w, n, 0x76, 0x08, 4, sh_ps);
    n = Regs(w, n, 0x76, 0x48, 4, sh_vs);
    { const uint32_t v[1] = {0x11u}; n = Regs(w, n, 0x79, 0x242, 1, v); }
    w[n++] = pm4(0x2d, 2); w[n++] = 3; w[n++] = 2;
    return n;
}

int Flip(GuestContext *ctx, int64_t arg, uint32_t want_bgra) {
    std::vector<uint8_t> bgra(256 * 128 * 4);
    if (ps4_gnm_scanout_detile(ctx, kTarget, ctx->mem_size - kTarget, 256, 128, 256, 0, bgra.data(), bgra.size()) != 0) {
        std::fprintf(stderr, "FAIL scanout detile\n");
        return 1;
    }
    for (size_t i = 0; i < bgra.size(); i += 4) {
        uint32_t px;
        std::memcpy(&px, &bgra[i], 4);
        if (px != want_bgra) {
            std::fprintf(stderr, "FAIL flip %lld: pixel %zu is 0x%08x, want 0x%08x\n", (long long)arg, i / 4, px,
                         want_bgra);
            return 1;
        }
    }
    ps4_gpu_replay_capture_flip(ctx, arg, 0, kTarget, 256, 128, 256, 0x80000000u, 0, bgra.data(), bgra.size());
    std::printf("PASS fixture flip %lld presented 256x128 of 0x%08x\n", (long long)arg, want_bgra);
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: gpu_replay_fixture <fresh capture dir>\n");
        return 2;
    }
    setenv("PS4_GPU_REPLAY_CAPTURE", argv[1], 1);
    setenv("PS4_GPU_REPLAY_FLIPS", "1-2", 1);
    GuestContext ctx{};
    ctx.mem_size = 0x8000000000ull;
    void *mem = mmap(nullptr, ctx.mem_size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
    if (mem == MAP_FAILED) return 2;
    ctx.mem_base = static_cast<uint8_t *>(mem);
    // No guest extent list here: wrap 256 MiB per window (all fixture data lives below that), not 4 GiB.
    ps4_gnm_set_window_limits(256ull << 20, 256ull << 20);
    WritePs(ctx.mem_base, false);
    uint64_t addr[1] = {kDcb};
    uint32_t size[1] = {BuildDcb(ctx.mem_base, 0u) * 4};
    if (ps4_gnm_metal_process_command_buffers(&ctx, 1, addr, size, nullptr, nullptr) != 0) return 1;
    const uint32_t *out = reinterpret_cast<const uint32_t *>(ctx.mem_base + kOut);
    for (int i = 0; i < 64; ++i)
        if (out[i] != 0x1234abcdu) {
            std::fprintf(stderr, "FAIL compute lane %d\n", i);
            return 1;
        }
    if (Flip(&ctx, 1, 0xff00ff00u)) return 1;  // B=0 G=ff R=0 A=ff
    // CPU-side change between flips: new PS code and a blend state (ONE * src + ZERO * dst).
    WritePs(ctx.mem_base, true);
    size[0] = BuildDcb(ctx.mem_base, 0x40000001u | (1u << 0) | (0u << 8)) * 4;
    if (ps4_gnm_metal_process_command_buffers(&ctx, 1, addr, size, nullptr, nullptr) != 0) return 1;
    if (Flip(&ctx, 2, 0xffff0000u)) return 1;  // B=0 G=0 R=ff A=ff
    return 0;
}
