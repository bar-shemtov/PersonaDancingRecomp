// SPDX-License-Identifier: GPL-2.0-or-later
// Fixture for the gfx (VS/PS) GCN -> MSL translator. Built by gcn_gfx_test.py together
// with ps4_gcn_msl.mm and ps4_gpu_tiling.c.
//
// Arguments: <common_prelude.msl> <manifest> [print_msl_dir]
//
// The manifest lists captured programs (see gcn_gfx_test.py). Their code is read from
// the local dump at runtime; nothing from the dump is written into the repository.

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <sys/mman.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <random>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "ps4_gcn_msl.h"
#include "ps4_gpu_tiling.h"

namespace {

// Host-side RGBA value for the reference computations.
struct float4 {
    float x, y, z, w;
    float4(float a = 0.0f, float b = 0.0f, float c = 0.0f, float d = 0.0f) : x(a), y(b), z(c), w(d) {}
};

float4 operator*(float4 a, float s) { return float4(a.x * s, a.y * s, a.z * s, a.w * s); }
float4 operator+(float4 a, float4 b) { return float4(a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w); }

int g_pass = 0;
int g_fail = 0;
std::string g_common;

void Report(bool ok, const std::string& text) {
    if (ok) {
        ++g_pass;
        std::printf("PASS %s\n", text.c_str());
    } else {
        ++g_fail;
        std::printf("FAIL %s\n", text.c_str());
    }
    std::fflush(stdout);
}

std::string ReadFile(const std::string& path, bool* ok) {
    std::ifstream in(path, std::ios::binary);
    *ok = static_cast<bool>(in);
    if (!*ok) return std::string();
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::vector<std::string> Split(const std::string& line) {
    std::vector<std::string> out;
    std::istringstream is(line);
    std::string tok;
    while (is >> tok) out.push_back(tok);
    return out;
}

// Guest memory: window A [0, 16 MiB) and window B [0x10_0000_0000, +2 GiB), both lazily
// zero-filled anonymous mappings.
struct Guest {
    uint8_t* a = nullptr;
    uint8_t* b = nullptr;
    uint64_t a_size = 16ull << 20;
    uint64_t b_base = 0x1000000000ull;
    uint64_t b_size = 2ull << 30;

    bool Init() {
        a = static_cast<uint8_t*>(mmap(nullptr, a_size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0));
        b = static_cast<uint8_t*>(mmap(nullptr, b_size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE, -1, 0));
        return a != MAP_FAILED && b != MAP_FAILED && a && b;
    }

    GcnGuestWindows Windows() const {
        GcnGuestWindows w;
        w.a_host = a;
        w.a_base = 0;
        w.a_size = a_size;
        w.b_host = b;
        w.b_base = b_base;
        w.b_size = b_size;
        return w;
    }

    // Copies bytes to a guest address (A or B window). Returns false outside both windows.
    bool Write(uint64_t addr, const void* data, size_t n) {
        if (addr < a_size && n <= a_size - addr) {
            std::memcpy(a + addr, data, n);
            return true;
        }
        if (addr >= b_base && addr - b_base < b_size && n <= b_size - (addr - b_base)) {
            std::memcpy(b + (addr - b_base), data, n);
            return true;
        }
        return false;
    }
};

std::string Compose(const std::string& common, const std::string& translated) {
    std::string src = "#include <metal_stdlib>\nusing namespace metal;\n";
    src += ps4_tiling_msl_source();
    src += "\n";
    src += common;
    src += "\n";
    src += translated;
    return src;
}

// Name of the translated entry point: gcn_vs_<hash> or gcn_ps_<hash>.
std::string EntryName(const std::string& msl, const char* prefix) {
    size_t p = msl.find(prefix);
    if (p == std::string::npos) return std::string();
    size_t e = p + std::strlen(prefix);
    while (e < msl.size() && std::isxdigit(static_cast<unsigned char>(msl[e]))) ++e;
    return msl.substr(p, e - p);
}

// Compiles the composed library with a trivial kernel that calls the entry point with
// dummy arguments (so the call signature and types are checked by Metal too).
bool CompileWithKernel(const std::string& src, std::string* why) {
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    if (!dev) {
        *why = "no Metal device";
        return false;
    }
    NSError* err = nil;
    id<MTLLibrary> lib = [dev newLibraryWithSource:[NSString stringWithUTF8String:src.c_str()]
                                           options:nil
                                             error:&err];
    if (!lib) {
        *why = err ? std::string([[err localizedDescription] UTF8String]) : std::string("compile failed");
        return false;
    }
    return true;
}

std::string VsKernel(const std::string& entry, uint32_t param_count) {
    uint32_t np = param_count ? param_count : 1;
    std::string k;
    k += "kernel void smoke_vs(device uint *errc [[buffer(0)]], device uchar *a [[buffer(1)]],\n"
         "                     device uchar *b [[buffer(2)]], device float4 *out [[buffer(3)]]) {\n";
    k += "    GcnUserData ud;\n    for (uint i = 0u; i < 16u; ++i) ud.s[i] = 0u;\n";
    k += "    GcnWindows w;\n    w.a = a;\n    w.b = b;\n    w.a_size = 0ul;\n    w.b_base = 0ul;\n    w.b_size = 0ul;\n";
    k += "    GcnErr e;\n    e.count = (device atomic_uint *)errc;\n    e.first = errc + 1;\n";
    k += "    float4 pos = float4(0.0f);\n    float4 params[" + std::to_string(np) + "];\n";
    k += "    for (uint i = 0u; i < " + std::to_string(np) + "u; ++i) params[i] = float4(0.0f);\n";
    k += "    bool ok = " + entry + "(0u, ud, w, e, pos, params);\n";
    k += "    out[0] = pos;\n    out[1] = params[0];\n    out[2] = float4(ok ? 1.0f : 0.0f);\n}\n";
    return k;
}

std::string PsKernel(const std::string& entry) {
    std::string k;
    k += "kernel void smoke_ps(device uint *errc [[buffer(0)]], device uchar *a [[buffer(1)]],\n"
         "                     device uchar *b [[buffer(2)]], device float4 *out [[buffer(3)]],\n"
         "                     device const float4 *attr [[buffer(4)]]) {\n";
    k += "    GcnUserData ud;\n    for (uint i = 0u; i < 16u; ++i) ud.s[i] = 0u;\n";
    k += "    GcnWindows w;\n    w.a = a;\n    w.b = b;\n    w.a_size = 0ul;\n    w.b_base = 0ul;\n    w.b_size = 0ul;\n";
    k += "    GcnErr e;\n    e.count = (device atomic_uint *)errc;\n    e.first = errc + 1;\n";
    k += "    GcnPsIn in;\n    in.ij = float2(0.25f, 0.25f);\n    in.frag_xy = float2(0.5f, 0.5f);\n";
    k += "    in.frag_z = 0.0f;\n    in.frag_w = 1.0f;\n    in.front_face = true;\n    in.helper = false;\n";
    k += "    in.attr0 = attr;\n    in.attr1 = attr;\n    in.attr2 = attr;\n";
    k += "    float4 mrt[8];\n    for (uint i = 0u; i < 8u; ++i) mrt[i] = float4(0.0f);\n";
    k += "    bool ok = " + entry + "(in, ud, w, e, mrt);\n";
    k += "    for (uint i = 0u; i < 8u; ++i) out[i] = mrt[i];\n    out[8] = float4(ok ? 1.0f : 0.0f);\n}\n";
    return k;
}

void WriteFile(const std::string& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
}

// Captured-shader smoke: translate each manifest program and compile it with Metal.
void RunSmoke(const std::string& common, const std::string& manifest_path, const std::string& print_dir) {
    bool ok = false;
    std::string manifest = ReadFile(manifest_path, &ok);
    if (!ok) {
        std::printf("note: manifest unreadable, smoke skipped\n");
        return;
    }
    Guest guest;
    if (!guest.Init()) {
        Report(false, "smoke guest windows mmap");
        return;
    }
    std::istringstream lines(manifest);
    std::string line;
    while (std::getline(lines, line)) {
        std::vector<std::string> t = Split(line);
        if (t.size() < 6) continue;
        const std::string stage = t[0];
        const std::string name = t[1] + " " + t[2];  // draw and program address
        bool code_ok = false;
        std::string code = ReadFile(t[3], &code_ok);
        if (!code_ok || code.size() < 4) {
            Report(false, "smoke " + stage + " " + name + ": code file unreadable");
            continue;
        }
        GcnGfxStageConfig cfg;
        cfg.rsrc1 = static_cast<uint32_t>(std::stoul(t[4], nullptr, 0));
        cfg.rsrc2 = static_cast<uint32_t>(std::stoul(t[5], nullptr, 0));
        for (int i = 0; i < 16 && 6 + i < static_cast<int>(t.size()); ++i) {
            cfg.user_sgpr[i] = static_cast<uint32_t>(std::stoul(t[6 + i], nullptr, 0));
        }
        uint64_t addr = std::stoull(t[2], nullptr, 0);
        if (!guest.Write(addr, code.data(), code.size())) {
            Report(false, "smoke " + stage + " " + name + ": program does not fit the guest windows");
            continue;
        }
        char err[512] = {0};
        std::string msl;
        uint32_t param_count = 0;
        int rc;
        if (stage == "vs") {
            // Fetch shader bytes (dumped at the draw's ud0/ud1) are placed at their address.
            if (t.size() >= 24) {
                bool fok = false;
                std::string fetch = t[22] == "-" ? std::string() : ReadFile(t[22], &fok);
                uint64_t fa = std::stoull(t[23], nullptr, 0);
                if (!fetch.empty() && fok) guest.Write(fa, fetch.data(), fetch.size());
            }
            char* out = nullptr;
            GcnVsInfo info;
            rc = ps4_gcn_translate_vs(new GcnGuestWindows(guest.Windows()), addr, &cfg, &out, &info, err, sizeof err);
            if (rc == 0) {
                msl = out;
                param_count = info.param_count;
            }
            std::free(out);
        } else {
            // PS: ENA, ADDR, NUM_INTERP, COL_FORMAT, then 32 SPI_PS_INPUT_CNTL values.
            cfg.spi_ps_input_ena = static_cast<uint32_t>(std::stoul(t[22], nullptr, 0));
            cfg.spi_ps_input_addr = static_cast<uint32_t>(std::stoul(t[23], nullptr, 0));
            cfg.spi_ps_in_control = static_cast<uint32_t>(std::stoul(t[24], nullptr, 0));
            cfg.spi_shader_col_format = static_cast<uint32_t>(std::stoul(t[25], nullptr, 0));
            for (int i = 0; i < 32 && 26 + i < static_cast<int>(t.size()); ++i) {
                cfg.spi_ps_input_cntl[i] = static_cast<uint32_t>(std::stoul(t[26 + i], nullptr, 0));
            }
            char* out = nullptr;
            GcnPsInfo info;
            rc = ps4_gcn_translate_ps(new GcnGuestWindows(guest.Windows()), addr, &cfg, &out, &info, err, sizeof err);
            if (rc == 0) msl = out;
            std::free(out);
        }
        std::string label = "smoke " + stage + " " + name;
        if (rc != 0) {
            Report(false, label + ": translate: " + err);
            continue;
        }
        std::string entry = EntryName(msl, stage == "vs" ? "gcn_vs_" : "gcn_ps_");
        std::string kernel = stage == "vs" ? VsKernel(entry, param_count) : PsKernel(entry);
        std::string src = Compose(common, msl + kernel);
        if (!print_dir.empty()) WriteFile(print_dir + "/" + stage + "_" + t[2] + ".metal", src);
        std::string why;
        if (!CompileWithKernel(src, &why)) {
            Report(false, label + ": metal compile: " + why.substr(0, 300));
            continue;
        }
        Report(true, label + ": translated " + std::to_string(msl.size()) + " bytes, compiled, entry " + entry +
                         (stage == "vs" ? ", param_count " + std::to_string(param_count) : std::string()));
    }
}

// ---------------------------------------------------------------------------
// Synthetic execution tests. Programs are hand-encoded (no game bytes). Expected values
// come from CPU arithmetic and from the C tiling oracle (ps4_tiling_tile and
// ps4_tiling_element_offset), which is independent of the MSL port.
// ---------------------------------------------------------------------------

constexpr uint64_t kWinA = 16ull << 20;

uint32_t Bits(float f) {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    return b;
}

float FromBits(uint32_t b) {
    float f;
    std::memcpy(&f, &b, 4);
    return f;
}

// Hand-encoded instruction helpers (GFX7 encodings, see gcn-pm4-reference.md).
uint32_t VMovImmW0(uint32_t vdst) { return 0x7E000000u | (vdst << 17) | (1u << 9) | 255u; }
uint32_t VMovInlineW0(uint32_t vdst, uint32_t code) { return 0x7E000000u | (vdst << 17) | (1u << 9) | code; }
uint32_t VMulLitW0(uint32_t vdst, uint32_t vsrc1) { return (8u << 25) | (vdst << 17) | (vsrc1 << 9) | 255u; }
uint32_t Interp(uint32_t op, uint32_t vdst, uint32_t attr, uint32_t chan, uint32_t vsrc) {
    return 0xC8000000u | (vdst << 18) | (op << 16) | (attr << 10) | (chan << 8) | vsrc;
}
uint32_t CmpxLtF32W0(uint32_t src0, uint32_t vsrc1) { return 0x7C000000u | (17u << 17) | (vsrc1 << 9) | src0; }
// EXP: returns w0, w1. src[] are VGPR indices.
void Exp(uint32_t en, uint32_t target, bool compr, const uint32_t src[4], uint32_t* w0, uint32_t* w1) {
    *w0 = 0xF8000000u | en | (target << 4) | (compr ? 0x400u : 0u) | 0x800u | 0x1000u;
    *w1 = src[0] | (src[1] << 8) | (src[2] << 16) | (src[3] << 24);
}
// MIMG: op, dmask, unorm, vaddr, vdata, srsrc (SGPR), ssamp (SGPR).
void Mimg(uint32_t op, uint32_t dmask, bool unorm, uint32_t vaddr, uint32_t vdata, uint32_t srsrc, uint32_t ssamp,
          uint32_t* w0, uint32_t* w1) {
    *w0 = 0xF0000000u | (dmask << 8) | (unorm ? 0x1000u : 0u) | (op << 18);
    *w1 = vaddr | (vdata << 8) | ((srsrc / 4) << 16) | ((ssamp / 4) << 21);
}
const uint32_t kEndpgm = 0xBF810000u;

// Translated program with its context.
struct Program {
    std::string msl;
    std::string entry;
    uint32_t param_count = 0;
};

bool TranslateVs(Guest& g, const std::vector<uint32_t>& code, uint64_t addr, const GcnGfxStageConfig& cfg, Program* p,
                 std::string* err) {
    std::memcpy(g.a + addr, code.data(), code.size() * 4);
    GcnGuestWindows w;
    w.a_host = g.a;
    w.a_base = 0;
    w.a_size = kWinA;
    w.b_host = g.b;
    w.b_base = g.b_base;
    w.b_size = 0;
    char e[512] = {0};
    char* out = nullptr;
    GcnVsInfo info;
    if (ps4_gcn_translate_vs(&w, addr, &cfg, &out, &info, e, sizeof e) != 0) {
        *err = e;
        return false;
    }
    p->msl = out;
    std::free(out);
    p->entry = EntryName(p->msl, "gcn_vs_");
    p->param_count = info.param_count;
    return true;
}

bool TranslatePs(Guest& g, const std::vector<uint32_t>& code, uint64_t addr, const GcnGfxStageConfig& cfg, Program* p,
                 std::string* err) {
    std::memcpy(g.a + addr, code.data(), code.size() * 4);
    GcnGuestWindows w;
    w.a_host = g.a;
    w.a_base = 0;
    w.a_size = kWinA;
    w.b_host = g.b;
    w.b_base = g.b_base;
    w.b_size = 0;
    char e[512] = {0};
    char* out = nullptr;
    GcnPsInfo info;
    if (ps4_gcn_translate_ps(&w, addr, &cfg, &out, &info, e, sizeof e) != 0) {
        *err = e;
        return false;
    }
    p->msl = out;
    std::free(out);
    p->entry = EntryName(p->msl, "gcn_ps_");
    return true;
}

// Test kernels. Every test uses the same window A binding (16 MiB) and error buffer.
std::string VsTestKernel(const std::string& entry, uint32_t np) {
    std::string k;
    k += "kernel void t_vs(device const uint *vids [[buffer(0)]], device float4 *out [[buffer(1)]],\n"
         "                 device float4 *par [[buffer(2)]], device uchar *a [[buffer(3)]],\n"
         "                 device uint *err [[buffer(4)]], constant uint *udw [[buffer(5)]],\n"
         "                 uint gid [[thread_position_in_grid]]) {\n";
    k += "    GcnUserData ud;\n    for (uint i = 0u; i < 16u; ++i) ud.s[i] = udw[i];\n";
    k += "    GcnWindows w;\n    w.a = a;\n    w.b = a;\n    w.a_size = 16777216ul;\n    w.b_base = 0x1000000000ul;\n    w.b_size = 0ul;\n";
    k += "    GcnErr e;\n    e.count = (device atomic_uint *)err;\n    e.first = err + 1;\n";
    k += "    float4 pos = float4(0.0f);\n    float4 params[" + std::to_string(np ? np : 1) + "];\n";
    k += "    for (uint i = 0u; i < " + std::to_string(np ? np : 1) + "u; ++i) params[i] = float4(0.0f);\n";
    k += "    bool ok = " + entry + "(vids[gid], ud, w, e, pos, params);\n";
    k += "    out[gid] = ok ? pos : float4(-1000.0f);\n";
    k += "    par[gid] = ok ? params[0] : float4(-1000.0f);\n}\n";
    return k;
}

std::string PsTestKernel(const std::string& entry) {
    std::string k;
    k += "kernel void t_ps(device const float4 *pix [[buffer(0)]], device const uint *helper [[buffer(1)]],\n"
         "                 device float4 *out [[buffer(2)]], device uint *okout [[buffer(3)]],\n"
         "                 device uchar *a [[buffer(4)]], device uint *err [[buffer(5)]],\n"
         "                 constant uint *udw [[buffer(6)]], device const float4 *at0 [[buffer(7)]],\n"
         "                 device const float4 *at1 [[buffer(8)]], device const float4 *at2 [[buffer(9)]],\n"
         "                 uint gid [[thread_position_in_grid]]) {\n";
    k += "    GcnUserData ud;\n    for (uint i = 0u; i < 16u; ++i) ud.s[i] = udw[i];\n";
    k += "    GcnWindows w;\n    w.a = a;\n    w.b = a;\n    w.a_size = 16777216ul;\n    w.b_base = 0x1000000000ul;\n    w.b_size = 0ul;\n";
    k += "    GcnErr e;\n    e.count = (device atomic_uint *)err;\n    e.first = err + 1;\n";
    k += "    GcnPsIn in;\n    in.ij = pix[gid].xy;\n    in.frag_xy = pix[gid].zw;\n    in.frag_z = 0.0f;\n    in.frag_w = 1.0f;\n";
    k += "    in.front_face = false;\n    in.helper = helper[gid] != 0u;\n    in.attr0 = at0;\n    in.attr1 = at1;\n    in.attr2 = at2;\n";
    k += "    float4 mrt[8];\n    for (uint i = 0u; i < 8u; ++i) mrt[i] = float4(0.0f);\n";
    k += "    bool ok = " + entry + "(in, ud, w, e, mrt);\n";
    k += "    for (uint i = 0u; i < 8u; ++i) out[gid * 8u + i] = mrt[i];\n    okout[gid] = ok ? 1u : 0u;\n}\n";
    return k;
}

// Runs one kernel over n threads (threadgroup = tg) and returns the buffers' contents.
struct Runner {
    id<MTLDevice> dev = nil;
    id<MTLCommandQueue> queue = nil;

    bool Init() {
        dev = MTLCreateSystemDefaultDevice();
        if (!dev) return false;
        queue = [dev newCommandQueue];
        return queue != nil;
    }

    id<MTLComputePipelineState> Pipeline(const std::string& src, const char* kname, std::string* why) {
        NSError* err = nil;
        id<MTLLibrary> lib = [dev newLibraryWithSource:[NSString stringWithUTF8String:src.c_str()] options:nil error:&err];
        if (!lib) {
            *why = err ? std::string([[err localizedDescription] UTF8String]) : std::string("compile failed");
            return nil;
        }
        id<MTLFunction> fn = [lib newFunctionWithName:[NSString stringWithUTF8String:kname]];
        if (!fn) {
            *why = "kernel not found";
            return nil;
        }
        id<MTLComputePipelineState> ps = [dev newComputePipelineStateWithFunction:fn error:&err];
        if (!ps) *why = err ? std::string([[err localizedDescription] UTF8String]) : std::string("pso failed");
        return ps;
    }

    id<MTLBuffer> Buf(const void* p, size_t n) {
        if (!p) return [dev newBufferWithLength:n options:MTLResourceStorageModeShared];
        return [dev newBufferWithBytes:p length:n options:MTLResourceStorageModeShared];
    }

    bool Run(id<MTLComputePipelineState> ps, NSArray* bufs, NSUInteger n, NSUInteger tg) {
        id<MTLCommandBuffer> cb = [queue commandBuffer];
        id<MTLComputeCommandEncoder> enc = [cb computeCommandEncoder];
        [enc setComputePipelineState:ps];
        for (NSUInteger i = 0; i < [bufs count]; ++i) [enc setBuffer:bufs[i] offset:0 atIndex:i];
        [enc dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(tg, 1, 1)];
        [enc endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        return [cb status] == MTLCommandBufferStatusCompleted;
    }
};

bool Near(float a, float b, float tol = 1e-5f) {
    return std::fabs(a - b) <= tol;
}

std::string V4(const float* v) {
    char b[160];
    std::snprintf(b, sizeof b, "(%g,%g,%g,%g)", v[0], v[1], v[2], v[3]);
    return b;
}

// T# (8 dwords) for a tiled 2D image; base is a 256-byte aligned guest address.
void MakeTsharp(uint32_t* t, uint64_t base, uint32_t dfmt, uint32_t nfmt, uint32_t w, uint32_t h, uint32_t pitch,
                uint32_t tiling, uint32_t dst) {
    uint64_t b8 = base >> 8;
    t[0] = static_cast<uint32_t>(b8);
    t[1] = static_cast<uint32_t>((b8 >> 32) & 0x3f) | (dfmt << 20) | (nfmt << 26);
    t[2] = (w - 1) | ((h - 1) << 14);
    t[3] = dst | (tiling << 20) | (9u << 28);
    t[4] = (pitch - 1) << 13;
    t[5] = t[6] = t[7] = 0;
}

// S# (4 dwords): clamp_x/y mode, mag/min filter (0 point, 1 bilinear), border type.
void MakeSsharp(uint32_t* s, uint32_t clamp_xy, uint32_t mag, uint32_t min, uint32_t border) {
    s[0] = clamp_xy | (clamp_xy << 3);
    s[1] = 0xfffu << 12;
    s[2] = (mag << 20) | (min << 22);
    s[3] = border << 30;
}

// Fills a tiled surface in guest memory from linear RGBA8 texels via the C oracle.
bool PlaceTiled8888(Guest& g, uint64_t base, uint32_t w, uint32_t h, uint32_t pitch,
                    const std::vector<uint32_t>& linear_bytes_rgba, std::string* why) {
    Ps4TiledSurface s;
    int rc = ps4_tiling_surface_init(&s, 10, 32, pitch, h, 1);
    if (rc != PS4_TILING_OK) {
        *why = std::string("tiling init: ") + ps4_tiling_error_string(rc);
        return false;
    }
    std::vector<uint8_t> lin(static_cast<size_t>(pitch) * h * 4, 0);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            std::memcpy(&lin[(static_cast<size_t>(y) * pitch + x) * 4], &linear_bytes_rgba[(y * w + x)], 4);
        }
    }
    std::vector<uint8_t> tiled(static_cast<size_t>(s.size_bytes), 0);
    if (ps4_tiling_tile(&s, lin.data(), pitch * 4, tiled.data()) != PS4_TILING_OK) {
        *why = "tiling tile failed";
        return false;
    }
    return g.Write(base, tiled.data(), tiled.size());
}

// ---- VS fetch-shader test ----
void TestVsFetch(Guest& g, Runner& r) {
    const uint64_t kProg = 0x1000, kFetch = 0x2000, kTable = 0x3000, kPos = 0x4000, kCol = 0x5000;
    // V#0: positions (32_32_32 FLOAT, stride 16, R,G,B,1). V#1: colors (8_8_8_8 UNORM, ABGR).
    uint32_t vs0[4] = {static_cast<uint32_t>(kPos), 16u << 16, 3u, 0x6F3ACu};
    uint32_t vs1[4] = {static_cast<uint32_t>(kCol), 4u << 16, 3u, 0x50977u};
    g.Write(kTable, vs0, 16);
    g.Write(kTable + 16, vs1, 16);
    float pos[12] = {0};
    uint8_t col[12] = {0};
    for (int i = 0; i < 3; ++i) {
        pos[i * 4 + 0] = i + 0.5f;
        pos[i * 4 + 1] = -static_cast<float>(i);
        pos[i * 4 + 2] = 2.0f * i;
        pos[i * 4 + 3] = 99.0f;  // unused by the V# (dst_sel W = 1)
        col[i * 4 + 0] = 10 * (i + 1);
        col[i * 4 + 1] = 20 * (i + 1);
        col[i * 4 + 2] = 30 * (i + 1);
        col[i * 4 + 3] = 200 + i;
    }
    g.Write(kPos, pos, sizeof pos);
    g.Write(kCol, col, sizeof col);
    // Fetch shader (GCN dwords of the captured fetch B form, with a synthetic table).
    // Dwords: SMRD, SMRD, MUBUF xyz (2 dwords), MUBUF xyzw (2 dwords), s_setpc_b64.
    const uint32_t fetch_dw[] = {0xc0840300u, 0xc0860304u, 0xe0082000u, 0x80020400u, 0xe00c2000u, 0x80030800u, 0xbe802000u};
    g.Write(kFetch, fetch_dw, sizeof fetch_dw);
    // Program: swappc (fetch), v7 = 1.0, pos0 = v4..v7, param0 = v8..v11, endpgm.
    uint32_t prog[16];
    int n = 0;
    prog[n++] = 0xBE802100u;               // s_swappc_b64 s[0:1], s[0:1]
    prog[n++] = VMovInlineW0(7, 242);      // v_mov_b32 v7, 1.0
    uint32_t src_pos[4] = {4, 5, 6, 7}, src_par[4] = {8, 9, 10, 11};
    uint32_t w0, w1;
    Exp(0xF, 12, false, src_pos, &w0, &w1);
    prog[n++] = w0;
    prog[n++] = w1;
    Exp(0xF, 32, false, src_par, &w0, &w1);
    prog[n++] = w0;
    prog[n++] = w1;
    prog[n++] = kEndpgm;
    std::vector<uint32_t> code(prog, prog + n);

    GcnGfxStageConfig cfg;
    cfg.rsrc1 = 2;               // 12 VGPRs
    cfg.rsrc2 = 4u << 1;         // USER_SGPR = 4
    cfg.user_sgpr[0] = static_cast<uint32_t>(kFetch);
    cfg.user_sgpr[1] = 0;
    cfg.user_sgpr[2] = static_cast<uint32_t>(kTable);
    cfg.user_sgpr[3] = 0;
    Program p;
    std::string err;
    if (!TranslateVs(g, code, kProg, cfg, &p, &err)) {
        Report(false, "vs-fetch translate: " + err);
        return;
    }
    std::string why;
    std::string src = Compose(g_common, p.msl + VsTestKernel(p.entry, p.param_count));
    id<MTLComputePipelineState> ps = r.Pipeline(src, "t_vs", &why);
    if (!ps) {
        Report(false, "vs-fetch compile: " + why.substr(0, 300));
        return;
    }
    uint32_t vids[3] = {0, 1, 2};
    uint32_t udw[16] = {0};
    udw[0] = static_cast<uint32_t>(kFetch);
    udw[2] = static_cast<uint32_t>(kTable);
    id<MTLBuffer> bv = r.Buf(vids, sizeof vids);
    id<MTLBuffer> bo = r.Buf(nullptr, 3 * sizeof(float) * 4);
    id<MTLBuffer> bp = r.Buf(nullptr, 3 * sizeof(float) * 4);
    id<MTLBuffer> bw = r.Buf(g.a, kWinA);
    id<MTLBuffer> be = r.Buf(nullptr, 64);
    id<MTLBuffer> bu = r.Buf(udw, sizeof udw);
    if (!r.Run(ps, @[bv, bo, bp, bw, be, bu], 3, 3)) {
        Report(false, "vs-fetch execution failed");
        return;
    }
    const float* o = static_cast<const float*>([bo contents]);
    const float* q = static_cast<const float*>([bp contents]);
    bool all = true;
    for (int i = 0; i < 3; ++i) {
        float ex[4] = {i + 0.5f, -static_cast<float>(i), 2.0f * i, 1.0f};
        float ep[4] = {200.0f + i, 30.0f * (i + 1), 20.0f * (i + 1), 10.0f * (i + 1)};
        for (int c = 0; c < 4; ++c) ep[c] /= 255.0f;
        // ABGR: x = A (byte 3), y = B (byte 2), z = G (byte 1), w = R (byte 0).
        ep[0] = (200.0f + i) / 255.0f;
        ep[1] = (30.0f * (i + 1)) / 255.0f;
        ep[2] = (20.0f * (i + 1)) / 255.0f;
        ep[3] = (10.0f * (i + 1)) / 255.0f;
        bool okp = true;
        for (int c = 0; c < 4; ++c) okp = okp && Near(o[i * 4 + c], ex[c]);
        bool okq = true;
        for (int c = 0; c < 4; ++c) okq = okq && Near(q[i * 4 + c], ep[c]);
        if (!okp || !okq) {
            all = false;
            Report(false, "vs-fetch vertex " + std::to_string(i) + ": pos " + V4(&o[i * 4]) + " expect " + V4(ex) +
                              " param " + V4(&q[i * 4]) + " expect " + V4(ep));
        }
    }
    if (all) Report(true, "vs-fetch: 32_32_32 FLOAT positions and 8_8_8_8 UNORM ABGR params via run-time V# decode (3 vertices)");
    uint32_t* ep32 = static_cast<uint32_t*>([be contents]);
    Report(ep32[0] == 0, "vs-fetch: no fault recorded");
}

// ---- PS interpolation, compressed export, kill, helper lanes ----
void TestPsInterpExport(Guest& g, Runner& r) {
    const uint64_t kProg = 0x6000;
    uint32_t w0, w1;
    std::vector<uint32_t> prog;
    prog.push_back(Interp(0, 2, 0, 0, 0));    // v_interp_p1_f32 v2, v0, attr0.x
    prog.push_back(Interp(1, 2, 0, 0, 1));    // v_interp_p2_f32 v2, v1, attr0.x
    prog.push_back(CmpxLtF32W0(128, 0));      // v_cmpx_lt_f32 0, v0 : kill when I <= 0
    const uint32_t src1[4] = {2, 2, 2, 2};
    Exp(0x1, 0, false, src1, &w0, &w1);       // exp mrt0 en=x src v2
    prog.push_back(w0);
    prog.push_back(w1);
    // v_cvt_pkrtz_f16_f32 v3, v2, v2 : VOP2 op 47, vdst 3, vsrc1 v2, src0 = v2 (code 258).
    prog.push_back((47u << 25) | (3u << 17) | (2u << 9) | 258u);
    const uint32_t src2[4] = {3, 3, 0, 0};
    Exp(0xF, 1, true, src2, &w0, &w1);        // exp mrt1 compr en=xyzw src0=v3 src1=v3
    prog.push_back(w0);
    prog.push_back(w1);
    prog.push_back(kEndpgm);

    GcnGfxStageConfig cfg;
    cfg.rsrc1 = 0;                // 4 VGPRs
    cfg.rsrc2 = 0;
    cfg.spi_ps_input_ena = 2;     // PERSP_CENTER
    cfg.spi_ps_input_addr = 2;
    cfg.spi_ps_in_control = 1;    // NUM_INTERP = 1
    cfg.spi_shader_col_format = 4;
    Program p;
    std::string err;
    if (!TranslatePs(g, prog, kProg, cfg, &p, &err)) {
        Report(false, "ps-interp translate: " + err);
        return;
    }
    std::string why;
    std::string src = Compose(g_common, p.msl + PsTestKernel(p.entry));
    id<MTLComputePipelineState> ps = r.Pipeline(src, "t_ps", &why);
    if (!ps) {
        Report(false, "ps-interp compile: " + why.substr(0, 300));
        return;
    }
    // Pixels: 0 normal, 1 killed (I <= 0), 2 helper lane.
    float pix[3][4] = {{0.1f, 0.0f, 0.5f, 0.5f}, {-0.5f, 0.0f, 1.5f, 0.5f}, {0.1f, 0.0f, 2.5f, 0.5f}};
    uint32_t helper[3] = {0, 0, 1};
    float attr0[4] = {1.0f, 0, 0, 0}, attr1[4] = {3.0f, 0, 0, 0}, attr2[4] = {5.0f, 0, 0, 0};
    uint32_t udw[16] = {0};
    id<MTLBuffer> bpix = r.Buf(pix, sizeof pix);
    id<MTLBuffer> bh = r.Buf(helper, sizeof helper);
    id<MTLBuffer> bo = r.Buf(nullptr, 3 * 8 * 16);
    id<MTLBuffer> bok = r.Buf(nullptr, 12);
    id<MTLBuffer> bw = r.Buf(g.a, kWinA);
    id<MTLBuffer> be = r.Buf(nullptr, 64);
    id<MTLBuffer> bu = r.Buf(udw, sizeof udw);
    id<MTLBuffer> b0 = r.Buf(attr0, 16), b1 = r.Buf(attr1, 16), b2 = r.Buf(attr2, 16);
    if (!r.Run(ps, @[bpix, bh, bo, bok, bw, be, bu, b0, b1, b2], 3, 3)) {
        Report(false, "ps-interp execution failed");
        return;
    }
    const float* o = static_cast<const float*>([bo contents]);
    const uint32_t* ok = static_cast<const uint32_t*>([bok contents]);
    // P = P0 + I*(P1-P0) + J*(P2-P0) with P0=1, P1=3, P2=5: I=0.1, J=0 -> 1.2.
    float expect = 1.0f + 0.1f * (3.0f - 1.0f) + 0.0f;
    float half_trunc = FromBits(0);  // computed below from the binary16 truncation of expect
    {
        uint32_t fb = Bits(expect);
        uint32_t sign = fb >> 31;
        int exp32 = static_cast<int>((fb >> 23) & 0xff) - 127;
        uint32_t mant = fb & 0x7fffff;
        uint32_t hm = mant & ~0x1fffu;  // truncate toward zero to 10 mantissa bits (exponent kept)
        half_trunc = FromBits((sign << 31) | (static_cast<uint32_t>(exp32 + 127) << 23) | hm);
    }
    bool pass_interp = ok[0] == 1u && Near(o[0], expect, 1e-5f) && Near(o[1], 0.0f) && Near(o[2], 0.0f);
    Report(pass_interp, "ps-interp: v_interp_p1/p2 P0+I*(P1-P0)+J*(P2-P0) = " + V4(&o[0]) + " expect (1.2,0,0,0), ok=" +
                            std::to_string(ok[0]));
    // Compressed mrt1: four copies of binary16(expect), truncated (v_cvt_pkrtz is round-toward-zero).
    const float* m1 = o + 4;  // pixel 0, mrt1 (out is float4[pixel][mrt])
    float ex1[4] = {half_trunc, half_trunc, half_trunc, half_trunc};
    bool pass_c = true;
    for (int c = 0; c < 4; ++c) pass_c = pass_c && Near(m1[c], ex1[c], 1e-6f);
    Report(pass_c, "ps-compressed-export: mrt1 FP16 pkrtz halves = " + V4(m1) + " expect " + V4(ex1));
    Report(ok[1] == 0u && o[32] == 0.0f, "ps-kill: pixel with I<=0 (v_cmpx) returns false, no export");
    Report(ok[2] == 0u && o[64] == 0.0f, "ps-helper: helper lane computes but does not export (returns false)");
}

// Places a tiled 32-bpp surface (tile mode 10) built from linear words via the C oracle.
bool PlaceTiled32(Guest& g, uint64_t base, uint32_t pitch, uint32_t h, const std::vector<uint32_t>& words,
                  std::string* why) {
    Ps4TiledSurface s;
    int rc = ps4_tiling_surface_init(&s, 10, 32, pitch, h, 1);
    if (rc != PS4_TILING_OK) {
        *why = std::string("tiling init: ") + ps4_tiling_error_string(rc);
        return false;
    }
    std::vector<uint8_t> tiled(static_cast<size_t>(s.size_bytes), 0);
    if (ps4_tiling_tile(&s, words.data(), pitch * 4, tiled.data()) != PS4_TILING_OK) {
        *why = "tiling tile failed";
        return false;
    }
    return g.Write(base, tiled.data(), tiled.size());
}

uint32_t Rgba8Word(uint32_t r, uint32_t gg, uint32_t b, uint32_t a) {
    return r | (gg << 8) | (b << 16) | (a << 24);
}

// Runs the load_mip program (T# in s[0..7], S# in s[8..11]) on one thread and returns mrt0.
bool RunLoadMipProgram(Guest& g, Runner& r, id<MTLComputePipelineState> ps, const uint32_t tsharp[8],
                       float out[4]) {
    uint32_t udw[16] = {0};
    for (int i = 0; i < 8; ++i) udw[i] = tsharp[i];
    uint32_t ssharp[4] = {0, 0, 0, 0};
    for (int i = 0; i < 4; ++i) udw[8 + i] = ssharp[i];
    float pix[4] = {0.0f, 0.0f, 0.5f, 0.5f};
    uint32_t helper[1] = {0};
    float attr[4] = {0, 0, 0, 0};
    id<MTLBuffer> bpix = r.Buf(pix, 16);
    id<MTLBuffer> bh = r.Buf(helper, 4);
    id<MTLBuffer> bo = r.Buf(nullptr, 8 * 16);
    id<MTLBuffer> bok = r.Buf(nullptr, 4);
    id<MTLBuffer> bw = r.Buf(g.a, kWinA);
    id<MTLBuffer> be = r.Buf(nullptr, 64);
    id<MTLBuffer> bu = r.Buf(udw, sizeof udw);
    id<MTLBuffer> b0 = r.Buf(attr, 16), b1 = r.Buf(attr, 16), b2 = r.Buf(attr, 16);
    if (!r.Run(ps, @[bpix, bh, bo, bok, bw, be, bu, b0, b1, b2], 1, 1)) return false;
    const float* o = static_cast<const float*>([bo contents]);
    for (int c = 0; c < 4; ++c) out[c] = o[c];
    return static_cast<const uint32_t*>([bok contents])[0] == 1u;
}

// ---- image_load_mip on tiled 2_10_10_10 / 10_11_11 / 8_8_8_8 (run-time format decode) ----
void TestImageLoadMip(Guest& g, Runner& r) {
    const uint64_t kProg = 0x7000;
    const uint64_t kTex = 0x40000;
    const uint32_t kPitch = 128, kH = 8;
    uint32_t w0, w1;
    std::vector<uint32_t> prog;
    prog.push_back(VMovImmW0(2)); prog.push_back(5u);   // v2 = x = 5
    prog.push_back(VMovImmW0(3)); prog.push_back(2u);   // v3 = y = 2
    prog.push_back(VMovImmW0(4)); prog.push_back(0u);   // v4 = mip = 0
    Mimg(1, 0xF, true, 2, 5, 0, 8, &w0, &w1);           // image_load_mip v[5:8], v[2:4], T# s[0:7]
    prog.push_back(w0);
    prog.push_back(w1);
    const uint32_t src[4] = {5, 6, 7, 8};
    Exp(0xF, 0, false, src, &w0, &w1);
    prog.push_back(w0);
    prog.push_back(w1);
    prog.push_back(kEndpgm);
    GcnGfxStageConfig cfg;
    cfg.rsrc1 = 2;             // 12 VGPRs
    cfg.rsrc2 = 12u << 1;      // 12 user SGPRs (T# and S#)
    cfg.spi_ps_input_ena = 2;
    cfg.spi_ps_input_addr = 2;
    cfg.spi_ps_in_control = 0;
    cfg.spi_shader_col_format = 4;
    Program p;
    std::string err;
    if (!TranslatePs(g, prog, kProg, cfg, &p, &err)) {
        Report(false, "image-load-mip translate: " + err);
        return;
    }
    std::string why;
    std::string src_msl = Compose(g_common, p.msl + PsTestKernel(p.entry));
    id<MTLComputePipelineState> ps = r.Pipeline(src_msl, "t_ps", &why);
    if (!ps) {
        Report(false, "image-load-mip compile: " + why.substr(0, 300));
        return;
    }
    struct Case {
        const char* name;
        uint32_t dfmt, nfmt;
        uint32_t word;
        float expect[4];
    };
    // Target texel (5,2) holds the encoded value; all other texels are zero.
    const Case cases[] = {
        {"8_8_8_8 UNORM", 10, 0, Rgba8Word(51, 102, 153, 204), {51 / 255.0f, 102 / 255.0f, 153 / 255.0f, 1.0f}},
        {"2_10_10_10 UNORM", 9, 0, 512u | (256u << 10) | (1023u << 20) | (3u << 30),
         {512 / 1023.0f, 256 / 1023.0f, 1.0f, 1.0f}},
        {"10_11_11 FLOAT", 6, 7, 960u | (896u << 11) | (512u << 22), {1.0f, 0.5f, 2.0f, 1.0f}},
    };
    for (const Case& c : cases) {
        std::vector<uint32_t> words(static_cast<size_t>(kPitch) * kH, 0u);
        words[2 * kPitch + 5] = c.word;
        std::string pl;
        if (!PlaceTiled32(g, kTex, kPitch, kH, words, &pl)) {
            Report(false, std::string("image-load-mip place ") + c.name + ": " + pl);
            continue;
        }
        uint32_t t[8];
        MakeTsharp(t, kTex, c.dfmt, c.nfmt, 8, kH, kPitch, 10, 0x3AC);
        float out[4] = {0, 0, 0, 0};
        bool ok = RunLoadMipProgram(g, r, ps, t, out);
        bool pass = ok;
        for (int k = 0; k < 4; ++k) pass = pass && Near(out[k], c.expect[k], 1e-5f);
        Report(pass, std::string("image-load-mip ") + c.name + " tile 10, texel (5,2): " + V4(out) + " expect " +
                         V4(c.expect));
    }
}

// Bilinear/point reference for an 8x8 RGBA8 texture with ClampLastTexel, mag=min filter.
float4 RefSample(const std::vector<uint32_t>& words, uint32_t pitch, uint32_t w, uint32_t h, float u, float v,
                 bool bilinear) {
    auto texel = [&](int x, int y) {
        x = std::min(std::max(x, 0), static_cast<int>(w) - 1);
        y = std::min(std::max(y, 0), static_cast<int>(h) - 1);
        uint32_t wd = words[static_cast<size_t>(y) * pitch + x];
        return float4((wd & 0xff) / 255.0f, ((wd >> 8) & 0xff) / 255.0f, ((wd >> 16) & 0xff) / 255.0f,
                      1.0f);
    };
    float tx = u * w, ty = v * h;
    if (!bilinear) return texel(static_cast<int>(std::floor(tx)), static_cast<int>(std::floor(ty)));
    float x0 = std::floor(tx - 0.5f), y0 = std::floor(ty - 0.5f);
    float ax = tx - 0.5f - x0, ay = ty - 0.5f - y0;
    float4 c00 = texel(static_cast<int>(x0), static_cast<int>(y0));
    float4 c10 = texel(static_cast<int>(x0) + 1, static_cast<int>(y0));
    float4 c01 = texel(static_cast<int>(x0), static_cast<int>(y0) + 1);
    float4 c11 = texel(static_cast<int>(x0) + 1, static_cast<int>(y0) + 1);
    float4 top = c00 * (1 - ax) + c10 * ax;
    float4 bot = c01 * (1 - ax) + c11 * ax;
    return top * (1 - ay) + bot * ay;
}

std::vector<uint32_t> SampleTexels(uint32_t pitch, uint32_t w, uint32_t h) {
    std::vector<uint32_t> words(static_cast<size_t>(pitch) * h, 0u);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            words[y * pitch + x] = Rgba8Word((x * 37 + y * 11) & 0xff, (x * 5 + y * 71 + 9) & 0xff,
                                             (x * 13 + y * 29 + 3) & 0xff, 0);
        }
    }
    return words;
}

