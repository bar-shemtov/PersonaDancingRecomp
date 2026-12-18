// SPDX-License-Identifier: GPL-2.0-or-later
//
// Fixture for the GCN -> MSL translator and Metal executor
// (local/ps4recomp-full/pkg/runtime/modules/libSceGnmDriver/ps4_gcn_msl.{h,mm}).
//
// Shaders are hand-assembled from GCN encodings (no game bytes). Opcode numbers
// come from the generated table in ps4_gcn_msl.mm, cross-checked against
// tools/dev/gcn_disasm.py. Guest memory is two mmap regions: window A at guest 0 and
// window B at guest 0x10_0000_0000 (real window base, 16 MiB backing).
//
// Usage: gcn_msl_fixture [real_shader_dwords_hex] [--print-msl]
// Prints one PASS/FAIL line per check and exits nonzero on any failure.

#include "ps4_gcn_msl.h"

#import <Foundation/Foundation.h>

#include <sys/mman.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
bool g_print_msl = false;

// Guest layout used by all tests.
constexpr uint64_t kWinASize = 64ull << 20;
constexpr uint64_t kWinBSize = 16ull << 20;
constexpr uint64_t kWinBBase = 0x1000000000ull;
constexpr uint64_t kCodeAddr = 0x1000;
constexpr uint64_t kOutA = 0x400000;     // output buffer (window A)
constexpr uint64_t kOutB = 0x500000;     // second output buffer (window A)
constexpr uint64_t kConst = 0x300000;    // constant buffer (window A)
constexpr uint32_t kOutElems = 256;      // elements in each output buffer
constexpr uint32_t kSentinel = 0xdeadbeefu;

// ---------------------------------------------------------------------------
// Encoders (GFX7). Each helper returns the first dword; literals are pushed
// by the caller after the instruction.
// ---------------------------------------------------------------------------

uint32_t Sop1(uint32_t op, uint32_t sdst, uint32_t ssrc0) {
    return (0x17Du << 23) | (sdst << 16) | (op << 8) | ssrc0;
}
uint32_t Sop2(uint32_t op, uint32_t sdst, uint32_t ssrc0, uint32_t ssrc1) {
    return (2u << 30) | (op << 23) | (sdst << 16) | (ssrc1 << 8) | ssrc0;
}
uint32_t Sopk(uint32_t op, uint32_t sdst, uint32_t simm) {
    return (0xBu << 28) | (op << 23) | (sdst << 16) | (simm & 0xffff);
}
uint32_t Sopc(uint32_t op, uint32_t ssrc0, uint32_t ssrc1) {
    return (0x17Eu << 23) | (op << 16) | (ssrc1 << 8) | ssrc0;
}
uint32_t Sopp(uint32_t op, uint32_t simm) {
    return (0x17Fu << 23) | (op << 16) | (simm & 0xffff);
}
uint32_t Smrd(uint32_t op, uint32_t sdst, uint32_t sbase, bool imm, uint32_t offset) {
    return (0x18u << 27) | (op << 22) | (sdst << 15) | ((sbase / 2) << 9) | ((imm ? 1u : 0u) << 8) | (offset & 0xff);
}
uint32_t Vop1(uint32_t op, uint32_t vdst, uint32_t src0) {
    return (0x3Fu << 25) | (vdst << 17) | (op << 9) | src0;
}
uint32_t Vop2(uint32_t op, uint32_t vdst, uint32_t src0, uint32_t vsrc1) {
    return (op << 25) | (vdst << 17) | (vsrc1 << 9) | src0;
}
uint32_t Vopc(uint32_t op, uint32_t src0, uint32_t vsrc1) {
    return (0x3Eu << 25) | (op << 17) | (vsrc1 << 9) | src0;
}
// VOP3 (two dwords). abs/neg bit i applies to source i.
void Vop3(std::vector<uint32_t>& p, uint32_t op, uint32_t vdst, uint32_t abs, uint32_t neg,
          uint32_t src0, uint32_t src1, uint32_t src2) {
    uint32_t w0 = (0x34u << 26) | (op << 17) | ((abs & 7) << 8) | vdst;
    uint32_t w1 = ((neg & 7) << 29) | (src2 << 18) | (src1 << 9) | src0;
    p.push_back(w0);
    p.push_back(w1);
}
// MUBUF (two dwords).
void Mubuf(std::vector<uint32_t>& p, uint32_t op, uint32_t vaddr, uint32_t vdata, uint32_t srsrc,
           uint32_t soffset, uint32_t offset, bool offen, bool idxen) {
    uint32_t w0 = (0x38u << 26) | (op << 18) | ((idxen ? 1u : 0u) << 13) | ((offen ? 1u : 0u) << 12) | (offset & 0xfff);
    uint32_t w1 = (soffset << 24) | ((srsrc / 4) << 16) | (vdata << 8) | vaddr;
    p.push_back(w0);
    p.push_back(w1);
}

// Operand codes.
constexpr uint32_t kVcc = 106, kExec = 126, kZero = 128, kM1 = 193, kSccCode = 253;
constexpr uint32_t kLit = 255;
constexpr uint32_t Vgpr(uint32_t n) { return 256 + n; }
constexpr uint32_t Int(uint32_t n) { return 128 + n; }  // 0..64

