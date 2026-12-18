// SPDX-License-Identifier: GPL-2.0-or-later
// Synthetic PM4 only. Include the production driver to observe its private counter.
#include "ps4_gnmdriver.c"
#include "ps4_gpu_tiling.h"
#include <assert.h>
#include <math.h>
#include <signal.h>
#include <sys/resource.h>

static int flip_calls;
static uint32_t *observed_read_pointer;
static uint32_t expected_read_pointer;
int32_t sceVideoOutSubmitFlip(GuestContext *ctx, int32_t handle, int32_t index,
                            uint32_t mode, int64_t arg) {
    (void)ctx; (void)handle; (void)index; (void)mode; (void)arg;
    ++flip_calls;
    _exit(99);
}

static void aborted(int sig) {
    (void)sig;
    if (flip_calls || g_submitted_frames) _exit(98);
    if (observed_read_pointer && *observed_read_pointer != expected_read_pointer) _exit(96);
    static const char text[] = "PASS abort: no frame count or flip\n";
    write(STDERR_FILENO, text, sizeof(text) - 1);
}

static int queue_case(GuestContext *ctx, const char *mode) {
    uint32_t *ring = (uint32_t *)(ctx->mem_base + 0x4000);
    uint32_t *read = (uint32_t *)(ctx->mem_base + 0x8000);
    graphics_call_ctx = ctx;
    graphics_call_import = "synthetic-queue-fixture";
    ctx->thread_id = 1001;
    *read = 0xfeed;
    if (!strcmp(mode, "queue-invalid")) {
        assert(graphics_map_queue(ctx, 7, 0, 0x4000, 16, 0x8000, 0) == (int32_t)0x80d17000u);
        assert(graphics_map_queue(ctx, 0, 8, 0x4000, 16, 0x8000, 0) == (int32_t)0x80d17001u);
        assert(graphics_map_queue(ctx, 0, 0, 0x4004, 16, 0x8000, 0) == (int32_t)0x80d17003u);
        assert(graphics_map_queue(ctx, 0, 0, 0x4000, 0, 0x8000, 0) == (int32_t)0x80d17002u);
        assert(graphics_map_queue(ctx, 0, 0, 0x4000, 15, 0x8000, 0) == (int32_t)0x80d17002u);
        assert(graphics_map_queue(ctx, 0, 0, 0x4000, 1u << 21, 0x8000, 0) == (int32_t)0x80d17002u);
        assert(graphics_map_queue(ctx, 0, 0, 0x4000, 16, 0x8001, 0) == (int32_t)0x80d17004u);
        assert(graphics_map_queue(ctx, 0, 0, ctx->mem_size, 16, 0x8000, 0) == (int32_t)0x80d17003u);
        assert(graphics_map_queue(ctx, 0, 0, 0x4000, 16, UINT64_MAX - 3, 0) == (int32_t)0x80d17004u);
        assert(mprotect(read, 16384, PROT_READ) == 0);
        assert(graphics_map_queue(ctx, 0, 0, 0x4000, 16, 0x8000, 0) == (int32_t)0x80d17004u);
        assert(mprotect(read, 16384, PROT_READ | PROT_WRITE) == 0);
        assert(mprotect(ring, 16384, PROT_NONE) == 0);
        assert(graphics_map_queue(ctx, 0, 0, 0x4000, 16, 0x8000, 0) == (int32_t)0x80d17003u);
        assert(*read == 0xfeed && !g_compute_queues[0].live);
        puts("PASS registry invalid ABI values/protections; no registration or read-pointer write");
        return 0;
    }
    for (unsigned i = 0; i < 16; ++i) ring[i] = 0x80000000;
    int id = graphics_map_queue(ctx, 6, 7, 0x4000, 16, 0x8000, 0);
    assert(id == 1 && *read == 0 && g_compute_queues[0].owner == ctx);
    if (!strcmp(mode, "queue")) return 0;
    if (!strcmp(mode, "queue-registry")) {
        for (unsigned i = 1; i < 64; ++i)
            assert(graphics_map_queue(ctx, 0, 0, 0x4000, 16, 0x8000 + i * 4, 0) == (int32_t)i + 1);
        assert(graphics_map_queue(ctx, 0, 0, 0x4000, 16, 0x8100, 0) == (int32_t)0x80d170ffu);
        ctx->rdi = 1; ctx->rsi = UINT32_MAX;
        shim_sceGnmUnmapComputeQueue(ctx);
        assert(ctx->rax == 0 && !g_compute_queues[0].live);
        assert(sceGnmUnmapComputeQueue(1, 0) == (int32_t)0x80d170ffu);
        ctx->rdi = 6; ctx->rsi = 7; ctx->rdx = 0x4000; ctx->rcx = 16;
        ctx->r8 = 0x8000; ctx->r9 = UINT32_MAX;
        shim_sceGnmMapComputeQueueWithPriority(ctx);
        assert(ctx->rax == 1 && g_compute_queues[0].priority == UINT32_MAX);
        assert(g_compute_queues[0].registration_thread == 1001);
        ps4_gnmdriver_destroy();
        for (unsigned i = 0; i < 64; ++i) assert(!g_compute_queues[i].live);
        ctx->rdi = 0; ctx->rsi = 0; ctx->rdx = 0x4000; ctx->rcx = 16; ctx->r8 = 0x8000;
        shim_sceGnmMapComputeQueue(ctx);
        assert(ctx->rax == 1 && *read == 0);
        puts("PASS registry: 64 IDs, exhaustion, one-vqid unmap, reuse, raw priority and owner");
        return 0;
    }
    observed_read_pointer = read;
    expected_read_pointer = 0;
    if (!strcmp(mode, "queue-worker")) {
        GuestContext worker = *ctx;
        worker.process_ctx = ctx; worker.thread_id = 1002;
        graphics_dingdong(&worker, 1, 1, 0);
        assert(*read == 1);
        graphics_call_ctx = &worker;
        assert(sceGnmUnmapComputeQueue(1, 0) == 0 && !g_compute_queues[0].live);
        puts("PASS same-process worker consumes inert ring and unmaps owner record");
        return 0;
    }
    if (!strcmp(mode, "queue-owner")) {
        GuestContext other = *ctx;
        graphics_call_ctx = &other;
        assert(sceGnmUnmapComputeQueue(1, 0) == (int32_t)0x80d170ffu);
        graphics_dingdong(&other, 1, 1, 0);
        return 97;
    }
    if (!strcmp(mode, "queue-producer")) {
        graphics_dingdong(ctx, 1, 17, 0);
        return 97;
    }
    if (!strcmp(mode, "queue-read-corrupt")) {
        *read = 3; expected_read_pointer = 3;
        graphics_dingdong(ctx, 1, 1, 0);
        return 97;
    }
    if (!strcmp(mode, "queue-unsupported")) {
        ring[0] = 0xc0031502; ring[1] = 1; ring[2] = 1; ring[3] = 1; ring[4] = 1;
        ctx->rdi = 1; ctx->rsi = 5;
        shim_sceGnmDingDong(ctx);
        return 97;
    }
    if (!strcmp(mode, "queue-wrap-unsupported")) {
        graphics_dingdong(ctx, 1, 14, 0);
        expected_read_pointer = 14;
        ring[14] = 0xc0031502; ring[15] = 1; ring[0] = 1; ring[1] = 1; ring[2] = 1;
        ctx->rdi = 1; ctx->rsi = 3;
        shim_sceGnmDingDong(ctx);
        return 97;
    }
    graphics_dingdong(ctx, 1, 14, 0);
    assert(*read == 14 && g_compute_queues[0].producer == 14);
    ring[14] = 0xc0021000; ring[15] = 0; ring[0] = 0; ring[1] = 0;
    graphics_dingdong(ctx, 1, 2, 0);
    assert(*read == 2 && g_compute_queues[0].producer == 2);
    for (unsigned i = 0; i < 16; ++i) ring[i] = 0x80000000;
    graphics_dingdong(ctx, 1, 0, 0);
    assert(*read == 0 && g_compute_queues[0].producer == 0);
    graphics_dingdong(ctx, 1, 0, 0);
    graphics_dingdong(ctx, 1, 16, 0);
    assert(*read == 0 && g_compute_queues[0].producer == 16);
    graphics_dingdong(ctx, 1, 0, 0);
    assert(*read == 0 && g_compute_queues[0].producer == 0);
    expected_read_pointer = 0;
    puts("PASS producer wrap: split packet joined, zero endpoint, empty delta, size endpoint");
    return 0;
}