// ---- image_sample_lz point and bilinear, and implicit LOD vs lz on a quad ----
void TestImageSample(Guest& g, Runner& r) {
    const uint64_t kTex = 0x80000;
    const uint32_t kPitch = 128, kW = 8, kH = 8;
    std::vector<uint32_t> words = SampleTexels(kPitch, kW, kH);
    std::string pl;
    if (!PlaceTiled32(g, kTex, kPitch, kH, words, &pl)) {
        Report(false, "image-sample place: " + pl);
        return;
    }
    // Program: uv in v2,v3 (from literals), image_sample_lz v[4:7], T# s[0:7], S# s[8:11].
    const uint64_t kProg = 0x8000;
    uint32_t w0, w1;
    std::vector<uint32_t> prog;
    prog.push_back(VMovImmW0(2)); prog.push_back(0u);
    prog.push_back(VMovImmW0(3)); prog.push_back(0u);
    Mimg(39, 0xF, false, 2, 4, 0, 8, &w0, &w1);
    prog.push_back(w0);
    prog.push_back(w1);
    const uint32_t src[4] = {4, 5, 6, 7};
    Exp(0xF, 0, false, src, &w0, &w1);
    prog.push_back(w0);
    prog.push_back(w1);
    prog.push_back(kEndpgm);
    GcnGfxStageConfig cfg;
    cfg.rsrc1 = 2;
    cfg.rsrc2 = 12u << 1;
    cfg.spi_ps_input_ena = 2;
    cfg.spi_ps_input_addr = 2;
    cfg.spi_shader_col_format = 4;
    Program p;
    std::string err;
    if (!TranslatePs(g, prog, kProg, cfg, &p, &err)) {
        Report(false, "image-sample translate: " + err);
        return;
    }
    std::string why;
    std::string src_msl = Compose(g_common, p.msl + PsTestKernel(p.entry));
    id<MTLComputePipelineState> ps = r.Pipeline(src_msl, "t_ps", &why);
    if (!ps) {
        Report(false, "image-sample compile: " + why.substr(0, 300));
        return;
    }
    uint32_t t[8];
    MakeTsharp(t, kTex, 10, 0, kW, kH, kPitch, 10, 0x3AC);
    const float uv[][2] = {{0.3f, 0.6f}, {0.05f, 0.95f}, {0.5f, 0.5f}, {0.99f, 0.01f}};
    for (int filt = 0; filt < 2; ++filt) {
        uint32_t ss[4];
        MakeSsharp(ss, 2u, filt, filt, 0);  // ClampLastTexel, point (0) or bilinear (1)
        for (const auto& c : uv) {
            // Set u,v through the program literal path: rebuild the two MOV literals.
            prog[1] = Bits(c[0]);
            prog[3] = Bits(c[1]);
            Program q;
            if (!TranslatePs(g, prog, kProg, cfg, &q, &err)) {
                Report(false, "image-sample re-translate: " + err);
                return;
            }
            std::string sm = Compose(g_common, q.msl + PsTestKernel(q.entry));
            id<MTLComputePipelineState> ps2 = r.Pipeline(sm, "t_ps", &why);
            uint32_t udw[16] = {0};
            for (int i = 0; i < 8; ++i) udw[i] = t[i];
            for (int i = 0; i < 4; ++i) udw[8 + i] = ss[i];
            float pix[4] = {0, 0, 0.5f, 0.5f};
            uint32_t helper[1] = {0};
            float attr[4] = {0, 0, 0, 0};
            id<MTLBuffer> bo = r.Buf(nullptr, 8 * 16);
            id<MTLBuffer> bok = r.Buf(nullptr, 4);
            id<MTLBuffer> be = r.Buf(nullptr, 64);
            if (!r.Run(ps2, @[r.Buf(pix, 16), r.Buf(helper, 4), bo, bok, r.Buf(g.a, kWinA), be, r.Buf(udw, sizeof udw),
                              r.Buf(attr, 16), r.Buf(attr, 16), r.Buf(attr, 16)], 1, 1)) {
                Report(false, "image-sample execution failed");
                return;
            }
            const float* o = static_cast<const float*>([bo contents]);
            float4 ref = RefSample(words, kPitch, kW, kH, c[0], c[1], filt == 1);
            float e[4] = {ref.x, ref.y, ref.z, ref.w};
            bool pass = true;
            for (int k = 0; k < 4; ++k) pass = pass && Near(o[k], e[k], 1.5e-3f);
            char name[160];
            std::snprintf(name, sizeof name, "image-sample-lz %s uv=(%g,%g) tile 10 8888 UNORM clamp-last: %s expect %s",
                          filt ? "bilinear" : "point", c[0], c[1], V4(o).c_str(), V4(e).c_str());
            Report(pass, name);
            (void)ps2;
        }
    }
    (void)ps;
}