// Opcode numbers (from the generated table; see ps4_gcn_msl.mm kOpTable).
constexpr uint32_t kSop1MovB32 = 3, kSop1MovB64 = 4, kSop1AndSaveexecB64 = 36;
constexpr uint32_t kSop2AddU32 = 0, kSop2AddI32 = 2, kSop2AddcU32 = 4, kSop2AndB64 = 15, kSop2MulI32 = 38;
constexpr uint32_t kSopkMovkI32 = 0;
constexpr uint32_t kSopcCmpLtU32 = 10, kSopcCmpGtU32 = 8;
constexpr uint32_t kSoppEndpgm = 1, kSoppBranch = 2, kSoppScc0 = 4, kSoppScc1 = 5, kSoppVccz = 6,
                   kSoppExecz = 8, kSoppExecnz = 9, kSoppWaitcnt = 12;
constexpr uint32_t kSmrdLoadDwordx4 = 2, kSmrdBufferLoadDword = 8;
constexpr uint32_t kVop1Mov = 1, kVop1CvtF32I32 = 5, kVop1RcpF32 = 42;
constexpr uint32_t kVop2Cndmask = 0, kVop2AddF32 = 3, kVop2Addc = 40, kVop2AddI32 = 37;
constexpr uint32_t kVopcCmpGtU32 = 196, kVopcCmpxGtU32 = 212, kVopcCmpLtU32 = 193;
constexpr uint32_t kVop3MadF32 = 321;
constexpr uint32_t kMubufLoadDword = 12, kMubufStoreDword = 28;

// ---------------------------------------------------------------------------
// Guest memory and dispatch helpers.
// ---------------------------------------------------------------------------

struct Guest {
    uint8_t* a = nullptr;
    uint8_t* b = nullptr;
    GcnGuestWindows win;