static uint32_t pm4_header(uint32_t opcode, uint32_t body_dw) {
    return 0xc0000000u | ((body_dw - 1) << 16) | (opcode << 8);
}

// Hand-encoded GFX7 compute shader, run through the DCB path:
//   v_mov_b32 v1, s4 ; buffer_store_dword v1, v0, s[0:3], 0 idxen ; s_endpgm
// s[0:3] is a V# for the output buffer at guest 0x400000 (stride 4, 64 records); s4 is
// the value. One 64-lane group writes out[lane] = value for lane 0..63.
// Returns the number of DCB dwords written at w. Shader at guest 0x6000, DCB at 0x1000.
static uint32_t build_compute_dcb(uint32_t *w, uint8_t *mem) {
    const uint32_t kOut = 0x400000, kValue = 0x1234abcdu;
    uint32_t *shader = (uint32_t *)(mem + 0x6000);
    shader[0] = (0x3Fu << 25) | (1u << 17) | (1u << 9) | 4u;               // v_mov_b32 v1, s4
    shader[1] = (0x38u << 26) | (28u << 18) | (1u << 13);                  // buffer_store_dword idxen
    shader[2] = (128u << 24) | (0u << 16) | (1u << 8) | 0u;                // soffset=0, srsrc=s[0:3], vdata=v1, vaddr=v0
    shader[3] = (0x17Fu << 23) | (1u << 16);                              // s_endpgm
    uint32_t v[4] = {kOut, (4u << 16), 64u, 0u};                          // V# (stride 4, 64 records)
    uint32_t n = 0;
    w[n++] = pm4_header(0x76, 3); w[n++] = 0x20c; w[n++] = 0x6000 >> 8; w[n++] = 0;  // COMPUTE_PGM_LO/HI
    w[n++] = pm4_header(0x76, 3); w[n++] = 0x212; w[n++] = 0; w[n++] = 5u << 1;  // RSRC1; RSRC2 USER_SGPR=5
    w[n++] = pm4_header(0x76, 4); w[n++] = 0x207; w[n++] = 64; w[n++] = 1; w[n++] = 1;  // NUM_THREAD_X/Y/Z
    w[n++] = pm4_header(0x76, 6); w[n++] = 0x240;                                  // USER_DATA_0..4
    for (unsigned i = 0; i < 4; ++i) w[n++] = v[i];
    w[n++] = kValue;
    w[n++] = 0xc0031502u; w[n++] = 1; w[n++] = 1; w[n++] = 1; w[n++] = 1;   // DISPATCH_DIRECT: count=3 = 4 body dwords
    w[n++] = 0xc0021000u; w[n++] = 0; w[n++] = 0; w[n++] = 0;                      // NOP pad that follows it in P3D
    return n;
}