// ---- 8 and 8_8 UNORM images (CRI movie planes) on every tile mode the tiling module supports ----
// Translates and runs a one-thread PS whose two leading v_mov literals are prog[1] and prog[3]; the
// T# is in s[0:7] and the S# in s[8:11]. Returns mrt0.
bool RunNarrowProgram(Guest& g, Runner& r, const std::vector<uint32_t>& prog, uint64_t addr, const uint32_t t[8],
                      const uint32_t ss[4], float out[4], std::string* why) {
    GcnGfxStageConfig cfg;
    cfg.rsrc1 = 2;
    cfg.rsrc2 = 12u << 1;
    cfg.spi_ps_input_ena = 2;
    cfg.spi_ps_input_addr = 2;
    cfg.spi_shader_col_format = 4;
    Program q;
    if (!TranslatePs(g, prog, addr, cfg, &q, why)) return false;
    id<MTLComputePipelineState> ps = r.Pipeline(Compose(g_common, q.msl + PsTestKernel(q.entry)), "t_ps", why);
    if (!ps) return false;
    uint32_t udw[16] = {0};
    for (int i = 0; i < 8; ++i) udw[i] = t[i];
    for (int i = 0; i < 4; ++i) udw[8 + i] = ss[i];
    float pix[4] = {0, 0, 0.5f, 0.5f};
    uint32_t helper[1] = {0};
    float attr[4] = {0, 0, 0, 0};
    id<MTLBuffer> bo = r.Buf(nullptr, 8 * 16);
    id<MTLBuffer> bok = r.Buf(nullptr, 4);
    id<MTLBuffer> be = r.Buf(nullptr, 64);
    if (!r.Run(ps, @[r.Buf(pix, 16), r.Buf(helper, 4), bo, bok, r.Buf(g.a, kWinA), be, r.Buf(udw, sizeof udw),
                     r.Buf(attr, 16), r.Buf(attr, 16), r.Buf(attr, 16)], 1, 1)) {
        *why = "execution failed";
        return false;
    }
    const uint32_t* e = static_cast<const uint32_t*>([be contents]);
    if (e[0] != 0) {
        *why = "kernel fault code " + std::to_string(e[4]);
        return false;
    }
    std::memcpy(out, [bo contents], 16);
    return true;
}