    bool Init() {
        a = static_cast<uint8_t*>(mmap(nullptr, kWinASize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
        b = static_cast<uint8_t*>(mmap(nullptr, kWinBSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
        if (a == MAP_FAILED || b == MAP_FAILED) return false;
        win.a_host = a;
        win.a_base = 0;
        win.a_size = kWinASize;
        win.b_host = b;
        win.b_base = kWinBBase;
        win.b_size = kWinBSize;
        return true;
    }
    uint32_t* A(uint64_t addr) { return reinterpret_cast<uint32_t*>(a + addr); }
    uint32_t* B(uint64_t addr) { return reinterpret_cast<uint32_t*>(b + (addr - kWinBBase)); }
    void Fill(uint64_t addr, uint32_t value, uint32_t count) {
        for (uint32_t i = 0; i < count; ++i) A(addr)[i] = value;
    }
};

// V# (128-bit buffer resource): base (40-bit, dword 1 bits 0..7), padding (dword 1 bits 8..15,
// bits 40..47 of the descriptor), stride (14-bit, dword 1 bits 16..29), num_records.
// shadPS4 resource.h Buffer: base_address:40, _padding0:8, stride:14.
void MakeVPad(uint32_t* r, uint64_t base, uint32_t stride, uint32_t nrec, uint32_t pad) {
    r[0] = static_cast<uint32_t>(base);
    r[1] = static_cast<uint32_t>((base >> 32) & 0xff) | ((pad & 0xffu) << 8) | (stride << 16);
    r[2] = nrec;
    r[3] = 0;
}
void MakeV(uint32_t* r, uint64_t base, uint32_t stride, uint32_t nrec) {
    MakeVPad(r, base, stride, nrec, 0);
}

struct Test {
    std::vector<uint32_t> code;
    GcnComputeConfig cfg;
    uint32_t user[16] = {};
    uint32_t grid[3] = {2, 1, 1};
    Test() {
        cfg.rsrc1 = 7;  // VGPRS field 7 -> 32 VGPRs
    }
};

// rsrc2 for user SGPR count and TGID_X enable (+ optional TIDIG count).
uint32_t Rsrc2(uint32_t nuser, bool tgid_x, uint32_t tidig = 0) {
    return (nuser << 1) | (tgid_x ? (1u << 7) : 0) | (tidig << 11);
}

void Report(bool ok, const std::string& name, const std::string& detail) {
    if (ok) {
        std::printf("PASS %s%s%s\n", name.c_str(), detail.empty() ? "" : " ", detail.c_str());
    } else {
        std::printf("FAIL %s: %s\n", name.c_str(), detail.c_str());
        ++g_failures;
    }
}

// Writes the shader into guest memory and dispatches it. Returns the result code.
int Run(Guest& g, const Test& t, std::string* err) {
    for (size_t i = 0; i < t.code.size(); ++i) g.A(kCodeAddr)[i] = t.code[i];
    GcnDispatch d;
    d.shader_addr = kCodeAddr;
    std::memcpy(d.user_sgpr, t.user, sizeof(d.user_sgpr));
    d.cfg = t.cfg;
    d.grid[0] = t.grid[0];
    d.grid[1] = t.grid[1];
    d.grid[2] = t.grid[2];
    char buf[1024] = {0};
    int rc = ps4_gcn_dispatch(&g.win, &d, buf, sizeof buf);
    *err = buf;
    if (g_print_msl && rc != -2) {
        GcnTranslation tr;
        if (ps4_gcn_translate_compute(t.code.data(), t.code.size(), t.cfg, &tr)) {
            std::printf("----- MSL -----\n%s---------------\n", tr.msl.c_str());
        }
    }
    return rc;
}

// Common prologue: v2 = global index (TGID_X * 64 + lane), with TGID in `tg`.
// Uses s[10] as scratch and VCC as carry.
void Prologue(std::vector<uint32_t>& p, uint32_t tg) {
    p.push_back(Sop2(kSop2MulI32, 10, tg, Int(64)));
    p.push_back(Vop2(kVop2AddI32, 2, 10, 0));  // v2 = s10 + v0 (carry to VCC)
}

// Output store of VGPR `data` at index v2 into V# at s[sr..sr+3].
void StoreIdx(std::vector<uint32_t>& p, uint32_t data, uint32_t sr) {
    Mubuf(p, kMubufStoreDword, 2, data, sr, Int(0), 0, false, true);
}

// ---------------------------------------------------------------------------
// Tests.
// ---------------------------------------------------------------------------

// Boot-structure test: (1) synthetic equivalent of the P3D boot compute shader
// with our own encodings. V# out at s[0:3], constants {count, value} at s[4:7],
// TGID_X in s8. Expect out[i] = value for i < count and untouched beyond.
void TestBootStructure(Guest& g) {
    std::string name = "boot-structure: out[i]=value for i<count, untouched beyond, exec=0 lanes do not store";
    Test t;
    std::vector<uint32_t>& p = t.code;
    p.push_back(Sop1(kSop1MovB32, 107, kLit));  // s_mov_b32 vcc_hi, literal
    p.push_back(0xb);
    p.push_back(Sop2(kSop2MulI32, 106, 8, Int(64)));  // s_mul_i32 vcc_lo, s8, 64
    p.push_back(Smrd(kSmrdBufferLoadDword, 8, 4, true, 0));  // s_buffer_load_dword s8, s[4:7], 0
    p.push_back(Vop2(kVop2AddI32, 0, kVcc, 0));  // v_add_i32 v0, vcc, vcc_lo, v0
    p.push_back(Sopp(kSoppWaitcnt, 0));
    p.push_back(Smrd(kSmrdBufferLoadDword, 4, 4, true, 1));  // s_buffer_load_dword s4, s[4:7], 1
    p.push_back(Sopp(kSoppWaitcnt, 0));
    p.push_back(Vop1(kVop1Mov, 1, 4));  // v_mov_b32 v1, s4
    p.push_back(Vopc(kVopcCmpxGtU32, 8, 0));  // v_cmpx_gt_u32 exec, s8, v0  (s8 > v0)
    // s_cbranch_execz end (branch over the store: 1 dword offset)
    p.push_back(Sopp(kSoppExecz, 1));
    Mubuf(p, kMubufStoreDword, 0, 1, 0, Int(0), 0, false, true);  // buffer_store_dword v1, v0, s[0:3], 0 idxen
    p.push_back(Sopp(kSoppEndpgm, 0));
    // The store is 2 dwords (MUBUF), so s_endpgm is 2 dwords past the execz target base.
    p[10] = Sopp(kSoppExecz, 2);

    g.Fill(kOutA, kSentinel, kOutElems);
    g.Fill(kConst, 0, 8);
    *g.A(kConst) = 100;
    *g.A(kConst + 4) = 0x1234abcdu;
    MakeV(&t.user[0], kOutA, 4, kOutElems);
    MakeV(&t.user[4], kConst, 0, 8);
    t.cfg.rsrc2 = Rsrc2(8, true);
    t.cfg.num_thread_x = 64;
    t.cfg.num_thread_y = 1;
    t.cfg.num_thread_z = 1;
    t.grid[0] = 2;
    std::string err;
    int rc = Run(g, t, &err);
    if (rc != 0) {
        Report(false, name, "dispatch rc=" + std::to_string(rc) + " " + err);
        return;
    }
    int bad = 0;
    for (uint32_t i = 0; i < kOutElems; ++i) {
        uint32_t want = i < 100 ? 0x1234abcdu : kSentinel;
        if (g.A(kOutA)[i] != want) {
            if (bad < 4) std::printf("  mismatch idx %u got %08x want %08x\n", i, g.A(kOutA)[i], want);
            ++bad;
        }
    }
    Report(bad == 0, name, bad ? std::to_string(bad) + " mismatches" : "(128 lanes, count=100)");
}

// Same program as the real boot shader dwords. Runs when the dwords are supplied.
void TestRealBootShader(Guest& g, const std::vector<uint32_t>& real) {
    std::string name = "real-boot-shader: translated and executed with synthetic V#/constants";
    Test t;
    t.code = real;
    g.Fill(kOutA, kSentinel, kOutElems);
    g.Fill(kConst, 0, 8);
    *g.A(kConst) = 100;
    *g.A(kConst + 4) = 0x77665544u;
    MakeV(&t.user[0], kOutA, 4, kOutElems);  // s2 = num_records = 256 (used as bound)
    MakeV(&t.user[4], kConst, 0, 8);
    t.cfg.rsrc2 = Rsrc2(8, true);
    t.cfg.num_thread_x = 64;
    t.grid[0] = 2;
    std::string err;
    int rc = Run(g, t, &err);
    if (rc != 0) {
        Report(false, name, "dispatch rc=" + std::to_string(rc) + " " + err);
        return;
    }
    int bad = 0;
    for (uint32_t i = 0; i < kOutElems; ++i) {
        uint32_t want = i < 100 ? 0x77665544u : kSentinel;
        if (g.A(kOutA)[i] != want) ++bad;
    }
    Report(bad == 0, name, bad ? std::to_string(bad) + " mismatches" : "(count=100, 128 lanes)");
}

// Loop with s_cbranch_scc1: s9 counts to 5, then stored.
void TestBranchLoop(Guest& g) {
    std::string name = "branch: s_cbranch_scc1 loop counts to 5";
    Test t;
    std::vector<uint32_t>& p = t.code;
    p.push_back(Sop1(kSop1MovB32, 9, Int(0)));           // 0: s9 = 0
    p.push_back(Sop2(kSop2AddU32, 9, 9, Int(1)));        // 1: s9 += 1   (loop head)
    p.push_back(Sopc(kSopcCmpLtU32, 9, Int(5)));         // 2: scc = s9 < 5
    p.push_back(Sopp(kSoppScc1, static_cast<uint32_t>(-3)));  // 3: if scc goto 1 (1 - 4)
    p.push_back(Vop1(kVop1Mov, 1, 9));                   // 4: v1 = s9
    p.push_back(Sop2(kSop2MulI32, 10, 8, Int(64)));      // 5: s10 = tgid*64
    p.push_back(Vop2(kVop2AddI32, 2, 10, 0));            // 6: v2 = s10 + v0
    StoreIdx(p, 1, 0);                                   // 7
    p.push_back(Sopp(kSoppEndpgm, 0));                   // 8
    g.Fill(kOutA, kSentinel, kOutElems);
    MakeV(&t.user[0], kOutA, 4, kOutElems);
    t.cfg.rsrc2 = Rsrc2(8, true);
    t.cfg.num_thread_x = 64;
    t.grid[0] = 2;
    std::string err;
    int rc = Run(g, t, &err);
    if (rc != 0) {
        Report(false, name, "dispatch rc=" + std::to_string(rc) + " " + err);
        return;
    }
    int bad = 0;
    for (uint32_t i = 0; i < 128; ++i) bad += g.A(kOutA)[i] != 5;
    Report(bad == 0, name, bad ? std::to_string(bad) + " mismatches" : "(128 lanes)");
}

// Carry chain: 64-bit add of a = 0xffffffff and b = 1 across v_add_i32/v_addc_u32.
void TestCarryChain(Guest& g) {
    std::string name = "carry-chain: 64-bit add 0xffffffff + 1 = 0x1_00000000 (v_add_i32/v_addc_u32)";
    Test t;
    std::vector<uint32_t>& p = t.code;
    // Constants: [0]=a_lo, [1]=b_lo, [2]=a_hi, [3]=b_hi
    // s20..s23 hold the constants (s8..s11 are the out-B V#).
    p.push_back(Smrd(kSmrdBufferLoadDword, 20, 4, true, 0));   // s20 = a_lo
    p.push_back(Smrd(kSmrdBufferLoadDword, 21, 4, true, 1));   // s21 = b_lo
    p.push_back(Smrd(kSmrdBufferLoadDword, 22, 4, true, 2));   // s22 = a_hi
    p.push_back(Smrd(kSmrdBufferLoadDword, 23, 4, true, 3));   // s23 = b_hi
    p.push_back(Sopp(kSoppWaitcnt, 0));
    p.push_back(Vop1(kVop1Mov, 4, 21));                        // v4 = b_lo
    p.push_back(Vop1(kVop1Mov, 5, 23));                        // v5 = b_hi
    p.push_back(Vop2(kVop2AddI32, 3, 20, 4));                  // v3 = a_lo + b_lo, VCC = carry
    p.push_back(Vop2(kVop2Addc, 6, 22, 5));                    // v6 = a_hi + b_hi + VCC
    p.push_back(Sop2(kSop2MulI32, 13, 12, Int(64)));           // s13 = tgid*64 (TGID in s12)
    p.push_back(Vop2(kVop2AddI32, 2, 13, 0));                  // v2 = gid (VCC write, ignored)
    StoreIdx(p, 3, 0);                                         // lo -> out A
    StoreIdx(p, 6, 8);                                         // hi -> out B (s8..s11)
    p.push_back(Sopp(kSoppEndpgm, 0));
    g.Fill(kOutA, kSentinel, kOutElems);
    g.Fill(kOutB, kSentinel, kOutElems);
    g.Fill(kConst, 0, 8);
    *g.A(kConst) = 0xffffffffu;
    *g.A(kConst + 4) = 1;
    *g.A(kConst + 8) = 0;
    *g.A(kConst + 12) = 0;
    MakeV(&t.user[0], kOutA, 4, kOutElems);
    MakeV(&t.user[4], kConst, 0, 16);
    MakeV(&t.user[8], kOutB, 4, kOutElems);
    t.cfg.rsrc2 = Rsrc2(12, true);
    t.cfg.num_thread_x = 64;
    t.grid[0] = 1;
    std::string err;
    int rc = Run(g, t, &err);
    if (rc != 0) {
        Report(false, name, "dispatch rc=" + std::to_string(rc) + " " + err);
        return;
    }
    int bad = 0;
    for (uint32_t i = 0; i < 64; ++i) bad += (g.A(kOutA)[i] != 0) + (g.A(kOutB)[i] != 1);
    Report(bad == 0, name, bad ? std::to_string(bad) + " mismatches" : "");
}

// Float: v_mad_f32 with neg/abs on src0, and v_rcp_f32 within 1 ulp.
void TestFloat(Guest& g) {
    std::string name = "float: v_mad_f32 with neg/abs is exact; v_rcp_f32 within 1 ulp of 1/3";
    Test t;
    std::vector<uint32_t>& p = t.code;
    p.push_back(Smrd(kSmrdBufferLoadDword, 13, 4, true, 0));   // s13 = -2.5
    p.push_back(Smrd(kSmrdBufferLoadDword, 14, 4, true, 1));   // s14 = 4.0
    p.push_back(Smrd(kSmrdBufferLoadDword, 15, 4, true, 2));   // s15 = 1.0
    p.push_back(Smrd(kSmrdBufferLoadDword, 16, 4, true, 3));   // s16 = 3.0
    p.push_back(Sopp(kSoppWaitcnt, 0));
    // v5 = -(|s13|) * s14 + s15 = -2.5 * 4 + 1 = -9.0 (abs bit 0, neg bit 0 on src0)
    Vop3(p, kVop3MadF32, 5, 1, 1, 13, 14, 15);
    p.push_back(Vop1(kVop1RcpF32, 6, 16));                     // v6 = 1 / 3.0
    p.push_back(Sop2(kSop2MulI32, 17, 12, Int(64)));           // s17 = tgid*64 (TGID in s12)
    p.push_back(Vop2(kVop2AddI32, 2, 17, 0));                  // v2 = gid
    StoreIdx(p, 5, 0);
    StoreIdx(p, 6, 8);
    p.push_back(Sopp(kSoppEndpgm, 0));
    g.Fill(kOutA, kSentinel, kOutElems);
    g.Fill(kOutB, kSentinel, kOutElems);
    g.Fill(kConst, 0, 8);
    float vals[4] = {-2.5f, 4.0f, 1.0f, 3.0f};
    std::memcpy(g.A(kConst), vals, sizeof vals);
    MakeV(&t.user[0], kOutA, 4, kOutElems);
    MakeV(&t.user[4], kConst, 0, 16);
    MakeV(&t.user[8], kOutB, 4, kOutElems);
    t.cfg.rsrc2 = Rsrc2(12, true);
    t.cfg.num_thread_x = 64;
    t.grid[0] = 1;
    std::string err;
    int rc = Run(g, t, &err);
    if (rc != 0) {
        Report(false, name, "dispatch rc=" + std::to_string(rc) + " " + err);
        return;
    }
    float mad;
    std::memcpy(&mad, g.A(kOutA), 4);
    float rcp;
    std::memcpy(&rcp, g.A(kOutB), 4);
    float want = 1.0f / 3.0f;
    uint32_t ulp = 0;
    uint32_t a, b;
    std::memcpy(&a, &rcp, 4);
    std::memcpy(&b, &want, 4);
    ulp = a > b ? a - b : b - a;
    bool ok = mad == -9.0f && ulp <= 1;
    char detail[160];
    std::snprintf(detail, sizeof detail, "mad=%g rcp=%.9g ulp_diff=%u", mad, rcp, ulp);
    Report(ok, name, detail);
}

// SMRD s_load_dwordx4 from a 64-bit address in an SGPR pair, immediate dword offset.
void TestSmrd(Guest& g) {
    std::string name = "smrd: s_load_dwordx4 from SGPR pair address, dword offset 2";
    Test t;
    std::vector<uint32_t>& p = t.code;
    p.push_back(Smrd(kSmrdLoadDwordx4, 16, 12, true, 2));      // s[16:19] = mem[base + 8 ..]
    p.push_back(Sopp(kSoppWaitcnt, 0));
    p.push_back(Vop1(kVop1Mov, 5, 19));                        // v5 = s19 (word 5)
    p.push_back(Vop1(kVop1Mov, 6, 16));                        // v6 = s16 (word 2)
    p.push_back(Sop2(kSop2MulI32, 20, 14, Int(64)));           // s20 = tgid*64 (TGID in s14)
    p.push_back(Vop2(kVop2AddI32, 2, 20, 0));
    StoreIdx(p, 5, 0);
    StoreIdx(p, 6, 8);
    p.push_back(Sopp(kSoppEndpgm, 0));
    g.Fill(kOutA, kSentinel, kOutElems);
    g.Fill(kOutB, kSentinel, kOutElems);
    for (uint32_t i = 0; i < 8; ++i) g.A(kConst)[i] = 100 + i;
    MakeV(&t.user[0], kOutA, 4, kOutElems);
    MakeV(&t.user[8], kOutB, 4, kOutElems);
    t.user[12] = static_cast<uint32_t>(kConst);
    t.user[13] = 0;
    t.cfg.rsrc2 = Rsrc2(14, true);
    t.cfg.num_thread_x = 64;
    t.grid[0] = 2;
    std::string err;
    int rc = Run(g, t, &err);
    if (rc != 0) {
        Report(false, name, "dispatch rc=" + std::to_string(rc) + " " + err);
        return;
    }
    int bad = 0;
    for (uint32_t i = 0; i < 128; ++i) bad += (g.A(kOutA)[i] != 105) + (g.A(kOutB)[i] != 102);
    Report(bad == 0, name, bad ? std::to_string(bad) + " mismatches" : "(expect 105 and 102)");
}

// Exec masking via s_and_saveexec_b64 and restore with s_mov_b64 exec.
void TestExecMask(Guest& g) {
    std::string name = "exec: s_and_saveexec_b64 / s_mov_b64 exec lane masking";
    Test t;
    std::vector<uint32_t>& p = t.code;
    p.push_back(Vop1(kVop1Mov, 1, Int(9)));                    // v1 = 9
    p.push_back(Vopc(kVopcCmpGtU32, 160, 0));                  // v_cmp_gt_u32 vcc, 32, v0  (lane < 32)
    p.push_back(Sop1(kSop1AndSaveexecB64, 20, kVcc));          // s[20:21] = exec; exec &= vcc
    p.push_back(Vop1(kVop1Mov, 1, Int(7)));                    // v1 = 7 under exec
    p.push_back(Sop1(kSop1MovB64, kExec, 20));                 // exec = s[20:21]
    p.push_back(Sop2(kSop2MulI32, 10, 8, Int(64)));
    p.push_back(Vop2(kVop2AddI32, 2, 10, 0));
    StoreIdx(p, 1, 0);
    p.push_back(Sopp(kSoppEndpgm, 0));
    g.Fill(kOutA, kSentinel, kOutElems);
    MakeV(&t.user[0], kOutA, 4, kOutElems);
    t.cfg.rsrc2 = Rsrc2(8, true);
    t.cfg.num_thread_x = 64;
    t.grid[0] = 2;
    std::string err;
    int rc = Run(g, t, &err);
    if (rc != 0) {
        Report(false, name, "dispatch rc=" + std::to_string(rc) + " " + err);
        return;
    }
    int bad = 0;
    for (uint32_t i = 0; i < 128; ++i) {
        uint32_t lane = i & 63;
        uint32_t want = lane < 32 ? 7u : 9u;
        bad += g.A(kOutA)[i] != want;
    }
    Report(bad == 0, name, bad ? std::to_string(bad) + " mismatches" : "(lanes<32 -> 7, others 9)");
}

// Negative path: store past the end of window A, using a V# outside both windows.
void TestOutOfWindow(Guest& g) {
    std::string name = "negative: store outside both guest windows is reported (no crash)";
    Test t;
    std::vector<uint32_t>& p = t.code;
    p.push_back(Vop1(kVop1Mov, 1, Int(3)));
    p.push_back(Sop2(kSop2MulI32, 10, 8, Int(64)));
    p.push_back(Vop2(kVop2AddI32, 2, 10, 0));
    StoreIdx(p, 1, 0);
    p.push_back(Sopp(kSoppEndpgm, 0));
    MakeV(&t.user[0], 0x20000000ull, 4, kOutElems);  // 512 MiB: outside window A (64 MiB)
    t.cfg.rsrc2 = Rsrc2(8, true);
    t.cfg.num_thread_x = 64;
    t.grid[0] = 1;
    std::string err;
    int rc = Run(g, t, &err);
    bool ok = rc == -6 && err.find("outside the windows") != std::string::npos && err.find("pc 3") != std::string::npos;
    Report(ok, name, "rc=" + std::to_string(rc) + " " + err);
}

// Negative path: a reserved SOP2 encoding (op 12) is a translation error.
void TestUnknownOpcode(Guest& g) {
    std::string name = "negative: unknown opcode is a translation error with pc and raw dwords";
    Test t;
    t.code = {Sop2(12, 9, 9, Int(1)), Sopp(kSoppEndpgm, 0)};
    t.cfg.rsrc2 = Rsrc2(0, false);
    t.cfg.num_thread_x = 64;
    std::string err;
    int rc = Run(g, t, &err);
    bool ok = rc == -2 && err.find("pc 0") != std::string::npos && err.find("raw 86") != std::string::npos &&
              err.find("SOP2 opcode 12") != std::string::npos;
    Report(ok, name, "rc=" + std::to_string(rc) + " " + err);
}

// Negative path: wave-wide vccz branch is rejected.
void TestVcczRejected(Guest& g) {
    std::string name = "negative: s_cbranch_vccz (wave-wide) is rejected";
    Test t;
    t.code = {Sopp(kSoppVccz, 0), Sopp(kSoppEndpgm, 0)};
    t.cfg.rsrc2 = Rsrc2(0, false);
    t.cfg.num_thread_x = 64;
    std::string err;
    int rc = Run(g, t, &err);
    bool ok = rc == -2 && err.find("not lane-local") != std::string::npos;
    Report(ok, name, "rc=" + std::to_string(rc) + " " + err);
}

// Negative path: s_barrier with a multi-wave workgroup is rejected.
void TestBarrierMultiWave(Guest& g) {
    std::string name = "negative: s_barrier with a 128-thread workgroup is rejected";
    Test t;
    t.code = {Sopp(10, 0), Sopp(kSoppEndpgm, 0)};  // s_barrier (op 10)
    t.cfg.rsrc2 = Rsrc2(0, false);
    t.cfg.num_thread_x = 128;
    std::string err;
    int rc = Run(g, t, &err);
    bool ok = rc == -2 && err.find("s_barrier") != std::string::npos;
    Report(ok, name, "rc=" + std::to_string(rc) + " " + err);
}

// Window B: the same store path with the output V# inside 0x10_0000_0000.
void TestWindowB(Guest& g) {
    std::string name = "window-b: store to guest 0x10_0000_1000 through the second window";
    Test t;
    std::vector<uint32_t>& p = t.code;
    p.push_back(Vop1(kVop1Mov, 1, Int(42)));
    p.push_back(Sop2(kSop2MulI32, 10, 8, Int(64)));
    p.push_back(Vop2(kVop2AddI32, 2, 10, 0));
    StoreIdx(p, 1, 0);
    p.push_back(Sopp(kSoppEndpgm, 0));
    std::memset(g.B(kWinBBase + 0x1000), 0, 64 * 4);
    MakeV(&t.user[0], kWinBBase + 0x1000, 4, 64);
    t.cfg.rsrc2 = Rsrc2(8, true);
    t.cfg.num_thread_x = 64;
    t.grid[0] = 1;
    std::string err;
    int rc = Run(g, t, &err);
    if (rc != 0) {
        Report(false, name, "dispatch rc=" + std::to_string(rc) + " " + err);
        return;
    }
    int bad = 0;
    for (uint32_t i = 0; i < 64; ++i) bad += g.B(kWinBBase + 0x1000)[i] != 42;
    Report(bad == 0, name, bad ? std::to_string(bad) + " mismatches" : "");
}

// Descriptor padding: dword 1 bits 8..15 are not address bits. A V# whose padding holds
// 0x70 (the P3D boot descriptor shape: base 0x1059c41000 with 0x70 above bit 39) must still
// address window B. Reading the padding as base bits sends the store to 0x70_1000_1000.
void TestVPaddingIgnored(Guest& g) {
    std::string name = "descriptor-padding: V# padding bits 40..47 do not move the base";
    Test t;
    std::vector<uint32_t>& p = t.code;
    p.push_back(Vop1(kVop1Mov, 1, Int(42)));
    p.push_back(Sop2(kSop2MulI32, 10, 8, Int(64)));
    p.push_back(Vop2(kVop2AddI32, 2, 10, 0));
    StoreIdx(p, 1, 0);
    p.push_back(Sopp(kSoppEndpgm, 0));
    std::memset(g.B(kWinBBase + 0x2000), 0, 64 * 4);
    MakeVPad(&t.user[0], kWinBBase + 0x2000, 4, 64, 0x70);
    t.cfg.rsrc2 = Rsrc2(8, true);
    t.cfg.num_thread_x = 64;
    t.grid[0] = 1;
    std::string err;
    int rc = Run(g, t, &err);
    if (rc != 0) {
        Report(false, name, "dispatch rc=" + std::to_string(rc) + " " + err);
        return;
    }
    int bad = 0;
    for (uint32_t i = 0; i < 64; ++i) bad += g.B(kWinBBase + 0x2000)[i] != 42;
    Report(bad == 0, name, bad ? std::to_string(bad) + " mismatches, first " + std::to_string(g.B(kWinBBase + 0x2000)[0]) : "");
}

// Padding does not rescue a real out-of-window base: 0x20_0000_0000 with garbage padding
// still fails closed at the store pc.
void TestVPaddingOutside(Guest& g) {
    std::string name = "negative: out-of-window V# base with padding garbage is reported";
    Test t;
    std::vector<uint32_t>& p = t.code;
    p.push_back(Vop1(kVop1Mov, 1, Int(3)));
    p.push_back(Sop2(kSop2MulI32, 10, 8, Int(64)));
    p.push_back(Vop2(kVop2AddI32, 2, 10, 0));
    StoreIdx(p, 1, 0);
    p.push_back(Sopp(kSoppEndpgm, 0));
    MakeVPad(&t.user[0], 0x2000000000ull, 4, kOutElems, 0x70);
    t.cfg.rsrc2 = Rsrc2(8, true);
    t.cfg.num_thread_x = 64;
    t.grid[0] = 1;
    std::string err;
    int rc = Run(g, t, &err);
    bool ok = rc == -6 && err.find("outside the windows") != std::string::npos;
    Report(ok, name, "rc=" + std::to_string(rc) + " " + err);
}

// Arithmetic batch: one lane-independent result per op, stored at byte offsets via offen.
void TestAluBatch(Guest& g) {
    std::string name = "alu-batch: mul_lo/bfe/sad/pkrtz/bcnt/lshl/cvt/movk match host results";
    Test t;
    std::vector<uint32_t>& p = t.code;
    p.push_back(Sop1(kSop1MovB32, 30, kLit)); p.push_back(0x10001u);      // s30 = 0x10001
    p.push_back(Sop1(kSop1MovB32, 31, kLit)); p.push_back(0xabcd1234u);   // s31 = 0xabcd1234
    Vop3(p, 361, 11, 0, 0, 30, 30, 0);                                  // v_mul_lo_u32 v11, s30, s30
    Vop3(p, 328, 12, 0, 0, 31, Int(8), Int(8));                         // v_bfe_u32 v12, s31, 8, 8
    Vop3(p, 349, 13, 0, 0, 31, 30, Int(10));                            // v_sad_u32 v13, s31, s30, 10
    p.push_back(Vop1(kVop1Mov, 20, 244));                               // v20 = 2.0
    p.push_back(Vop2(47, 14, 242, 20));                                 // v_cvt_pkrtz_f16_f32 v14, 1.0, v20
    p.push_back(Vop1(kVop1Mov, 21, Int(5)));                            // v21 = 5
    p.push_back(Vop2(34, 15, 31, 21));                                  // v_bcnt_u32_b32 v15, s31, v21
    p.push_back(Sop2(30, 32, 31, Int(4)));                              // s_lshl_b32 s32, s31, 4
    p.push_back(Vop1(kVop1CvtF32I32, 16, 199));                         // v_cvt_f32_i32 v16, -7
    p.push_back(Sopk(kSopkMovkI32, 33, 0xffff));                        // s_movk_i32 s33, -1
    p.push_back(Vop1(kVop1Mov, 17, 33));                                // v17 = s33
    p.push_back(Vop1(kVop1Mov, 18, 32));                                // v18 = s32
    const uint32_t srcs[9] = {11, 12, 13, 14, 15, 18, 16, 17, 0};
    for (uint32_t k = 0; k < 8; ++k) {
        p.push_back(Vop1(kVop1Mov, 10, kLit));                          // v10 = byte offset 4k
        p.push_back(4 * k);
        Mubuf(p, kMubufStoreDword, 10, srcs[k], 0, Int(0), 0, true, false);
    }
    p.push_back(Sopp(kSoppEndpgm, 0));
    g.Fill(kOutA, kSentinel, 16);
    MakeV(&t.user[0], kOutA, 0, 1024);
    t.cfg.rsrc2 = Rsrc2(4, false);
    t.cfg.num_thread_x = 64;
    t.grid[0] = 1;
    std::string err;
    int rc = Run(g, t, &err);
    if (rc != 0) {
        Report(false, name, "dispatch rc=" + std::to_string(rc) + " " + err);
        return;
    }
    const uint32_t a = 0xabcd1234u;
    uint32_t want[8] = {
        0x10001u * 0x10001u,
        (a >> 8) & 0xff,
        (a - 0x10001u) + 10u,
        0x40003c00u,
        static_cast<uint32_t>(__builtin_popcount(a)) + 5u,
        a << 4,
        0,
        0xffffffffu,
    };
    float m7 = -7.0f;
    std::memcpy(&want[6], &m7, 4);
    int bad = 0;
    for (uint32_t k = 0; k < 8; ++k) {
        if (g.A(kOutA)[k] != want[k]) {
            if (bad < 4) std::printf("  alu %u got %08x want %08x\n", k, g.A(kOutA)[k], want[k]);
            ++bad;
        }
    }
    Report(bad == 0, name, bad ? std::to_string(bad) + " mismatches" : "(8 results)");
}

std::vector<uint32_t> ParseHex(const char* text) {
    std::vector<uint32_t> out;
    const char* p = text;
    while (*p) {
        while (*p == ' ' || *p == '\n' || *p == '\t') ++p;
        if (!*p) break;
        char* end = nullptr;
        unsigned long v = std::strtoul(p, &end, 16);
        if (end == p) break;
        out.push_back(static_cast<uint32_t>(v));
        p = end;
    }
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        const char* real_hex = nullptr;
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], "--print-msl") == 0) g_print_msl = true;
            else real_hex = argv[i];
        }
        Guest g;
        if (!g.Init()) {
            std::printf("FAIL setup: mmap failed\n");
            return 1;
        }
        TestBootStructure(g);
        if (real_hex) {
            std::vector<uint32_t> real = ParseHex(real_hex);
            if (real.empty()) {
                Report(false, "real-boot-shader: parse", "no dwords");
            } else {
                TestRealBootShader(g, real);
            }
        }
        TestBranchLoop(g);
        TestAluBatch(g);
        TestCarryChain(g);
        TestFloat(g);
        TestSmrd(g);
        TestExecMask(g);
        TestWindowB(g);
        TestVPaddingIgnored(g);
        TestVPaddingOutside(g);
        TestOutOfWindow(g);
        TestUnknownOpcode(g);
        TestVcczRejected(g);
        TestBarrierMultiWave(g);
        std::printf("%s: %d failure(s)\n", g_failures ? "FIXTURE FAILED" : "FIXTURE PASSED", g_failures);
        return g_failures ? 1 : 0;
    }
}