// Hand-encoded draw through the full path: PM4 register writes, a VS and a PS in guest memory, and
// DRAW_INDEX_AUTO of a RECTLIST with 3 vertices. Target: COLOR_8_8_8_8 ALT at tile mode 10,
// 256x128, at guest 0x800000. The VS positions the rectangle over the whole viewport from vid
// (v0): x = vid*(vid-1) - 1 and y = -1 - 2*vid*(vid-2) give corners (-1,-1), (-1,1), (1,-1).
// The PS exports the constant (0, 1, 0, 1).
// GFX7 encodings (same as gcn_gfx_fixture.mm; see gcn-pm4-reference.md).
static const uint32_t kEndpgm = 0xBF810000u;
static uint32_t vMovInlineW0(uint32_t vdst, uint32_t code) { return 0x7E000000u | (vdst << 17) | (1u << 9) | code; }
static uint32_t vMovOne(uint32_t vdst) { return vMovInlineW0(vdst, 242); }
static void Exp(uint32_t en, uint32_t target, bool compr, const uint32_t src[4], uint32_t *w0, uint32_t *w1) {
    *w0 = 0xF8000000u | en | (target << 4) | (compr ? 0x400u : 0u) | 0x800u | 0x1000u;
    *w1 = src[0] | (src[1] << 8) | (src[2] << 16) | (src[3] << 24);
}
static uint32_t vop1(uint32_t vdst, uint32_t op, uint32_t src0) { return 0x7E000000u | (vdst << 17) | (op << 9) | src0; }
static uint32_t vop2(uint32_t op, uint32_t vdst, uint32_t vsrc1, uint32_t src0) { return (op << 25) | (vdst << 17) | (vsrc1 << 9) | src0; }
static uint32_t put_regs(uint32_t *w, uint32_t n, uint32_t opcode, uint32_t reg, uint32_t count, const uint32_t *vals) {
    w[n++] = pm4_header(opcode, 1 + count);
    w[n++] = reg;
    for (uint32_t i = 0; i < count; ++i) w[n++] = vals[i];
    return n;
}
static uint32_t build_draw_dcb(uint32_t *w, uint8_t *mem) {
    const uint32_t kTarget = 0x800000, kVsAddr = 0x6000, kPsAddr = 0x6100;
    uint32_t *vs = (uint32_t *)(mem + kVsAddr);
    uint32_t *ps = (uint32_t *)(mem + kPsAddr);
    uint32_t m = 0;
    vs[m++] = vop1(4, 6, 256 + 0);              // v_cvt_f32_u32 v4, v0
    vs[m++] = vop2(3, 5, 4, 255); vs[m++] = 0xBF800000u;  // v5 = v4 - 1
    vs[m++] = vop2(8, 6, 5, 256 + 4);           // v6 = v4 * v5
    vs[m++] = vop2(3, 7, 6, 255); vs[m++] = 0xBF800000u;  // v7 = v6 - 1 (x)
    vs[m++] = vop2(3, 8, 4, 255); vs[m++] = 0xC0000000u;  // v8 = v4 - 2
    vs[m++] = vop2(8, 9, 8, 256 + 4);           // v9 = v4 * v8
    vs[m++] = vop2(8, 10, 9, 255); vs[m++] = 0xC0000000u; // v10 = -2 * v9
    vs[m++] = vop2(3, 11, 10, 255); vs[m++] = 0xBF800000u; // v11 = v10 - 1 (y)
    vs[m++] = vop1(12, 1, 255); vs[m++] = 0x3F000000u;     // v_mov_b32 v12, 0.5 (z)
    vs[m++] = vMovOne(13);                      // v_mov_b32 v13, 1.0 (w)
    uint32_t src_pos[4] = {7, 11, 12, 13}, w0, w1;
    Exp(0xF, 12, false, src_pos, &w0, &w1);
    vs[m++] = w0; vs[m++] = w1;
    vs[m++] = kEndpgm;
    uint32_t p = 0;
    ps[p++] = vMovInlineW0(4, 128);             // 0.0
    ps[p++] = vMovInlineW0(5, 242);             // 1.0
    ps[p++] = vMovInlineW0(6, 128);             // 0.0
    ps[p++] = vMovInlineW0(7, 242);             // 1.0
    uint32_t src_c[4] = {4, 5, 6, 7};
    Exp(0xF, 0, false, src_c, &w0, &w1);
    ps[p++] = w0; ps[p++] = w1;
    ps[p++] = kEndpgm;
    uint32_t n = 0;
    const float vp[6] = {128.0f, 128.0f, -64.0f, 64.0f, 0.5f, 0.5f};
    uint32_t vpw[6];
    memcpy(vpw, vp, sizeof vpw);
    const uint32_t vte = 0x43f, su = 0x240, scissor_br = 256u | (128u << 16);
    const uint32_t cb_color_control = 0x00cc0010u, mask = 0xf;
    const uint32_t target[6] = {kTarget >> 8, 31u, 511u, 0u, 0x80008828u, 10u};
    const uint32_t sh_ps[4] = {0x61u, 0u, 1u, 0u}, sh_vs[4] = {0x60u, 0u, 3u, 0u};
    const uint32_t prim = 0x11u;
    n = put_regs(w, n, 0x69, 0x10f, 6, vpw);                  // PA_CL_VPORT_XSCALE..ZOFFSET
    { uint32_t v[2] = {0, scissor_br}; n = put_regs(w, n, 0x69, 0x00c, 2, v); }  // SCREEN_SCISSOR_TL/BR
    { uint32_t v[1] = {vte}; n = put_regs(w, n, 0x69, 0x206, 1, v); }
    { uint32_t v[1] = {su}; n = put_regs(w, n, 0x69, 0x205, 1, v); }
    { uint32_t v[1] = {cb_color_control}; n = put_regs(w, n, 0x69, 0x202, 1, v); }
    { uint32_t v[2] = {mask, mask}; n = put_regs(w, n, 0x69, 0x08e, 2, v); }  // CB_TARGET_MASK, CB_SHADER_MASK
    n = put_regs(w, n, 0x69, 0x318, 6, target);               // CB_COLOR0_BASE..ATTRIB
    n = put_regs(w, n, 0x76, 0x08, 4, sh_ps);                 // SPI_SHADER_PGM_LO_PS..RSRC2_PS
    n = put_regs(w, n, 0x76, 0x48, 4, sh_vs);                 // SPI_SHADER_PGM_LO_VS..RSRC2_VS
    { uint32_t v[1] = {prim}; n = put_regs(w, n, 0x79, 0x242, 1, v); }  // VGT_PRIMITIVE_TYPE RECTLIST
    w[n++] = pm4_header(0x2d, 2); w[n++] = 3; w[n++] = 2;   // DRAW_INDEX_AUTO, 3 vertices
    (void)kPsAddr;
    return n;
}