void TestNarrowFormats(Guest& g, Runner& r) {
    const uint64_t kTex = 0x200000;
    const uint32_t kPitch = 256, kW = 200, kH = 16;
    struct Fmt {
        const char* name;
        uint32_t dfmt, bits;
    };
    const Fmt fmts[] = {{"8 UNORM", 1, 8}, {"8_8 UNORM", 3, 16}};
    const uint32_t tiles[] = {8, 10, 13, 14};
    for (const Fmt& f : fmts) {
        // Texel (x, y): channel 0 = (x * 7 + y * 31) & 0xff, channel 1 = (x * 13 + y * 3 + 101) & 0xff.
        auto ch = [](uint32_t x, uint32_t y, int c) {
            return c == 0 ? (x * 7u + y * 31u) & 0xffu : (x * 13u + y * 3u + 101u) & 0xffu;
        };
        std::vector<uint8_t> linear(static_cast<size_t>(kPitch) * kH * (f.bits / 8), 0);
        for (uint32_t y = 0; y < kH; ++y)
            for (uint32_t x = 0; x < kPitch; ++x) {
                const size_t at = (static_cast<size_t>(y) * kPitch + x) * (f.bits / 8);
                linear[at] = static_cast<uint8_t>(ch(x, y, 0));
                if (f.bits == 16) linear[at + 1] = static_cast<uint8_t>(ch(x, y, 1));
            }
        auto expect = [&](uint32_t x, uint32_t y, float e[4]) {
            e[0] = ch(x, y, 0) / 255.0f;
            e[1] = f.bits == 16 ? ch(x, y, 1) / 255.0f : 0.0f;
            e[2] = 0.0f;
            e[3] = 1.0f;
        };
        for (uint32_t tile : tiles) {
            Ps4TiledSurface s;
            int rc = ps4_tiling_surface_init(&s, tile, f.bits, kPitch, kH, 1);
            if (rc != PS4_TILING_OK) {
                Report(false, std::string("narrow ") + f.name + " tile " + std::to_string(tile) + " init: " +
                                  ps4_tiling_error_string(rc));
                continue;
            }
            std::vector<uint8_t> tiled(static_cast<size_t>(s.size_bytes), 0);
            if (ps4_tiling_tile(&s, linear.data(), kPitch * (f.bits / 8), tiled.data()) != PS4_TILING_OK ||
                !g.Write(kTex, tiled.data(), tiled.size())) {
                Report(false, std::string("narrow ") + f.name + " place failed");
                continue;
            }
            uint32_t t[8];
            MakeTsharp(t, kTex, f.dfmt, 0, kW, kH, kPitch, tile, 0x3AC);
            uint32_t ss_point[4];
            MakeSsharp(ss_point, 2u, 0, 0, 0);
            // image_load_mip at three texels.
            const uint32_t pts[][2] = {{0, 0}, {137, 9}, {199, 15}};
            for (const auto& pt : pts) {
                uint32_t w0, w1;
                std::vector<uint32_t> prog;
                prog.push_back(VMovImmW0(2)); prog.push_back(pt[0]);
                prog.push_back(VMovImmW0(3)); prog.push_back(pt[1]);
                prog.push_back(VMovImmW0(4)); prog.push_back(0u);
                Mimg(1, 0xF, true, 2, 5, 0, 8, &w0, &w1);
                prog.push_back(w0); prog.push_back(w1);
                const uint32_t src[4] = {5, 6, 7, 8};
                Exp(0xF, 0, false, src, &w0, &w1);
                prog.push_back(w0); prog.push_back(w1);
                prog.push_back(kEndpgm);
                float out[4] = {0, 0, 0, 0}, e[4];
                std::string why;
                const bool ran = RunNarrowProgram(g, r, prog, 0xA000, t, ss_point, out, &why);
                expect(pt[0], pt[1], e);
                // The kernel's v / 255.0f division is not always correctly rounded on the GPU; 1e-6 is one ulp
                // near 1.0 and far below the 1/255 step between neighbouring texel values.
                bool pass = ran;
                for (int k = 0; k < 4 && pass; ++k) pass = Near(out[k], e[k], 1e-6f);
                Report(pass, std::string("image-load-mip ") + f.name + " tile " + std::to_string(tile) + " texel (" +
                                 std::to_string(pt[0]) + "," + std::to_string(pt[1]) + "): " + V4(out) + " expect " +
                                 V4(e) + (ran ? "" : " " + why));
            }
            // image_sample_lz point and bilinear (ClampLastTexel) against a CPU reference.
            const float uv[][2] = {{0.3f, 0.6f}, {0.731f, 0.05f}, {0.999f, 0.97f}};
            for (int filt = 0; filt < 2; ++filt) {
                uint32_t ss[4];
                MakeSsharp(ss, 2u, filt, filt, 0);
                for (const auto& c : uv) {
                    uint32_t w0, w1;
                    std::vector<uint32_t> prog;
                    prog.push_back(VMovImmW0(2)); prog.push_back(Bits(c[0]));
                    prog.push_back(VMovImmW0(3)); prog.push_back(Bits(c[1]));
                    Mimg(39, 0xF, false, 2, 4, 0, 8, &w0, &w1);
                    prog.push_back(w0); prog.push_back(w1);
                    const uint32_t src[4] = {4, 5, 6, 7};
                    Exp(0xF, 0, false, src, &w0, &w1);
                    prog.push_back(w0); prog.push_back(w1);
                    prog.push_back(kEndpgm);
                    float out[4] = {0, 0, 0, 0};
                    std::string why;
                    const bool ran = RunNarrowProgram(g, r, prog, 0xB000, t, ss, out, &why);
                    auto texel = [&](int x, int y, float e[4]) {
                        x = std::min(std::max(x, 0), static_cast<int>(kW) - 1);
                        y = std::min(std::max(y, 0), static_cast<int>(kH) - 1);
                        expect(static_cast<uint32_t>(x), static_cast<uint32_t>(y), e);
                    };
                    float e[4];
                    const float tx = c[0] * kW, ty = c[1] * kH;
                    if (!filt) {
                        texel(static_cast<int>(std::floor(tx)), static_cast<int>(std::floor(ty)), e);
                    } else {
                        const float x0 = std::floor(tx - 0.5f), y0 = std::floor(ty - 0.5f);
                        const float ax = tx - 0.5f - x0, ay = ty - 0.5f - y0;
                        float c00[4], c10[4], c01[4], c11[4];
                        texel(int(x0), int(y0), c00);
                        texel(int(x0) + 1, int(y0), c10);
                        texel(int(x0), int(y0) + 1, c01);
                        texel(int(x0) + 1, int(y0) + 1, c11);
                        for (int k = 0; k < 4; ++k) {
                            const float top = c00[k] * (1 - ax) + c10[k] * ax;
                            const float bot = c01[k] * (1 - ax) + c11[k] * ax;
                            e[k] = top * (1 - ay) + bot * ay;
                        }
                    }
                    bool pass = ran;
                    for (int k = 0; k < 4 && pass; ++k) pass = Near(out[k], e[k], filt ? 1.5e-3f : 1e-6f);
                    char name[200];
                    std::snprintf(name, sizeof name, "image-sample-lz %s %s tile %u uv=(%g,%g): %s expect %s%s",
                                  filt ? "bilinear" : "point", f.name, tile, c[0], c[1], V4(out).c_str(),
                                  V4(e).c_str(), ran ? "" : (" " + why).c_str());
                    Report(pass, name);
                }
            }
        }
    }
    // Other number formats of these data formats stay unsupported and fail closed (T# format code 0x13).
    {
        uint32_t t[8], ss[4];
        MakeTsharp(t, kTex, 1, 1, kW, kH, kPitch, 10, 0x3AC);  // 8 SNORM
        MakeSsharp(ss, 2u, 0, 0, 0);
        uint32_t w0, w1;
        std::vector<uint32_t> prog;
        prog.push_back(VMovImmW0(2)); prog.push_back(Bits(0.5f));
        prog.push_back(VMovImmW0(3)); prog.push_back(Bits(0.5f));
        Mimg(39, 0xF, false, 2, 4, 0, 8, &w0, &w1);
        prog.push_back(w0); prog.push_back(w1);
        const uint32_t src[4] = {4, 5, 6, 7};
        Exp(0xF, 0, false, src, &w0, &w1);
        prog.push_back(w0); prog.push_back(w1);
        prog.push_back(kEndpgm);
        float out[4];
        std::string why;
        const bool ran = RunNarrowProgram(g, r, prog, 0xC000, t, ss, out, &why);
        Report(!ran && why == "kernel fault code 19", "image 8 SNORM fails closed with T# format fault: " + why);
    }
}

// Implicit LOD (derivatives from quad_shuffle_xor) against image_sample_lz on a 2x2 quad.
// mag = point, min = bilinear: with the derivative below LOD is negative (magnification),
// so the implicit sample must equal the point sample and the lz sample.
void TestDerivativeLod(Guest& g, Runner& r) {
    const uint64_t kTex = 0x80000;
    const uint32_t kPitch = 128, kW = 8, kH = 8;
    std::vector<uint32_t> words = SampleTexels(kPitch, kW, kH);
    std::string pl;
    if (!PlaceTiled32(g, kTex, kPitch, kH, words, &pl)) {
        Report(false, "derivative place: " + pl);
        return;
    }
    uint32_t t[8];
    MakeTsharp(t, kTex, 10, 0, kW, kH, kPitch, 10, 0x3AC);
    uint32_t ss[4];
    MakeSsharp(ss, 2u, 0, 1, 0);  // mag point, min bilinear
    uint32_t udw[16] = {0};
    for (int i = 0; i < 8; ++i) udw[i] = t[i];
    for (int i = 0; i < 4; ++i) udw[8 + i] = ss[i];
    float pix[4][4] = {{0.25f, 0.25f, 0.5f, 0.5f}, {0.26f, 0.25f, 1.5f, 0.5f}, {0.25f, 0.26f, 0.5f, 1.5f},
                       {0.26f, 0.26f, 1.5f, 1.5f}};
    uint32_t helper[4] = {0, 0, 0, 0};
    float attr[4] = {0, 0, 0, 0};
    std::vector<std::vector<float>> results;
    for (int variant = 0; variant < 2; ++variant) {
        uint32_t w0, w1;
        std::vector<uint32_t> prog;
        prog.push_back(0x100400FFu); prog.push_back(Bits(0.5f));  // v2 = v0 * 0.5 (VOP2 mul, literal)
        prog.push_back(0x100602FFu); prog.push_back(Bits(0.5f));  // v3 = v1 * 0.5
        Mimg(variant == 0 ? 32 : 39, 0xF, false, 2, 4, 0, 8, &w0, &w1);
        prog.push_back(w0);
        prog.push_back(w1);
        const uint32_t src[4] = {4, 5, 6, 7};
        Exp(0xF, 0, false, src, &w0, &w1);
        prog.push_back(w0);
        prog.push_back(w1);
        prog.push_back(kEndpgm);
        GcnGfxStageConfig cfg;
        cfg.rsrc1 = 2;
        cfg.rsrc2 = 12u << 1;
        cfg.spi_ps_input_ena = 2;
        cfg.spi_ps_input_addr = 2;
        cfg.spi_shader_col_format = 4;
        Program p;
        std::string err;
        const uint64_t kProg = 0x9000 + 0x1000 * variant;
        if (!TranslatePs(g, prog, kProg, cfg, &p, &err)) {
            Report(false, "derivative translate: " + err);
            return;
        }
        std::string why;
        std::string sm = Compose(g_common, p.msl + PsTestKernel(p.entry));
        id<MTLComputePipelineState> ps = r.Pipeline(sm, "t_ps", &why);
        if (!ps) {
            Report(false, "derivative compile: " + why.substr(0, 300));
            return;
        }
        id<MTLBuffer> bo = r.Buf(nullptr, 4 * 8 * 16);
        id<MTLBuffer> bok = r.Buf(nullptr, 16);
        id<MTLBuffer> be = r.Buf(nullptr, 64);
        if (!r.Run(ps, @[r.Buf(pix, sizeof pix), r.Buf(helper, sizeof helper), bo, bok, r.Buf(g.a, kWinA), be,
                         r.Buf(udw, sizeof udw), r.Buf(attr, 16), r.Buf(attr, 16), r.Buf(attr, 16)], 4, 4)) {
            Report(false, "derivative execution failed");
            return;
        }
        const float* o = static_cast<const float*>([bo contents]);
        std::vector<float> v(o, o + 4 * 8 * 4);  // 4 pixels x 8 MRT x float4
        results.push_back(v);
    }
    bool same = true;
    bool ref_ok = true;
    for (int i = 0; i < 4; ++i) {
        for (int c = 0; c < 4; ++c) {
            if (results[0][i * 32 + c] != results[1][i * 32 + c]) same = false;
        }
        float4 ref = RefSample(words, kPitch, kW, kH, pix[i][0] * 0.5f, pix[i][1] * 0.5f, false);
        float e[4] = {ref.x, ref.y, ref.z, ref.w};
        for (int c = 0; c < 4; ++c) ref_ok = ref_ok && Near(results[0][i * 32 + c], e[c], 1.5e-3f);
    }
    Report(same, "derivative-lod: implicit image_sample equals image_sample_lz on a quad (LOD<0, mip0)");
    Report(ref_ok, "derivative-lod: implicit sample equals the point reference at each quad pixel");
}

}  // namespace