// Walks a stream with the framing rules Parse() applies (no zero-dword padding), and requires the
// last packet to end exactly at n. Poison 0xffffffff is a type-3 header with count 16384, so
// unwritten dwords inside the span fail as overruns.
static void assert_framing(const char *name, const uint32_t *w, uint32_t n) {
    uint32_t pc = 0, packets = 0;
    while (pc < n) {
        uint32_t h = w[pc];
        if ((h >> 30) == 2) { assert(h == 0x80000000u); pc += 1; continue; }
        assert(h != 0);                                  // zero is a type-0 header, not padding
        assert((h >> 30) == 3);
        assert((h & 0xfdu) == 0);                        // predicate and reserved bits: rejected by Parse
        uint32_t body = ((h >> 16) & 0x3fffu) + 1;
        assert(pc + 1 + body <= n);                      // payload must end inside the span
        pc += 1 + body;
        ++packets;
    }
    assert(pc == n);
    printf("PASS builder %s: %u dwords, %u packets walk exactly to the end\n", name, n, packets);
}

static int builder_case(void) {
    enum { kN = 512 };
    static uint32_t buf[kN];
    static uint32_t regs[16];
    static const char marker[] = "hello";
    static const uint32_t poison = 0xffffffffu;
#define FRESH(sz) do { for (unsigned i = 0; i < kN; ++i) buf[i] = poison; } while (0)
#define CHECK(name, sz, expr) do { FRESH(sz); int32_t rc_ = (expr); \
        assert(rc_ == 0 || rc_ == (int32_t)(sz)); assert(buf[(sz)] == poison); \
        assert_framing(name, buf, (sz)); } while (0)
    CHECK("DispatchDirect", 9, sceGnmDispatchDirect(buf, 9, 1, 2, 3, 0));
    CHECK("DispatchIndirect", 7, sceGnmDispatchIndirect(buf, 7, 0x40, 0));
    CHECK("DispatchIndirectOnMec", 8, sceGnmDispatchIndirectOnMec(buf, 8, 0x1000, 0));
    CHECK("DrawIndex", 10, sceGnmDrawIndex(buf, 10, 36, 0x2000, 0, 0));
    CHECK("DrawIndexAuto", 7, sceGnmDrawIndexAuto(buf, 7, 3, 0));
    CHECK("DrawIndexOffset", 9, sceGnmDrawIndexOffset(buf, 9, 4, 6, 0));
    CHECK("DrawIndexIndirect", 9, sceGnmDrawIndexIndirect(buf, 9, 0x10, 0, 1, 2, 0));
    CHECK("DrawIndirect", 9, sceGnmDrawIndirect(buf, 9, 0x10, 0, 1, 2, 0));
    CHECK("DrawIndexIndirectCountMulti", 16, sceGnmDrawIndexIndirectCountMulti(buf, 16, 0, 4, 0x3000, 1, 0, 0, 0));
    CHECK("DrawIndexIndirectMulti", 11, sceGnmDrawIndexIndirectMulti(buf, 11, 0, 4, 1, 1, 2, 0));
    CHECK("InsertDingDongMarker", 4, sceGnmInsertDingDongMarker(buf, 4));
    CHECK("InsertPopMarker", 6, sceGnmInsertPopMarker(buf, 6));
    CHECK("InsertPushMarker", 9, sceGnmInsertPushMarker(buf, 9, marker));
    CHECK("InsertPushColorMarker", 10, sceGnmInsertPushColorMarker(buf, 10, marker, 0x11223344u));
    CHECK("InsertSetMarker", 9, sceGnmInsertSetMarker(buf, 9, marker));
    CHECK("InsertWaitFlipDone", 7, sceGnmInsertWaitFlipDone(buf, 7, 1, 0));
    CHECK("ComputeWaitOnAddress", 14, sceGnmComputeWaitOnAddress(buf, 14, 0x100, 0xffu, 3, 1));
    CHECK("ComputeWaitOnAddress mem", 14, sceGnmComputeWaitOnAddress(buf, 14, 0x100000, 0xffu, 3, 1));
    CHECK("ResetVgtControl", 3, sceGnmResetVgtControl(buf, 3));
    CHECK("SetVgtControl", 3, sceGnmSetVgtControl(buf, 3, 0x1e9u));
    CHECK("SetGsRingSizes", 3, sceGnmSetGsRingSizes(buf, 3, 0x100u));
    CHECK("SetWaveLimitMultipliers", 3, sceGnmSetWaveLimitMultipliers(buf, 3, 0x7u));
    CHECK("DispatchInitDefaultHardwareState", 8, sceGnmDispatchInitDefaultHardwareState(buf, 8));
    CHECK("DrawInitDefaultHardwareState350", 256, sceGnmDrawInitDefaultHardwareState350(buf, 256));
    CHECK("DrawInitToDefaultContextState400", 256, sceGnmDrawInitToDefaultContextState400(buf, 256));
    memset(regs, 0, sizeof(regs));
    CHECK("SetVsShader", 29, sceGnmSetVsShader(buf, 29, regs, 0));
    CHECK("SetEsShader", 20, sceGnmSetEsShader(buf, 20, regs, 0));
    CHECK("SetLsShader", 23, sceGnmSetLsShader(buf, 23, regs, 0));
    CHECK("SetGsShader", 29, sceGnmSetGsShader(buf, 29, regs));
    CHECK("SetHsShader", 30, sceGnmSetHsShader(buf, 30, regs, 0x2d6u));
    CHECK("SetPsShader350", 40, sceGnmSetPsShader350(buf, 40, regs));
    CHECK("SetPsShader350 null", 40, sceGnmSetPsShader350(buf, 40, NULL));
    CHECK("SetPsShader", 40, sceGnmSetPsShader(buf, 40, regs));
    CHECK("SetCsShader", 25, sceGnmSetCsShader(buf, 25, regs));
    CHECK("SetCsShaderWithModifier", 25, sceGnmSetCsShaderWithModifier(buf, 25, regs, 0));
    CHECK("SetEmbeddedVsShader", 29, sceGnmSetEmbeddedVsShader(buf, 29, 0, 0));
    CHECK("SetEmbeddedPsShader", 40, sceGnmSetEmbeddedPsShader(buf, 40, 0, 0));
    CHECK("SetVsShader padded", 33, sceGnmSetVsShader(buf, 33, regs, 0));
    CHECK("SetVsShader padded by one", 30, sceGnmSetVsShader(buf, 30, regs, 0));