// ---- Block-compressed textures (BC1-BC5, BC7) through the translator's gcnx_image helper,
// on tiled surfaces (tile modes 13 and 14, block elements), against Metal's hardware BC
// decode as the independent oracle. Synthetic block data only (no game bytes).
// Expected results are Metal's samples at texel centers (point) and bilinear samples.

// The gcnx_image helper and its types come from the translated prelude; this kernel calls
// it once per thread with a T# and S# from a buffer.
const char* const kBcKernel = R"MSL(
kernel void t_bc(device const float2 *uvs [[buffer(0)]], device float4 *out [[buffer(1)]],
                 device uint *okout [[buffer(2)]], device uchar *a [[buffer(3)]], device uint *err [[buffer(4)]],
                 constant uint *udw [[buffer(5)]], uint gid [[thread_position_in_grid]]) {
    GcnWindows w;
    w.a = a;
    w.b = a;
    w.a_size = 16777216ul;
    w.b_base = 0x1000000000ul;
    w.b_size = 0ul;
    GcnErr e;
    e.count = (device atomic_uint *)err;
    e.first = err + 1;
    GcnSdesc tr;
    GcnSdesc sr;
    for (uint i = 0u; i < 8u; ++i) {
        tr.d[i] = udw[i];
        sr.d[i] = udw[8u + i];
    }
    float4 o = float4(0.0f);
    bool k = gcnx_image(w, e, 0u, tr, sr, 1u, false, uvs[gid], float2(0.0f), float2(0.0f), uint2(0u),
                        float2(0.0f), o);
    out[gid] = o;
    okout[gid] = k ? 1u : 0u;
}

)MSL";

// Metal's own BC sampling (independent oracle): nearest and linear at the uv list.
const char* const kOracleKernels = R"MSL(
kernel void t_oracle_point(texture2d<float, access::sample> tex [[texture(0)]],
                           device const float2 *uvs [[buffer(0)]], device float4 *out [[buffer(1)]],
                           uint gid [[thread_position_in_grid]]) {
    constexpr sampler s(coord::normalized, filter::nearest, address::clamp_to_edge);
    out[gid] = tex.sample(s, uvs[gid]);
}

kernel void t_oracle_linear(texture2d<float, access::sample> tex [[texture(0)]],
                            device const float2 *uvs [[buffer(0)]], device float4 *out [[buffer(1)]],
                            uint gid [[thread_position_in_grid]]) {
    constexpr sampler s(coord::normalized, filter::linear, address::clamp_to_edge);
    out[gid] = tex.sample(s, uvs[gid]);
}
)MSL";

enum class BcGen { Bc1, Bc2, Bc3, Bc4, Bc5, Bc7 };

struct BcCase {
    const char* name;
    BcGen gen;
    uint32_t dfmt;   // T# data format (35..41)
    uint32_t nfmt;   // T# number format (0 UNORM, 1 SNORM, 9 SRGB)
    MTLPixelFormat mtl;
    uint32_t tile;   // 13 (1D thin) or 14 (2D thin)
    bool snorm;
};

// Linear block data. BC7 blocks cycle through modes 0..7 and the reserved mode byte 0.
std::vector<uint8_t> MakeBlocks(BcGen gen, uint32_t bw, uint32_t bh, std::mt19937& rng) {
    size_t bytes = gen == BcGen::Bc1 || gen == BcGen::Bc4 ? 8 : 16;
    std::vector<uint8_t> out(static_cast<size_t>(bw) * bh * bytes);
    for (size_t i = 0; i < out.size(); ++i) out[i] = static_cast<uint8_t>(rng());
    if (gen == BcGen::Bc7) {
        for (uint32_t b = 0; b < bw * bh; ++b) {
            uint32_t mode = b % 9u;  // 0..7, then 8 = reserved (byte 0 == 0)
            uint8_t* blk = out.data() + static_cast<size_t>(b) * 16;
            if (mode == 8u) {
                blk[0] = 0;
            } else {
                uint8_t lower_mask = static_cast<uint8_t>((2u << mode) - 1u);
                blk[0] = static_cast<uint8_t>((1u << mode) | (blk[0] & ~lower_mask));
            }
        }
    }
    return out;
}

id<MTLTexture> MakeBcTexture(Runner& r, MTLPixelFormat pf, const std::vector<uint8_t>& blocks, uint32_t w,
                             uint32_t h, uint32_t block_bytes) {
    MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pf
                                                                                  width:w
                                                                                 height:h
                                                                              mipmapped:NO];
    d.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> t = [r.dev newTextureWithDescriptor:d];
    if (!t) return nil;
    [t replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:blocks.data()
         bytesPerRow:static_cast<NSUInteger>((w / 4) * block_bytes)];
    return t;
}