#undef CHECK
#undef FRESH
    puts("PASS builders: every fixed-footprint HLE builder fills exactly its Sony size");
    return 0;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    struct rlimit limit = {0, 0};
    setrlimit(RLIMIT_CORE, &limit);
    const char *mode = argv[1];
    GuestContext ctx = {0};
    ctx.mem_size = 20 * 1024 * 1024;
    ctx.mem_base = mmap(NULL, ctx.mem_size, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANON, -1, 0);
    assert(ctx.mem_base != MAP_FAILED);
    ctx.rip = 0x123456;
    uint64_t address[64] = {0x1000};
    uint32_t sizes[64] = {8};
    uint64_t ccb_address = 0x2000;
    uint32_t ccb_size = 8;
    uint32_t *words = (uint32_t *)(ctx.mem_base + address[0]);
    words[0] = 0xc0001000; words[1] = 0;
    memcpy(ctx.mem_base + ccb_address, words, 8);
    uint32_t count = 1;
    const uint64_t *addresses = address;
    if (!strcmp(mode, "draw") || !strcmp(mode, "submit") || !strcmp(mode, "flip")) {
        // DRAW_INDEX_AUTO: count=1 (2 body dwords: index_count, initiator = 2 for auto-index).
        words[0] = 0xc0012d00; words[1] = 3; words[2] = 2; sizes[0] = 12;
    }
    else if (!strcmp(mode, "compute")) words[0] = 0xc0001500;
    else if (!strcmp(mode, "draw-exec")) sizes[0] = build_draw_dcb(words, ctx.mem_base) * 4;
    else if (!strcmp(mode, "compute-exec")) sizes[0] = build_compute_dcb(words, ctx.mem_base) * 4;
    else if (!strcmp(mode, "unknown")) words[0] = 0xc000ff00;
    else if (!strcmp(mode, "register")) { words[0] = 0xc0006900; words[1] = 0x318; }
    else if (!strcmp(mode, "truncated")) words[0] = 0xc0051000;
    else if (!strcmp(mode, "ccb-truncated")) *(uint32_t *)(ctx.mem_base + ccb_address) = 0xc0051000;
    else if (!strcmp(mode, "type0")) words[0] = 0;
    else if (!strcmp(mode, "zero-padding")) { words[0] = 0xc0001000; words[1] = 0; words[2] = 0; sizes[0] = 12; }
    else if (!strcmp(mode, "type2")) { words[0] = 0x80000000; sizes[0] = 4; }
    else if (!strcmp(mode, "type2-invalid")) words[0] = 0x80000001;
    else if (!strcmp(mode, "predicate")) words[0] |= 1;
    else if (!strcmp(mode, "flip-nop")) words[1] = 0x68750001;
    else if (!strcmp(mode, "marker-pop")) {
        words[0] = 0xc0041000; words[1] = 2;
        memset(words + 2, 0, 16); sizes[0] = 24;
    }
    else if (!strcmp(mode, "marker-push")) {
        assert(sceGnmInsertPushMarker(words, 9, "hello") == 0); sizes[0] = 36;
    }
    else if (!strcmp(mode, "marker-invalid")) { words[0] = 0xc0001000; words[1] = 1; }
    else if (!strcmp(mode, "outside")) address[0] = ctx.mem_size - 4;
    else if (!strcmp(mode, "overflow")) address[0] = UINT64_MAX - 3;
    else if (!strcmp(mode, "unaligned")) address[0]++;
    else if (!strcmp(mode, "odd-size")) sizes[0] = 7;
    else if (!strcmp(mode, "zero-size")) sizes[0] = 0;
    else if (!strcmp(mode, "unreadable")) assert(mprotect(ctx.mem_base, 16384, PROT_NONE) == 0);
    else if (!strcmp(mode, "array-unreadable")) addresses = (const uint64_t *)1;
    else if (!strcmp(mode, "count")) count = 65;
    else if (!strcmp(mode, "aggregate")) {
        count = 5;
        for (unsigned i = 0; i < count; ++i) { address[i] = 0x1000; sizes[i] = 0x3ffffc; }
    }
    else if (!strcmp(mode, "latch")) words[0] = 0xc000ff00;
    signal(SIGABRT, aborted);
    if (!strncmp(mode, "queue", 5)) return queue_case(&ctx, mode);
    if (!strcmp(mode, "builders")) return builder_case();
    if (!strcmp(mode, "dingdong")) {
        ctx.rdi = 1; ctx.rsi = 1;
        shim_sceGnmDingDong(&ctx);
    }
    if (!strcmp(mode, "array-span")) {
        (void)graphics_array(&ctx, ctx.mem_size - 4, 1, 8);
        return 97;
    }
    if (!strcmp(mode, "submit")) {
        sceGnmSubmitCommandBuffers(&ctx, count, addresses, sizes, NULL, NULL);
        return 97;
    }
    if (!strcmp(mode, "flip") || !strcmp(mode, "inert-flip")) {
        sceGnmSubmitAndFlipCommandBuffers(&ctx, count, addresses, sizes, NULL, NULL, 1, 0, 0, 0);
        return 97;
    }
    if (!strcmp(mode, "stack-overflow")) {
        ctx.rsp = UINT64_MAX - 3;
        (void)graphics_stack_arg(&ctx, 8);
        return 97;
    }
    int32_t result = ps4_gnm_metal_process_command_buffers(&ctx, count, addresses, sizes,
        !strcmp(mode, "ccb-truncated") || !strcmp(mode, "capture") || !strcmp(mode, "draw") ? &ccb_address : NULL,
        !strcmp(mode, "ccb-truncated") || !strcmp(mode, "capture") || !strcmp(mode, "draw") ? &ccb_size : NULL);
    if (!strcmp(mode, "compute-exec")) {
        const uint32_t *out = (const uint32_t *)(ctx.mem_base + 0x400000);
        for (unsigned i = 0; i < 64; ++i) assert(out[i] == 0x1234abcdu);
        for (unsigned i = 64; i < 128; ++i) assert(out[i] == 0);
        assert(result == 0 && flip_calls == 0);
        puts("PASS compute: 64 lanes stored s4 through a V# to guest memory; no write past the 64 records");
        munmap(ctx.mem_base, ctx.mem_size);
        return 0;
    }
    if (!strcmp(mode, "draw-exec")) {
        // Every pixel of the 256x128 tiled target must be (0, 1, 0, 1) in ALT byte order: 0xff00ff00.
        Ps4TiledSurface t;
        assert(ps4_tiling_surface_init(&t, 10, 32, 256, 128, 1) == PS4_TILING_OK);
        uint32_t bad = 0, first = 0;
        for (uint32_t y = 0; y < 128; ++y) {
            for (uint32_t x = 0; x < 256; ++x) {
                uint32_t word;
                memcpy(&word, ctx.mem_base + 0x800000 + ps4_tiling_element_offset(&t, x, y), 4);
                if (word != 0xff00ff00u) { if (!bad) first = word; ++bad; }
            }
        }
        if (result != 0 || bad != 0 || flip_calls != 0) {
            fprintf(stderr, "FAIL draw-exec: rc=%d bad_pixels=%u first_word=0x%08x\n", result, bad, first);
            return 1;
        }
        puts("PASS draw: RECTLIST of a translated VS and PS wrote all 256x128 tiled pixels (0,1,0,1); no flip");
        munmap(ctx.mem_base, ctx.mem_size);
        return 0;
    }
    if (!strcmp(mode, "latch")) {
        assert(result != 0);
        words[0] = 0xc0001000;
        result = ps4_gnm_metal_process_command_buffers(&ctx, 1, address, sizes, NULL, NULL);
    }
    assert(g_submitted_frames == 0 && flip_calls == 0);
    munmap(ctx.mem_base, ctx.mem_size);
    return result == 0 ? 0 : 1;
}