// Runs one of the oracle kernels over the uv list and returns the sampled float4 values.
bool RunOracle(Runner& r, id<MTLComputePipelineState> ps, id<MTLTexture> tex, const std::vector<float>& uv,
               std::vector<float>* out) {
    size_t n = uv.size() / 2;
    id<MTLBuffer> bu = r.Buf(uv.data(), uv.size() * sizeof(float));
    id<MTLBuffer> bo = r.Buf(nullptr, n * 16);
    id<MTLCommandBuffer> cb = [r.queue commandBuffer];
    id<MTLComputeCommandEncoder> enc = [cb computeCommandEncoder];
    [enc setComputePipelineState:ps];
    [enc setTexture:tex atIndex:0];
    [enc setBuffer:bu offset:0 atIndex:0];
    [enc setBuffer:bo offset:0 atIndex:1];
    [enc dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
    [enc endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    if ([cb status] != MTLCommandBufferStatusCompleted) return false;
    const float* o = static_cast<const float*>([bo contents]);
    out->assign(o, o + n * 4);
    return true;
}

// Translator-side sampling: one thread per uv, T# (tile, format) and S# from buffers.
bool RunGcnx(Runner& r, id<MTLComputePipelineState> ps, Guest& g, const uint32_t tsharp[8], const uint32_t ssharp[4],
             const std::vector<float>& uv, std::vector<float>* out, uint32_t* err_count, uint32_t err_first[4]) {
    size_t n = uv.size() / 2;
    uint32_t udw[16] = {0};
    for (int i = 0; i < 8; ++i) udw[i] = tsharp[i];
    for (int i = 0; i < 4; ++i) udw[8 + i] = ssharp[i];
    id<MTLBuffer> bu = r.Buf(uv.data(), uv.size() * sizeof(float));
    id<MTLBuffer> bo = r.Buf(nullptr, n * 16);
    id<MTLBuffer> bok = r.Buf(nullptr, n * 4);
    id<MTLBuffer> berr = r.Buf(nullptr, 64);
    std::memset([berr contents], 0, 64);
    id<MTLBuffer> bw = r.Buf(g.a, kWinA);
    id<MTLBuffer> bud = r.Buf(udw, sizeof udw);
    if (!r.Run(ps, @[bu, bo, bok, bw, berr, bud], n, 64)) return false;
    const float* o = static_cast<const float*>([bo contents]);
    out->assign(o, o + n * 4);
    const uint32_t* ev = static_cast<const uint32_t*>([berr contents]);
    *err_count = ev[0];
    for (int i = 0; i < 4; ++i) err_first[i] = ev[1 + i];
    return true;
}

// Places linear blocks as a tiled surface in guest memory (C tiling oracle, block elements).
bool PlaceTiledBlocks(Guest& g, uint64_t base, uint32_t tile, uint32_t block_bits, uint32_t pitch_b,
                      uint32_t h_b, const std::vector<uint8_t>& blocks, std::string* why) {
    Ps4TiledSurface s;
    int rc = ps4_tiling_surface_init(&s, tile, block_bits, pitch_b, h_b, 1);
    if (rc != PS4_TILING_OK) {
        *why = std::string("tiling init: ") + ps4_tiling_error_string(rc);
        return false;
    }
    std::vector<uint8_t> tiled(static_cast<size_t>(s.size_bytes), 0);
    if (ps4_tiling_tile(&s, blocks.data(), static_cast<size_t>(pitch_b) * (block_bits / 8), tiled.data()) !=
        PS4_TILING_OK) {
        *why = "tiling tile failed";
        return false;
    }
    return g.Write(base, tiled.data(), tiled.size());
}

// Reference values for a BC case, from the Metal oracle (the independent hardware decode).
void TestBlockCompressed(Guest& g, Runner& r) {
    // Prelude: the translated helpers (gcnx_image) come with any translated program.
    uint32_t w0, w1;
    std::vector<uint32_t> prog;
    prog.push_back(VMovImmW0(2));
    prog.push_back(0u);
    prog.push_back(kEndpgm);
    GcnGfxStageConfig cfg;
    cfg.rsrc1 = 2;
    cfg.rsrc2 = 12u << 1;
    cfg.spi_ps_input_ena = 2;
    cfg.spi_ps_input_addr = 2;
    cfg.spi_shader_col_format = 4;
    Program pre;
    std::string err;
    if (!TranslatePs(g, prog, 0x9000, cfg, &pre, &err)) {
        Report(false, "bc prelude translate: " + err);
        return;
    }
    // The translated helpers live in namespace gcnx_<hash>; the kernel names them through it.
    std::string ns = EntryName(pre.msl, "gcnx_");
    std::string bc_kernel = "using " + ns + "::GcnSdesc;\nusing " + ns + "::gcnx_image;\n" + kBcKernel;
    std::string why;
    id<MTLComputePipelineState> pg = r.Pipeline(Compose(g_common, pre.msl + bc_kernel), "t_bc", &why);
    if (!pg) {
        Report(false, "bc kernel compile: " + why.substr(0, 400));
        return;
    }
    std::string ometal = Compose("", kOracleKernels);
    id<MTLComputePipelineState> po_p = r.Pipeline(ometal, "t_oracle_point", &why);
    id<MTLComputePipelineState> po_l = r.Pipeline(ometal, "t_oracle_linear", &why);
    if (!po_p || !po_l) {
        Report(false, "bc oracle compile: " + why.substr(0, 400));
        return;
    }
    if (![r.dev supportsBCTextureCompression]) {
        Report(false, "bc: device has no BC texture compression");
        return;
    }
    const uint32_t kW = 512, kH = 256;  // texels; a 128 x 64 block grid (pitch aligned for tile 14)
    const uint64_t kTex = 0x400000;
    const BcCase cases[] = {
        {"BC1 UNORM", BcGen::Bc1, 35, 0, MTLPixelFormatBC1_RGBA, 13, false},
        {"BC1 UNORM", BcGen::Bc1, 35, 0, MTLPixelFormatBC1_RGBA, 14, false},
        {"BC1 sRGB", BcGen::Bc1, 35, 9, MTLPixelFormatBC1_RGBA_sRGB, 13, false},
        {"BC2 UNORM", BcGen::Bc2, 36, 0, MTLPixelFormatBC2_RGBA, 13, false},
        {"BC2 sRGB", BcGen::Bc2, 36, 9, MTLPixelFormatBC2_RGBA_sRGB, 14, false},
        {"BC3 UNORM", BcGen::Bc3, 37, 0, MTLPixelFormatBC3_RGBA, 14, false},
        {"BC3 sRGB", BcGen::Bc3, 37, 9, MTLPixelFormatBC3_RGBA_sRGB, 13, false},
        {"BC4 UNORM", BcGen::Bc4, 38, 0, MTLPixelFormatBC4_RUnorm, 13, false},
        {"BC4 SNORM", BcGen::Bc4, 38, 1, MTLPixelFormatBC4_RSnorm, 14, true},
        {"BC5 UNORM", BcGen::Bc5, 39, 0, MTLPixelFormatBC5_RGUnorm, 14, false},
        {"BC5 SNORM", BcGen::Bc5, 39, 1, MTLPixelFormatBC5_RGSnorm, 13, true},
        {"BC7 UNORM", BcGen::Bc7, 41, 0, MTLPixelFormatBC7_RGBAUnorm, 13, false},
        {"BC7 UNORM", BcGen::Bc7, 41, 0, MTLPixelFormatBC7_RGBAUnorm, 14, false},
        {"BC7 sRGB", BcGen::Bc7, 41, 9, MTLPixelFormatBC7_RGBAUnorm_sRGB, 14, false},
    };
    std::mt19937 rng(0x5eed1u);
    for (const BcCase& c : cases) {
        uint32_t block_bytes = (c.gen == BcGen::Bc1 || c.gen == BcGen::Bc4) ? 8u : 16u;
        uint32_t bw = kW / 4, bh = kH / 4;
        std::vector<uint8_t> blocks = MakeBlocks(c.gen, bw, bh, rng);
        char label[160];
        std::snprintf(label, sizeof label, "%s tile %u", c.name, c.tile);
        std::string pl;
        if (!PlaceTiledBlocks(g, kTex, c.tile, block_bytes * 8u, bw, bh, blocks, &pl)) {
            Report(false, std::string("bc place ") + label + ": " + pl);
            continue;
        }
        id<MTLTexture> tex = MakeBcTexture(r, c.mtl, blocks, kW, kH, block_bytes);
        if (!tex) {
            Report(false, std::string("bc oracle texture ") + label);
            continue;
        }
        uint32_t t[8];
        MakeTsharp(t, kTex, c.dfmt, c.nfmt, kW, kH, kW, c.tile, 0xFACu);
        // Point sample at every texel center, and random bilinear positions (with edges).
        std::vector<float> uv_point;
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < kW; ++x) {
                uv_point.push_back((x + 0.5f) / kW);
                uv_point.push_back((y + 0.5f) / kH);
            }
        }
        std::vector<float> uv_lin;
        std::uniform_real_distribution<float> ud(-0.05f, 1.05f);
        for (int i = 0; i < 16384; ++i) {
            uv_lin.push_back(ud(rng));
            uv_lin.push_back(ud(rng));
        }
        for (int filt = 0; filt < 2; ++filt) {
            const std::vector<float>& uv = filt == 0 ? uv_point : uv_lin;
            uint32_t ss[4];
            MakeSsharp(ss, 2u /* clamp to last texel */, filt, filt, 0);
            std::vector<float> ours, ref;
            size_t mode_total[9][2] = {}, mode_bad[9][2] = {};
            static std::vector<float> point_ref, point_ours;
            uint32_t ecount = 0, efirst[4] = {0, 0, 0, 0};
            if (!RunGcnx(r, pg, g, t, ss, uv, &ours, &ecount, efirst)) {
                Report(false, std::string("bc gcnx run ") + label);
                break;
            }
            if (!RunOracle(r, filt == 0 ? po_p : po_l, tex, uv, &ref)) {
                Report(false, std::string("bc oracle run ") + label);
                break;
            }
            if (filt == 0) {
                point_ref = ref;
                point_ours = ours;
            }
            if (filt == 1 && std::getenv("PS4_BC_DEBUG")) {
                // Self-consistency of the oracle: Metal's bilinear vs bilinear of Metal's own texels.
                size_t shown = 0, mism = 0;
                for (size_t i = 0; i < uv.size() / 2; ++i) {
                    float tx = uv[2 * i] * kW - 0.5f, ty = uv[2 * i + 1] * kH - 0.5f;
                    float fx = std::floor(tx), fy = std::floor(ty), ax = tx - fx, ay = ty - fy;
                    auto tex_at = [&](int x, int y, int ch) {
                        x = std::min(std::max(x, 0), static_cast<int>(kW) - 1);
                        y = std::min(std::max(y, 0), static_cast<int>(kH) - 1);
                        return (std::getenv("PS4_BC_OURS") ? point_ours : point_ref)[(static_cast<size_t>(y) * kW + x) * 4 + ch];
                    };
                    float man[4];
                    for (int ch = 0; ch < 4; ++ch) {
                        float top = tex_at(static_cast<int>(fx), static_cast<int>(fy), ch) * (1 - ax) +
                                    tex_at(static_cast<int>(fx) + 1, static_cast<int>(fy), ch) * ax;
                        float bot = tex_at(static_cast<int>(fx), static_cast<int>(fy) + 1, ch) * (1 - ax) +
                                    tex_at(static_cast<int>(fx) + 1, static_cast<int>(fy) + 1, ch) * ax;
                        man[ch] = top * (1 - ay) + bot * ay;
                    }
                    bool diff = std::fabs(man[3] - ref[i * 4 + 3]) > 3.0f / 255.0f ||
                                std::fabs(man[0] - ref[i * 4]) > 3.0f / 255.0f;
                    if (diff) {
                        ++mism;
                        if (shown < 2) {
                            ++shown;
                            std::printf("  oracle-self %s uv (%.4f,%.4f): metal bl %.4f %.4f %.4f %.4f manual %.4f %.4f %.4f %.4f ours %.4f %.4f %.4f %.4f\n",
                                        label, uv[2 * i], uv[2 * i + 1], ref[i * 4], ref[i * 4 + 1], ref[i * 4 + 2], ref[i * 4 + 3],
                                        man[0], man[1], man[2], man[3], ours[i * 4], ours[i * 4 + 1], ours[i * 4 + 2], ours[i * 4 + 3]);
                        }
                    }
                }
                std::printf("  oracle-self %s: %zu of %zu bilinear samples differ from bilinear of Metal's point samples\n",
                            label, mism, uv.size() / 2);
            }
            // Compared channels: BC1-3 and BC7 RGBA, BC4 R, BC5 RG. Tolerance is one 8-bit step
            // (point, rounding of the interpolated palette) or two steps (bilinear).
            size_t nch = (c.gen == BcGen::Bc4) ? 1 : (c.gen == BcGen::Bc5) ? 2 : 4;
            double step = c.snorm ? 1.0 / 127.0 : 1.0 / 255.0;
            double tol = (filt == 0 ? 1.0 : 2.0) * step;
            double max_err = 0.0;
            size_t bad = 0, texels = uv.size() / 2;
            for (size_t i = 0; i < texels; ++i) {
                bool texel_bad = false;
                for (size_t ch = 0; ch < nch; ++ch) {
                    double e = std::fabs(static_cast<double>(ours[i * 4 + ch]) - ref[i * 4 + ch]);
                    if (e > max_err) max_err = e;
                    if (e > tol) texel_bad = true;
                }
                if (texel_bad) ++bad;
                if (c.gen == BcGen::Bc7 && std::getenv("PS4_BC_DEBUG")) {
                    size_t blk7 = ((i / kW) / 4) * (kW / 4) + (i % kW) / 4;
                    uint8_t b0 = blocks[blk7 * 16];
                    int mode7 = b0 == 0 ? 8 : __builtin_ctz(b0);
                    mode_total[mode7][filt] += 1;
                    if (texel_bad) mode_bad[mode7][filt] += 1;
                }
                if (texel_bad && std::getenv("PS4_BC_DEBUG") && bad <= 3) {
                    size_t blk = ((i / kW) / 4) * (kW / 4) + (i % kW) / 4;
                    std::printf("  dbg %s %s texel (%zu,%zu) ours %.4f %.4f %.4f %.4f ref %.4f %.4f %.4f %.4f block",
                                label, filt ? "bl" : "pt", i % kW, i / kW, ours[i * 4], ours[i * 4 + 1],
                                ours[i * 4 + 2], ours[i * 4 + 3], ref[i * 4], ref[i * 4 + 1], ref[i * 4 + 2],
                                ref[i * 4 + 3]);
                    for (uint32_t q = 0; q < block_bytes; ++q) std::printf(" %02x", blocks[blk * block_bytes + q]);
                    std::printf("\n");
                }
            }
            if (c.gen == BcGen::Bc7 && std::getenv("PS4_BC_DEBUG")) {
                for (int m = 0; m < 9; ++m) {
                    std::printf("  bc7 mode %d %s: %zu of %zu texels off\n", m, filt ? "bl" : "pt",
                                mode_bad[m][filt], mode_total[m][filt]);
                }
            }
            char text[320];
            std::snprintf(text, sizeof text, "bc %s %s: %zu of %zu texels off (max abs err %.5f, tol %.5f), faults %u",
                          label, filt ? "bilinear" : "point", bad, texels, max_err, tol, ecount);
            Report(bad == 0 && ecount == 0, text);
        }
    }
    // Negative paths: each must fault with its code and never produce a value.
    struct Neg {
        const char* name;
        uint32_t dfmt, nfmt, tile, code;
    };
    const Neg negs[] = {
        {"BC6H (format 40) is not implemented", 40, 0, 13, 0x1cu},
        {"BC4 with an sRGB number format", 38, 9, 13, 0x1du},
        {"BC7 with tile mode 10 (no 128-bit display-mode tiling)", 41, 0, 10, 0x17u},
        {"BC1 with a SNORM number format", 35, 1, 13, 0x1du},
    };
    for (const Neg& n : negs) {
        uint32_t t[8];
        MakeTsharp(t, kTex, n.dfmt, n.nfmt, kW, kH, kW, n.tile, 0xFACu);
        uint32_t ss[4];
        MakeSsharp(ss, 2u, 0u, 0u, 0u);
        std::vector<float> uv = {0.5f, 0.5f};
        std::vector<float> ours;
        uint32_t ecount = 0, efirst[4] = {0, 0, 0, 0};
        if (!RunGcnx(r, pg, g, t, ss, uv, &ours, &ecount, efirst)) {
            Report(false, std::string("bc negative run: ") + n.name);
            continue;
        }
        char text[200];
        std::snprintf(text, sizeof text, "bc negative %s: faults %u, code 0x%x (expect 0x%x)", n.name, ecount,
                      efirst[3], n.code);
        Report(ecount >= 1 && efirst[3] == n.code, text);
    }
}

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc < 3) {
            std::fprintf(stderr, "usage: gcn_gfx_fixture <common_prelude.msl> <manifest> [print_msl_dir]\n");
            return 2;
        }
        bool ok = false;
        g_common = ReadFile(argv[1], &ok);
        if (!ok) {
            std::fprintf(stderr, "cannot read %s\n", argv[1]);
            return 2;
        }
        RunSmoke(g_common, argv[2], argc > 3 ? argv[3] : "");
        Guest g;
        Runner r;
        if (!g.Init() || !r.Init()) {
            Report(false, "synthetic setup: guest windows or Metal device");
        } else {
            TestVsFetch(g, r);
            TestPsInterpExport(g, r);
            TestImageLoadMip(g, r);
            TestImageSample(g, r);
            TestDerivativeLod(g, r);
            TestBlockCompressed(g, r);
            TestNarrowFormats(g, r);
        }
        std::printf("FIXTURE: %d pass, %d fail\n", g_pass, g_fail);
        return g_fail == 0 ? 0 : 1;
    }
}
