// SPDX-License-Identifier: GPL-2.0-or-later
//
// Fixture for the draw executor (local/ps4recomp-full/pkg/runtime/modules/libSceGnmDriver/ps4_gcn_draw.{h,mm}).
//
// Shader functions are hand-written MSL with the translator contract signatures (no
// GCN decode). Guest memory is a 16 MiB window A at guest 0 and a 16 MiB window B at
// guest 0x10_0000_0000. Render targets are tiled (tile mode 10) and read back with the
// ps4_tiling_* functions. Expected values come from CPU code in this file. The CPU
// rasterizer is written separately from the executor, with the same stated rules:
// 1/256-pixel fixed point, pixel centers at +0.5, top-left fill rule, and
// perspective-correct barycentrics.
//
// Usage: gcn_draw_fixture   (prints one PASS/FAIL line per check, nonzero exit on failure)

#include "ps4_gcn_draw.h"
#include "ps4_gcn_msl.h"

#include "ps4_gpu_tiling.h"

#import <Foundation/Foundation.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_passes = 0;

constexpr uint64_t kWinASize = 16ull << 20;
constexpr uint64_t kWinBBase = 0x1000000000ull;
constexpr uint64_t kWinBSize = 16ull << 20;
constexpr uint64_t kRT = 0x100000;        // render target, window A
constexpr uint64_t kVtx = 0x300000;       // vertex records
constexpr uint64_t kIdx = 0x340000;       // index buffer
constexpr uint32_t kSentinel = 0x5a5a5a5a;
constexpr uint32_t kW = 256;
constexpr uint32_t kH = 128;

uint8_t *g_a = nullptr;
uint8_t *g_b = nullptr;
GcnGuestWindows g_win;

// ---------------------------------------------------------------------------
// Shader sources (translator-shaped). The VS and PS functions are the only code that
// differs between tests; the executor composes the rest.

// VS for RECTLIST. ud.s[0..3] = float bits of NDC x0, y0 (corner B, top-left) and x1, y1 (opposite).
// vid 0 = B, vid 1 = A (x0, y1), vid 2 = C (x1, y0). Param 0 = (u, v) = (0,0), (0,1), (1,0).
const char *kVsRectMsl = R"MSL(
bool gcn_vs_rect(uint vid, thread const GcnUserData &ud, GcnWindows mem, GcnErr err,
                 thread float4 &pos, thread float4 *params) {
    float x0 = as_type<float>(ud.s[0]);
    float y0 = as_type<float>(ud.s[1]);
    float x1 = as_type<float>(ud.s[2]);
    float y1 = as_type<float>(ud.s[3]);
    uint k = vid % 3u;
    float px = (k == 2u) ? x1 : x0;
    float py = (k == 1u) ? y1 : y0;
    pos = float4(px, py, as_type<float>(ud.s[4]), 1.0f);
    params[0] = float4((k == 2u) ? 1.0f : 0.0f, (k == 1u) ? 1.0f : 0.0f, 0.0f, 1.0f);
    return true;
}
)MSL";

// VS for indexed triangles. Vertex record (32 bytes): x, y, w, unused, r, g, b, a.
// Position is (x*w, y*w, z*w, w) with z = record field 3, so the screen position is (x, y) and w
// drives perspective.
// ud.s[0] = guest address of the vertex records (window A).
const char *kVsVtxMsl = R"MSL(
bool gcn_vs_vtx(uint vid, thread const GcnUserData &ud, GcnWindows mem, GcnErr err,
                thread float4 &pos, thread float4 *params) {
    ulong addr = ulong(ud.s[0]) + ulong(vid) * 32ul;
    if (addr >= mem.a_size || addr + 32ul > mem.a_size) {
        atomic_fetch_add_explicit(err.count, 1u, memory_order_relaxed);
        return false;
    }
    device const float *f = (device const float *)(mem.a + addr);
    float w = f[2];
    pos = float4(f[0] * w, f[1] * w, f[3] * w, w);
    params[0] = float4(f[4], f[5], f[6], f[7]);
    return true;
}
)MSL";

// PS: interpolated param 0 (attr0 = P0, attr1 = P1, attr2 = P2; I = ij.x, J = ij.y).
const char *kPsColorMsl = R"MSL(
bool gcn_ps_color(thread const GcnPsIn &in, thread const GcnUserData &ud, GcnWindows mem, GcnErr err,
                  thread float4 *mrt) {
    mrt[0] = in.attr0[0] + in.ij.x * (in.attr1[0] - in.attr0[0]) + in.ij.y * (in.attr2[0] - in.attr0[0]);
    return true;
}
)MSL";

// PS: barycentrics as color (R = I, G = J).
const char *kPsIjMsl = R"MSL(
bool gcn_ps_ij(thread const GcnPsIn &in, thread const GcnUserData &ud, GcnWindows mem, GcnErr err,
               thread float4 *mrt) {
    mrt[0] = float4(in.ij.x, in.ij.y, 0.0f, 1.0f);
    return true;
}
)MSL";

// PS: constant color from ud.s[0..3] (float bits).
const char *kPsConstMsl = R"MSL(
bool gcn_ps_const(thread const GcnPsIn &in, thread const GcnUserData &ud, GcnWindows mem, GcnErr err,
                  thread float4 *mrt) {
    mrt[0] = float4(as_type<float>(ud.s[0]), as_type<float>(ud.s[1]), as_type<float>(ud.s[2]),
                    as_type<float>(ud.s[3]));
    return true;
}
)MSL";

// ---------------------------------------------------------------------------
// Guest memory helpers.

uint32_t Rd32(uint64_t addr) {
    uint32_t v = 0;
    std::memcpy(&v, g_a + addr, 4);
    return v;
}

void Wr32(uint64_t addr, uint32_t v) { std::memcpy(g_a + addr, &v, 4); }
void Wr16(uint64_t addr, uint16_t v) { std::memcpy(g_a + addr, &v, 2); }
void Wrf(uint64_t addr, float v) { std::memcpy(g_a + addr, &v, 4); }

uint32_t FBits(float f) {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    return v;
}

void FillRt(uint64_t rt, uint64_t bytes, uint8_t value) { std::memset(g_a + rt, value, bytes); }


GcnDrawState BaseState(uint32_t prim, uint32_t count, uint32_t info, uint32_t attrib = 10) {
    GcnDrawState s;
    s.primitive_type = prim;
    s.index_count = count;
    s.draw_initiator = 2;  // auto index
    s.num_instances = 1;
    s.viewport[0] = FBits(kW / 2.0f);
    s.viewport[1] = FBits(kW / 2.0f);
    s.viewport[2] = FBits(-(kH / 2.0f));
    s.viewport[3] = FBits(kH / 2.0f);
    s.viewport[4] = FBits(0.5f);
    s.viewport[5] = FBits(0.5f);
    s.vte_cntl = 0x43f;
    s.screen_scissor_tl = 0;
    s.screen_scissor_br = kW | (kH << 16);
    s.su_sc_mode_cntl = 0x240;
    s.spi_ps_in_control = 1;  // NUM_INTERP = 1
    s.ps_input_cntl[0] = 0;   // OFFSET 0
    s.cb_target_mask = 0xf;
    s.cb_shader_mask = 0xf;
    s.cb_color_control = 0x00cc0010;  // CB_NORMAL, ROP3 COPY
    s.cb_base[0] = static_cast<uint32_t>(kRT >> 8);
    s.cb_pitch[0] = kW / 8 - 1;
    s.cb_slice[0] = (kW * kH) / 64 - 1;
    s.cb_info[0] = info;
    s.cb_attrib[0] = attrib;
    s.db_z_info = 0;
    s.db_depth_control = 0;
    return s;
}

// VS param/PS input setup for RECTLIST ud values: NDC corners of the sub-rectangle
// [sx0, sx1) x [sy0, sy1) in screen pixels (sy0 is the top edge).
void SetRectUd(GcnDrawState &s, double sx0, double sy0, double sx1, double sy1) {
    const float x0 = static_cast<float>((sx0 - kW / 2.0) / (kW / 2.0));
    const float x1 = static_cast<float>((sx1 - kW / 2.0) / (kW / 2.0));
    const float y0 = static_cast<float>((kH / 2.0 - sy0) / (kH / 2.0));
    const float y1 = static_cast<float>((kH / 2.0 - sy1) / (kH / 2.0));
    s.vs_user[0] = FBits(x0);
    s.vs_user[1] = FBits(y0);
    s.vs_user[2] = FBits(x1);
    s.vs_user[3] = FBits(y1);
}

void SetConstUd(GcnDrawState &s, float r, float g, float b, float a) {
    s.ps_user[0] = FBits(r);
    s.ps_user[1] = FBits(g);
    s.ps_user[2] = FBits(b);
    s.ps_user[3] = FBits(a);
}

// NDC z of the RECTLIST (VS ud.s[4]). With the viewport z scale 0.5 and offset 0.5 the stored
// depth is z * 0.5 + 0.5.
void SetRectZ(GcnDrawState &s, float z_ndc) { s.vs_user[4] = FBits(z_ndc); }

// Depth surface in window A: Z32_FLOAT, tile mode 0, tile split 64 bytes, same size as kRT.
constexpr uint64_t kDB = 0x380000;
constexpr uint32_t kDbZInfo = 0xa0000003u;
constexpr uint32_t kDbSize = (kW / 8 - 1) | ((kH / 8 - 1) << 11);
constexpr uint32_t kLess = 1, kLequal = 3, kAlways = 7;

// DB_DEPTH_CONTROL: Z_ENABLE, optional Z_WRITE_ENABLE, ZFUNC.
constexpr uint32_t DcFunc(uint32_t fn, bool write) { return 0x2u | (write ? 0x4u : 0u) | (fn << 4); }

GcnDrawState WithDepth(GcnDrawState s, uint32_t dc) {
    s.db_z_info = kDbZInfo;
    s.db_depth_control = dc;
    s.db_z_read_base = static_cast<uint32_t>(kDB >> 8);
    s.db_z_write_base = static_cast<uint32_t>(kDB >> 8);
    s.db_depth_size = kDbSize;
    return s;
}

Ps4TiledSurface DepthSurface() {
    Ps4TiledSurface d{};
    const int rc = ps4_tiling_depth_surface_init(&d, 0, 32, 0, kW, kH);
    if (rc != PS4_TILING_OK) {
        std::fprintf(stderr, "depth surface init failed: %s\n", ps4_tiling_error_string(rc));
        std::exit(2);
    }
    return d;
}

void FillDepth(float v) {
    const Ps4TiledSurface d = DepthSurface();
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            Wrf(kDB + ps4_tiling_element_offset(&d, x, y), v);
        }
    }
}

// Surface layout for readback.
Ps4TiledSurface Surface(uint32_t w, uint32_t h) {
    Ps4TiledSurface s{};
    const int rc = ps4_tiling_surface_init(&s, 10, 32, w, h, 1);
    if (rc != PS4_TILING_OK) {
        std::fprintf(stderr, "surface init failed: %s\n", ps4_tiling_error_string(rc));
        std::exit(2);
    }
    return s;
}

uint32_t PixelWord(const Ps4TiledSurface &s, uint64_t rt, uint32_t x, uint32_t y) {
    const uint64_t off = ps4_tiling_element_offset(&s, x, y);
    return Rd32(rt + off);
}

// Reports one check.
void Report(const std::string &name, bool ok, const std::string &detail) {
    if (ok) {
        ++g_passes;
        std::printf("PASS %s %s\n", name.c_str(), detail.c_str());
    } else {
        ++g_failures;
        std::printf("FAIL %s %s\n", name.c_str(), detail.c_str());
    }
    std::fflush(stdout);
}

// Snapshot of window A used to verify that nothing outside the render target changed.
std::vector<uint8_t> g_snapshot;

struct RunResult {
    int rc;
    std::string err;
    bool guard_ok;
};

// Runs one draw. The snapshot covers all of window A, so the check is: only the bytes of
// [rt, rt + rt_bytes) may change.
RunResult Run(const GcnDrawState &s, const char *vs, const char *vs_fn, uint32_t pc, const char *ps,
              const char *ps_fn, uint32_t mrt_mask, bool deriv, uint64_t rt, uint64_t rt_bytes) {
    g_snapshot.assign(g_a, g_a + kWinASize);
    char err[512] = {0};
    const int rc = ps4_gcn_draw_execute(&s, vs, vs_fn, pc, ps, ps_fn, mrt_mask, deriv, &g_win, err, sizeof err);
    bool guard = true;
    for (uint64_t i = 0; i < kWinASize && guard; ++i) {
        if (i >= rt && i < rt + rt_bytes) continue;
        if (g_a[i] != g_snapshot[i]) guard = false;
    }
    return RunResult{rc, err, guard};
}

// Checks every pixel of a 256x128 target against a per-pixel expectation. `covered`
// false means the pixel must still hold the sentinel bytes. Channel values are UNORM8.
struct PixExp {
    bool covered;
    double c[4];
};

std::string Pix(int x, int y) { return "(" + std::to_string(x) + "," + std::to_string(y) + ")"; }

bool CheckRgba8(const std::string &name, uint64_t rt, bool alt, int tol, const std::function<PixExp(int, int)> &fn) {
    const Ps4TiledSurface surf = Surface(kW, kH);
    int bad = 0, maxd = 0, ones = 0;
    std::string first;
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            const PixExp e = fn(static_cast<int>(x), static_cast<int>(y));
            const uint32_t word = PixelWord(surf, rt, x, y);
            if (!e.covered) {
                if (word != kSentinel) {
                    if (bad++ == 0) first = "uncovered " + Pix(x, y) + " changed to " + std::to_string(word);
                }
                continue;
            }
            // Byte order: STD = R,G,B,A; ALT = B,G,R,A (channel 0 lowest).
            const int shade_idx[4] = {alt ? 2 : 0, 1, alt ? 0 : 2, 3};  // R,G,B,A byte positions
            for (int ch = 0; ch < 4; ++ch) {
                const double v = std::min(std::max(e.c[ch], 0.0), 1.0);
                const int want = static_cast<int>(std::floor(v * 255.0 + 0.5));
                const int got = (word >> (8 * shade_idx[ch])) & 0xff;
                const int d = std::abs(got - want);
                if (d > maxd) maxd = d;
                if (d == 1) ++ones;
                if (d > tol) {
                    if (bad++ == 0) {
                        first = "pixel " + Pix(x, y) + " channel " + std::to_string(ch) + " got " + std::to_string(got) +
                                " want " + std::to_string(want);
                    }
                    break;
                }
            }
        }
    }
    const std::string detail = bad ? ("mismatch pixels=" + std::to_string(bad) + " first: " + first)
                                   : ("all " + std::to_string(kW * kH) + " pixels match (max diff " +
                                      std::to_string(maxd) + ", off-by-one " + std::to_string(ones) + " channel values)");
    Report(name, bad == 0, detail);
    return bad == 0;
}

// Exact check for a constant word per covered pixel.
bool CheckWord(const std::string &name, uint64_t rt, uint32_t word_covered, const std::function<bool(int, int)> &covered) {
    const Ps4TiledSurface surf = Surface(kW, kH);
    int bad = 0;
    std::string first;
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            const uint32_t word = PixelWord(surf, rt, x, y);
            const uint32_t want = covered(static_cast<int>(x), static_cast<int>(y)) ? word_covered : kSentinel;
            if (word != want) {
                if (bad++ == 0) {
                    char hx[40];
                    std::snprintf(hx, sizeof hx, " got 0x%08x want 0x%08x", word, want);
                    first = Pix(x, y) + hx;
                }
            }
        }
    }
    char hx[16];
    std::snprintf(hx, sizeof hx, "0x%08x", word_covered);
    Report(name, bad == 0, bad ? ("mismatch pixels=" + std::to_string(bad) + " first " + first)
                               : (std::string("all pixels match word ") + hx));
    return bad == 0;
}

// Coverage of an axis-aligned sub-rectangle [X0,X1) x [Y0,Y1) in pixel-center terms.
// Every depth pixel must equal the expectation (within 1e-6).
bool CheckDepth(const std::string &name, const std::function<float(int, int)> &fn) {
    const Ps4TiledSurface d = DepthSurface();
    int bad = 0;
    std::string first;
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            float got = 0.0f;
            std::memcpy(&got, g_a + kDB + ps4_tiling_element_offset(&d, x, y), 4);
            const float want = fn(static_cast<int>(x), static_cast<int>(y));
            if (!(std::fabs(got - want) <= 1e-6f)) {
                if (bad == 0) first = Pix(static_cast<int>(x), static_cast<int>(y)) + " got " + std::to_string(got) + " want " + std::to_string(want);
                ++bad;
            }
        }
    }
    Report(name, bad == 0, bad == 0 ? "all depth pixels match" : std::to_string(bad) + " depth pixels differ, first " + first);
    return bad == 0;
}

bool InRect(int x, int y, double X0, double Y0, double X1, double Y1) {
    const double cx = x + 0.5, cy = y + 0.5;
    return cx >= X0 && cx < X1 && cy >= Y0 && cy < Y1;
}

// ---------------------------------------------------------------------------
// Independent CPU rasterizer for triangle lists (used for TRILIST and TRISTRIP expectations).
// Vertices: screen position in pixels (multiples of 1/256), clip w (power of two), color.

struct CpuVert {
    double sx, sy, w;
    double c[4];
    double z = 0.0;  // NDC z (record field 3)
};

struct CpuPix {
    bool covered = false;
    double color[4] = {0, 0, 0, 0};
    double ij[2] = {0, 0};
    double z = 0;  // interpolated NDC z (linear for w = 1)
};

// Returns coverage and interpolated values for one pixel center, or covered=false.
// Vertices are in the order given; the rule works on the orientation-normalized triangle.
CpuPix CpuSample(const CpuVert v[3], int px, int py) {
    CpuPix out;
    int64_t X[3], Y[3];
    for (int k = 0; k < 3; ++k) {
        X[k] = static_cast<int64_t>(std::llround(v[k].sx * 256.0));
        Y[k] = static_cast<int64_t>(std::llround(v[k].sy * 256.0));
    }
    int order[3] = {0, 1, 2};
    int64_t area2 = (X[1] - X[0]) * (Y[2] - Y[0]) - (Y[1] - Y[0]) * (X[2] - X[0]);
    if (area2 == 0) return out;
    if (area2 < 0) {  // normalize to positive area, as the executor does
        std::swap(order[1], order[2]);
        area2 = -area2;
    }
    const int64_t cx = static_cast<int64_t>(px) * 256 + 128;
    const int64_t cy = static_cast<int64_t>(py) * 256 + 128;
    int64_t e[3];  // e[k] = twice the area of (pixel, edge opposite order[k])
    for (int k = 0; k < 3; ++k) {
        const int a = order[(k + 1) % 3], b = order[(k + 2) % 3];
        e[k] = (X[b] - X[a]) * (cy - Y[a]) - (Y[b] - Y[a]) * (cx - X[a]);
    }
    for (int k = 0; k < 3; ++k) {
        const int a = order[(k + 1) % 3], b = order[(k + 2) % 3];
        const int64_t dx = X[b] - X[a], dy = Y[b] - Y[a];
        const bool owned = dy < 0 || (dy == 0 && dx > 0);
        if (e[k] < 0 || (e[k] == 0 && !owned)) return out;
    }
    // Perspective-correct barycentrics of the pixel center.
    double b[3], num[3], sum = 0.0;
    for (int k = 0; k < 3; ++k) {
        b[k] = static_cast<double>(e[k]) / static_cast<double>(area2);
        num[k] = b[k] / v[order[k]].w;
        sum += num[k];
    }
    double lam[3];
    for (int k = 0; k < 3; ++k) lam[k] = num[k] / sum;
    out.covered = true;
    for (int ch = 0; ch < 4; ++ch) {
        out.color[ch] = 0.0;
        for (int k = 0; k < 3; ++k) out.color[ch] += lam[k] * v[order[k]].c[ch];
    }
    out.ij[0] = lam[1];
    out.ij[1] = lam[2];
    out.z = 0.0;
    for (int k = 0; k < 3; ++k) out.z += lam[k] * v[order[k]].z;
    return out;
}

// Pixel expectation for a list of triangles drawn in order. Later triangles overwrite
// earlier ones (no blend). `which` selects the output (color or ij).
PixExp TriExpect(const std::vector<std::array<CpuVert, 3>> &tris, int x, int y, bool ij) {
    PixExp e{false, {0, 0, 0, 0}};
    for (const auto &t : tris) {
        CpuPix p = CpuSample(t.data(), x, y);
        if (!p.covered) continue;
        e.covered = true;
        if (ij) {
            e.c[0] = p.ij[0];
            e.c[1] = p.ij[1];
            e.c[2] = 0.0;
            e.c[3] = 1.0;
        } else {
            for (int ch = 0; ch < 4; ++ch) e.c[ch] = p.color[ch];
        }
    }
    return e;
}

// Writes the vertex records for the triangle test. Returns the vertex count.
void WriteVertices(const std::vector<CpuVert> &verts) {
    for (size_t i = 0; i < verts.size(); ++i) {
        const CpuVert &v = verts[i];
        const uint64_t base = kVtx + i * 32;
        // NDC from screen: x = (sx - W/2)/(W/2), y = (H/2 - sy)/(H/2).
        const float x = static_cast<float>((v.sx - kW / 2.0) / (kW / 2.0));
        const float y = static_cast<float>((kH / 2.0 - v.sy) / (kH / 2.0));
        Wrf(base + 0, x);
        Wrf(base + 4, y);
        Wrf(base + 8, static_cast<float>(v.w));
        Wrf(base + 12, static_cast<float>(v.z));
        Wrf(base + 16, static_cast<float>(v.c[0]));
        Wrf(base + 20, static_cast<float>(v.c[1]));
        Wrf(base + 24, static_cast<float>(v.c[2]));
        Wrf(base + 28, static_cast<float>(v.c[3]));
    }
}

// Exact pixel value of the expected triangle output encoded as UNORM8 with the same
// rounding, used for TRILIST/TRISTRIP checks at +-1 tolerance.

// ---------------------------------------------------------------------------
// Tests.

// 1a. RECTLIST sub-rectangle, constant color, COLOR_8_8_8_8 UNORM COMP_SWAP ALT (0x80008828).
void TestRectSubConst() {
    const double X0 = 12.5, Y0 = 9.75, X1 = 200.25, Y1 = 70.5;
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    GcnDrawState s = BaseState(0x11, 3, 0x80008828);
    SetRectUd(s, X0, Y0, X1, Y1);
    // Values away from the 1/255 rounding ties so float32 and double agree.
    const float cr = 0.31f, cg = 0.62f, cb = 0.88f, ca = 0.5f;
    SetConstUd(s, cr, cg, cb, ca);
    RunResult r = Run(s, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report("rect_sub_const_8888_alt", false, "rc=" + std::to_string(r.rc) + " " + r.err);
        return;
    }
    // ALT byte order: B (byte 0), G, R (byte 2), A (byte 3). Expected word per channel by value.
    const uint32_t want = (static_cast<uint32_t>(std::floor(double(cb) * 255 + 0.5)) << 0) |
                          (static_cast<uint32_t>(std::floor(double(cg) * 255 + 0.5)) << 8) |
                          (static_cast<uint32_t>(std::floor(double(cr) * 255 + 0.5)) << 16) |
                          (static_cast<uint32_t>(std::floor(double(ca) * 255 + 0.5)) << 24);
    CheckWord("rect_sub_const_8888_alt_pixels", kRT, want, [&](int x, int y) {
        return InRect(x, y, X0, Y0, X1, Y1);
    });
    Report("rect_sub_const_guard", r.guard_ok, r.guard_ok ? "only the render target changed" : "bytes outside the target changed");
}

// 1b. Full-screen RECTLIST, 256x128, derivatives flag on (helper lanes), constant color.
void TestRectFullScreen() {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    GcnDrawState s = BaseState(0x11, 3, 0x80008828);
    SetRectUd(s, 0.0, 0.0, kW, kH);
    SetConstUd(s, 1.0f, 0.0f, 0.5f, 1.0f);
    RunResult r = Run(s, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, true, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report("rect_fullscreen_const_derivs", false, "rc=" + std::to_string(r.rc) + " " + r.err);
        return;
    }
    // ALT: byte0 = B (0.5 -> 127.5 rounds half-up to 128), byte1 = G (0), byte2 = R (1.0 -> 255), byte3 = A (255).
    const uint32_t exact = 128u | (0u << 8) | (255u << 16) | (255u << 24);
    CheckWord("rect_fullscreen_const_derivs_pixels", kRT, exact, [](int, int) { return true; });
    Report("rect_fullscreen_guard", r.guard_ok, r.guard_ok ? "only the render target changed" : "bytes outside the target changed");
}

// 1c. Same sub-rectangle with the interpolated parameter (gradient), every pixel within +-1.
void TestRectGradient() {
    const double X0 = 12.5, Y0 = 9.75, X1 = 200.25, Y1 = 70.5;
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    GcnDrawState s = BaseState(0x11, 3, 0x80008828);
    SetRectUd(s, X0, Y0, X1, Y1);
    RunResult r = Run(s, kVsRectMsl, "gcn_vs_rect", 1, kPsColorMsl, "gcn_ps_color", 1, false, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report("rect_gradient_8888_alt", false, "rc=" + std::to_string(r.rc) + " " + r.err);
        return;
    }
    CheckRgba8("rect_gradient_8888_alt", kRT, true, 1, [&](int x, int y) {
        PixExp e{InRect(x, y, X0, Y0, X1, Y1), {0, 0, 0, 1}};
        // Affine on the rectangle: u runs 0 -> 1 across X, v runs 0 -> 1 across Y.
        e.c[0] = (x + 0.5 - X0) / (X1 - X0);  // R = u (ALT places R at byte 2)
        e.c[1] = (y + 0.5 - Y0) / (Y1 - Y0);  // G = v
        e.c[2] = 0.0;
        e.c[3] = 1.0;
        return e;
    });
    Report("rect_gradient_guard", r.guard_ok, r.guard_ok ? "only the render target changed" : "bytes outside the target changed");
}

// 2a. TRILIST through the index buffer (16-bit). Two triangles with perspective w.
void TestTriList() {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    // Screen-space vertices (multiples of 1/8 px so NDC conversion is exact in float).
    std::vector<CpuVert> verts = {
        {20.25, 30.5, 1.0, {1.0, 0.0, 0.0, 1.0}},
        {180.0, 14.5, 2.0, {0.0, 1.0, 0.0, 1.0}},
        {90.5, 110.75, 0.5, {0.0, 0.0, 1.0, 1.0}},
        {200.5, 100.0, 4.0, {0.5, 0.25, 0.75, 1.0}},
    };
    WriteVertices(verts);
    // Indices 0,1,2 and 1,3,2 (16-bit) at kIdx.
    const uint16_t idx[6] = {0, 1, 2, 1, 3, 2};
    std::memcpy(g_a + kIdx, idx, sizeof idx);
    std::vector<std::array<CpuVert, 3>> tris = {
        {verts[0], verts[1], verts[2]},
        {verts[1], verts[3], verts[2]},
    };
    GcnDrawState s = BaseState(0x04, 6, 0x80008828);
    s.draw_initiator = 0;  // DMA index buffer
    s.index_base = kIdx;
    s.index_type = 0;      // 16-bit
    s.vs_user[0] = static_cast<uint32_t>(kVtx);
    RunResult r = Run(s, kVsVtxMsl, "gcn_vs_vtx", 1, kPsColorMsl, "gcn_ps_color", 1, false, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report("trilist_indexed_color_8888_alt", false, "rc=" + std::to_string(r.rc) + " " + r.err);
        return;
    }
    CheckRgba8("trilist_indexed_color_8888_alt", kRT, true, 1, [&](int x, int y) {
        return TriExpect(tris, x, y, false);
    });
    Report("trilist_guard", r.guard_ok, r.guard_ok ? "only the render target changed" : "bytes outside the target changed");

    // PS barycentrics (I = ij.x, J = ij.y), same geometry.
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    RunResult r2 = Run(s, kVsVtxMsl, "gcn_vs_vtx", 1, kPsIjMsl, "gcn_ps_ij", 1, false, kRT, kW * kH * 4);
    if (r2.rc != 0) {
        Report("trilist_ij_8888_alt", false, "rc=" + std::to_string(r2.rc) + " " + r2.err);
        return;
    }
    CheckRgba8("trilist_ij_8888_alt", kRT, true, 1, [&](int x, int y) {
        return TriExpect(tris, x, y, true);
    });
}

// 2b. TRISTRIP of four vertices (two triangles, odd triangle swapped), 32-bit indices,
// and overlapping triangles drawn in one draw: the later triangle must win.
// Depth clip: TRILIST triangle with NDC z -1.5 at one vertex (screen depth -0.25). Pixels whose
// interpolated NDC z is outside [-1, 1] are clipped, so they are not covered, not colored and not
// depth-written. With w = 1 the clip plane is linear in screen space, so the expectation is exact.
// A second draw with all vertices outside the range draws nothing and does not fault.
void TestDepthClipTriangle() {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    FillDepth(1.0f);
    std::vector<CpuVert> verts = {
        {20.25, 30.5, 1.0, {1.0, 0.0, 0.0, 1.0}, -1.5},
        {200.5, 40.0, 1.0, {0.0, 1.0, 0.0, 1.0}, 0.5},
        {100.75, 120.0, 1.0, {0.0, 0.0, 1.0, 1.0}, 0.5},
    };
    WriteVertices(verts);
    std::vector<std::array<CpuVert, 3>> tris = {{verts[0], verts[1], verts[2]}};
    GcnDrawState s = WithDepth(BaseState(0x04, 3, 0x80008828), DcFunc(kAlways, true));
    s.vs_user[0] = static_cast<uint32_t>(kVtx);
    RunResult r = Run(s, kVsVtxMsl, "gcn_vs_vtx", 1, kPsColorMsl, "gcn_ps_color", 1, false, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report("depth_clip_triangle", false, "rc=" + std::to_string(r.rc) + " " + r.err);
        return;
    }
    auto inrange = [&](int x, int y, CpuPix &p) {
        p = CpuSample(tris[0].data(), x, y);
        return p.covered && p.z >= -1.0 && p.z <= 1.0;
    };
    CheckRgba8("depth_clip_triangle_color", kRT, true, 1, [&](int x, int y) {
        CpuPix p;
        PixExp e{false, {0, 0, 0, 0}};
        if (inrange(x, y, p)) {
            e.covered = true;
            for (int ch = 0; ch < 4; ++ch) e.c[ch] = p.color[ch];
        }
        return e;
    });
    CheckDepth("depth_clip_triangle_depth", [&](int x, int y) {
        CpuPix p;
        return inrange(x, y, p) ? static_cast<float>(0.5 * p.z + 0.5) : 1.0f;
    });
    bool guard = true;  // only the render target and the depth surface may change
    for (uint64_t i = 0; i < kWinASize && guard; ++i) {
        const bool in_rt = i >= kRT && i < kRT + kW * kH * 4;
        const bool in_db = i >= kDB && i < kDB + kW * kH * 4;
        if (!in_rt && !in_db && g_a[i] != g_snapshot[i]) guard = false;
    }
    Report("depth_clip_triangle_guard", guard, guard ? "only the render target and depth surface changed" : "bytes outside the target changed");

    // All vertices behind the far plane: nothing is drawn, no fault.
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    FillDepth(1.0f);
    std::vector<CpuVert> far = {
        {20.25, 30.5, 1.0, {1.0, 0.0, 0.0, 1.0}, 2.0},
        {200.5, 40.0, 1.0, {0.0, 1.0, 0.0, 1.0}, 3.0},
        {100.75, 120.0, 1.0, {0.0, 0.0, 1.0, 1.0}, 2.5},
    };
    WriteVertices(far);
    RunResult rf = Run(s, kVsVtxMsl, "gcn_vs_vtx", 1, kPsColorMsl, "gcn_ps_color", 1, false, kRT, kW * kH * 4);
    bool untouched = rf.rc == 0;
    for (uint32_t i = 0; i < kW * kH * 4 && untouched; ++i) untouched = g_a[kRT + i] == 0x5a;
    Report("depth_clip_all_outside", untouched, untouched ? "rc=0, nothing drawn" : "rc=" + std::to_string(rf.rc) + " " + rf.err);
}

// TRIFAN of four vertices: triangles (0,1,2) and (0,2,3) in API order (fan hub is vertex 0).
void TestTriFan() {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    std::vector<CpuVert> verts = {
        {20.5, 20.5, 1.0, {1.0, 0.0, 0.0, 1.0}},
        {120.25, 30.0, 1.0, {0.0, 1.0, 0.0, 1.0}},
        {110.0, 110.5, 1.0, {0.0, 0.0, 1.0, 1.0}},
        {25.0, 100.5, 1.0, {1.0, 1.0, 0.0, 1.0}},
    };
    WriteVertices(verts);
    const uint32_t idx[4] = {0, 1, 2, 3};
    std::memcpy(g_a + kIdx, idx, sizeof idx);
    std::vector<std::array<CpuVert, 3>> tris = {
        {verts[0], verts[1], verts[2]},
        {verts[0], verts[2], verts[3]},
    };
    GcnDrawState s = BaseState(0x05, 4, 0x80008828);
    s.draw_initiator = 0;
    s.index_base = kIdx;
    s.index_type = 1;  // 32-bit indices
    s.vs_user[0] = static_cast<uint32_t>(kVtx);
    RunResult r = Run(s, kVsVtxMsl, "gcn_vs_vtx", 1, kPsIjMsl, "gcn_ps_ij", 1, false, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report("trifan_32bit_ij_8888", false, "rc=" + std::to_string(r.rc) + " " + r.err);
        return;
    }
    CheckRgba8("trifan_32bit_ij_8888", kRT, true, 1, [&](int x, int y) {
        return TriExpect(tris, x, y, true);
    });
    Report("trifan_guard", r.guard_ok, r.guard_ok ? "only the render target changed" : "bytes outside the target changed");
}

void TestTriStripAndOrder() {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    std::vector<CpuVert> verts = {
        {10.5, 10.5, 1.0, {1.0, 0.0, 0.0, 1.0}},
        {120.25, 40.0, 1.0, {0.0, 1.0, 0.0, 1.0}},
        {30.0, 100.5, 2.0, {0.0, 0.0, 1.0, 1.0}},
        {140.5, 110.0, 2.0, {1.0, 1.0, 0.0, 1.0}},
    };
    WriteVertices(verts);
    const uint32_t idx[4] = {0, 1, 2, 3};
    std::memcpy(g_a + kIdx, idx, sizeof idx);
    // Strip triangles: (0,1,2) and (2,1,3) in the strip's swapped order: (1,2,3)? the
    // executor emits (k+1, k, k+2) for odd k, so triangle 1 = (2, 1, 3).
    std::vector<std::array<CpuVert, 3>> tris = {
        {verts[0], verts[1], verts[2]},
        {verts[2], verts[1], verts[3]},
    };
    GcnDrawState s = BaseState(0x06, 4, 0x80008828);
    s.draw_initiator = 0;
    s.index_base = kIdx;
    s.index_type = 1;  // 32-bit indices
    s.vs_user[0] = static_cast<uint32_t>(kVtx);
    // The 32-bit index buffer is written as dwords.
    std::memcpy(g_a + kIdx, idx, sizeof idx);
    RunResult r = Run(s, kVsVtxMsl, "gcn_vs_vtx", 1, kPsIjMsl, "gcn_ps_ij", 1, false, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report("tristrip_32bit_ij_8888_alt", false, "rc=" + std::to_string(r.rc) + " " + r.err);
    } else {
        CheckRgba8("tristrip_32bit_ij_8888_alt", kRT, true, 1, [&](int x, int y) {
            return TriExpect(tris, x, y, true);
        });
        Report("tristrip_guard", r.guard_ok, r.guard_ok ? "only the render target changed" : "bytes outside the target changed");
    }

    // Overlap and order: triangle A (red) then triangle B (blue) over the same area.
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    std::vector<CpuVert> ov = {
        {20.0, 20.0, 1.0, {1.0, 0.0, 0.0, 1.0}},
        {100.0, 20.0, 1.0, {1.0, 0.0, 0.0, 1.0}},
        {20.0, 100.0, 1.0, {1.0, 0.0, 0.0, 1.0}},
        {20.0, 20.0, 1.0, {0.0, 0.0, 1.0, 1.0}},
        {100.0, 20.0, 1.0, {0.0, 0.0, 1.0, 1.0}},
        {100.0, 100.0, 1.0, {0.0, 0.0, 1.0, 1.0}},
    };
    WriteVertices(ov);
    const uint32_t oidx[6] = {0, 1, 2, 3, 4, 5};
    std::memcpy(g_a + kIdx, oidx, sizeof oidx);
    std::vector<std::array<CpuVert, 3>> otris = {
        {ov[0], ov[1], ov[2]},
        {ov[3], ov[4], ov[5]},
    };
    GcnDrawState so = BaseState(0x04, 6, 0x80008828);
    so.draw_initiator = 0;
    so.index_base = kIdx;
    so.index_type = 1;
    so.vs_user[0] = static_cast<uint32_t>(kVtx);
    RunResult ro = Run(so, kVsVtxMsl, "gcn_vs_vtx", 1, kPsColorMsl, "gcn_ps_color", 1, false, kRT, kW * kH * 4);
    if (ro.rc != 0) {
        Report("trilist_overlap_order", false, "rc=" + std::to_string(ro.rc) + " " + ro.err);
    } else {
        CheckRgba8("trilist_overlap_order", kRT, true, 1, [&](int x, int y) {
            return TriExpect(otris, x, y, false);
        });
    }
}

// 3. Formats.

// 3a. COLOR_2_10_10_10 UNORM, COMP_SWAP STD (0x80008024), constant color.
void TestFmt2101010(const std::string &name, uint32_t info, bool alt) {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    GcnDrawState s = BaseState(0x11, 3, info);
    SetRectUd(s, 0.0, 0.0, kW, kH);
    const float cr = 0.3f, cg = 0.6f, cb = 0.9f;
    SetConstUd(s, cr, cg, cb, 1.0f);
    RunResult r = Run(s, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report(name, false, "rc=" + std::to_string(r.rc) + " " + r.err);
        return;
    }
    const uint32_t r10 = static_cast<uint32_t>(std::floor(double(cr) * 1023 + 0.5));
    const uint32_t g10 = static_cast<uint32_t>(std::floor(double(cg) * 1023 + 0.5));
    const uint32_t b10 = static_cast<uint32_t>(std::floor(double(cb) * 1023 + 0.5));
    const uint32_t a2 = 3;                                                     // 1.0 in 2 bits
    uint32_t want;
    if (!alt) {
        want = r10 | (g10 << 10) | (b10 << 20) | (a2 << 30);  // R low
    } else {
        want = b10 | (g10 << 10) | (r10 << 20) | (a2 << 30);  // B low, R at bits 20..29
    }
    CheckWord(name + "_pixels", kRT, want, [](int, int) { return true; });
    Report(name + "_guard", r.guard_ok, r.guard_ok ? "only the render target changed" : "bytes outside the target changed");
}

// 3b. COLOR_10_11_11 FLOAT (truncate 0x80040718 / by-half 0x80000718) with edge values.
void TestFloat10_11_11(const std::string &name, uint32_t info, float r, float g, float b, uint32_t want) {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    GcnDrawState s = BaseState(0x11, 3, info);
    SetRectUd(s, 0.0, 0.0, kW, kH);
    SetConstUd(s, r, g, b, 1.0f);
    RunResult res = Run(s, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    if (res.rc != 0) {
        Report(name, false, "rc=" + std::to_string(res.rc) + " " + res.err);
        return;
    }
    CheckWord(name, kRT, want, [](int, int) { return true; });
}

// 4. Blend: 0x60010504 (ENABLE, SEP): color SRC_ALPHA/ADD/ONE_MINUS_SRC_ALPHA; alpha ONE/ADD/ZERO.
void TestBlend() {
    // Destination: a gradient in ALT 8888, written with the tiling helper.
    const Ps4TiledSurface surf = Surface(kW, kH);
    std::vector<uint8_t> linear(kW * kH * 4);
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            uint8_t *p = &linear[(y * kW + x) * 4];
            p[0] = static_cast<uint8_t>(x);        // B
            p[1] = static_cast<uint8_t>(y * 2);    // G
            p[2] = static_cast<uint8_t>(255 - x);  // R
            p[3] = 200;                            // A
        }
    }
    if (ps4_tiling_tile(&surf, linear.data(), kW * 4, g_a + kRT) != 0) {
        Report("blend_setup", false, "tiling failed");
        return;
    }
    const std::vector<uint8_t> dst_copy(g_a + kRT, g_a + kRT + kW * kH * 4);

    GcnDrawState s = BaseState(0x11, 3, 0x80008828);
    s.cb_blend_control[0] = 0x60010504;
    SetRectUd(s, 0.0, 0.0, kW, kH);
    SetConstUd(s, 0.8f, 0.2f, 0.4f, 0.5f);
    RunResult r = Run(s, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report("blend_src_alpha_8888_alt", false, "rc=" + std::to_string(r.rc) + " " + r.err);
        return;
    }
    // Expected: out = src * 0.5 + dst * 0.5 (RGB); alpha = src_a * 1 + dst_a * 0 = 0.5.
    // Destination values are decoded to UNORM first (x/255).
    CheckRgba8("blend_src_alpha_8888_alt", kRT, true, 1, [&](int x, int y) {
        // dst_copy is tiled memory: read the logical pixel through the tiling offset.
        const uint64_t off = ps4_tiling_element_offset(&surf, static_cast<uint32_t>(x), static_cast<uint32_t>(y));
        const uint8_t *p = &dst_copy[off];
        const double db = p[0] / 255.0, dg = p[1] / 255.0, dr = p[2] / 255.0;
        PixExp e{true, {0, 0, 0, 0}};
        e.c[0] = 0.8 * 0.5 + dr * 0.5;
        e.c[1] = 0.2 * 0.5 + dg * 0.5;
        e.c[2] = 0.4 * 0.5 + db * 0.5;
        e.c[3] = 0.5;
        return e;
    });
    Report("blend_guard", r.guard_ok, r.guard_ok ? "only the render target changed" : "bytes outside the target changed");
}

// 5a. CB_COLOR_CONTROL MODE=0: the draw succeeds and writes nothing.
void TestModeZeroNoOp() {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    GcnDrawState s = BaseState(0x11, 3, 0x80008828);
    s.cb_color_control = 0x00cc0000;
    SetRectUd(s, 0.0, 0.0, kW, kH);
    SetConstUd(s, 1.0f, 1.0f, 1.0f, 1.0f);
    RunResult r = Run(s, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    CheckWord("mode0_no_write_rc0", kRT, kSentinel, [](int, int) { return true; });
    Report("mode0_rc", r.rc == 0 && r.guard_ok,
           "rc=" + std::to_string(r.rc) + (r.guard_ok ? " target unchanged" : " bytes outside target changed"));
}

// 5b. CB_TARGET_MASK channel mask (R and B only) with the ALT format.
void TestTargetMask() {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    GcnDrawState s = BaseState(0x11, 3, 0x80008828);
    s.cb_target_mask = 0x5;  // R and B
    SetRectUd(s, 0.0, 0.0, kW, kH);
    SetConstUd(s, 0.0f, 1.0f, 0.0f, 0.0f);  // G and A would be 255 and 0 if written
    RunResult r = Run(s, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report("target_mask_rb_only", false, "rc=" + std::to_string(r.rc) + " " + r.err);
        return;
    }
    // ALT: byte0 = B (0.0 -> 0), byte1 = G (kept 0x5a), byte2 = R (0.0 -> 0), byte3 = A (kept 0x5a).
    CheckWord("target_mask_rb_only", kRT, 0x5a005a00u, [](int, int) { return true; });
    Report("target_mask_guard", r.guard_ok, r.guard_ok ? "only the render target changed" : "bytes outside the target changed");
}

// 6. Negative paths: each must fail closed with the expected code and leave memory alone.
void ExpectError(const std::string &name, const GcnDrawState &s, uint32_t mrt, uint64_t rt, uint64_t rt_bytes,
                 int want_rc, const char *needle) {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    RunResult r = Run(s, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", mrt, false, rt, rt_bytes);
    const bool msg_ok = needle == nullptr || r.err.find(needle) != std::string::npos;
    const bool nothing_written = r.guard_ok;
    CheckWord(name + "_target_untouched", kRT, kSentinel, [](int, int) { return true; });
    Report(name, r.rc == want_rc && msg_ok && nothing_written,
           "rc=" + std::to_string(r.rc) + " (want " + std::to_string(want_rc) + ") " + r.err);
}

// GFX7 encodings (same as gcn_gfx_fixture.mm; see gcn-pm4-reference.md).
uint32_t VMovInlineW0(uint32_t vdst, uint32_t code) { return 0x7E000000u | (vdst << 17) | (1u << 9) | code; }
// EXP: w0 and w1 for targets pos/param/mrt; src[] are VGPR indices.
void Exp(uint32_t en, uint32_t target, bool compr, const uint32_t src[4], uint32_t *w0, uint32_t *w1) {
    *w0 = 0xF8000000u | en | (target << 4) | (compr ? 0x400u : 0u) | 0x800u | 0x1000u;
    *w1 = src[0] | (src[1] << 8) | (src[2] << 16) | (src[3] << 24);
}

// A translated VS faults on a buffer load outside the windows. The translator's fault record (pc, address,
// code) must reach the executor's diagnostic unchanged. Program (dword pc): 0 v_mov_b32 v7, 1.0;
// 1..2 buffer_load_format_x v4 (IDXEN, V# in s[8:11], soffset 0); 3..4 exp pos0 v4..v7; 5 s_endpgm.
// The V# base 0x2000000 is outside window A (16 MiB), so every invocation faults at pc 1.
void TestTranslatedVsFault() {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    const uint64_t kProg = 0x1000;
    const uint32_t prog[] = {VMovInlineW0(7, 242), 0xE0002000u, 0x80020400u, 0, 0, 0xBF810000u};
    uint32_t w0 = 0, w1 = 0;
    const uint32_t src_pos[4] = {4, 5, 6, 7};
    Exp(0xF, 12, false, src_pos, &w0, &w1);
    uint32_t code[6];
    std::memcpy(code, prog, sizeof code);
    code[3] = w0;
    code[4] = w1;
    std::memcpy(g_a + kProg, code, sizeof code);

    GcnGfxStageConfig cfg;
    cfg.rsrc1 = 2;              // 12 VGPRs
    cfg.rsrc2 = 12u << 1;       // 12 user SGPRs (V# at s[8:11])
    cfg.user_sgpr[8] = 0x2000000u;  // V# dword 0: base low
    cfg.user_sgpr[9] = 0;           // base high [15:0], stride [29:16]
    cfg.user_sgpr[10] = 16;         // num_records
    cfg.user_sgpr[11] = 0x27000u;   // DATA_FORMAT 32 (4), NUM_FORMAT FLOAT (7)
    GcnGuestWindows w;
    w.a_host = g_a;
    w.a_base = 0;
    w.a_size = kWinASize;
    w.b_host = g_b;
    w.b_base = kWinBBase;
    w.b_size = kWinBSize;
    char terr[512] = {0};
    char *vs_msl = nullptr;
    GcnVsInfo info{};
    if (ps4_gcn_translate_vs(&w, kProg, &cfg, &vs_msl, &info, terr, sizeof terr) != 0) {
        Report("translated_vs_fault_translate", false, std::string("translate: ") + terr);
        return;
    }
    const std::string msl = vs_msl;
    std::free(vs_msl);
    const size_t at = msl.find("gcn_vs_");
    const std::string entry = msl.substr(at, msl.find('(', at) - at);
    GcnDrawState s = BaseState(0x11, 3, 0x80008828);
    s.spi_ps_in_control = 0;  // the VS exports no parameters, so the PS has no interpolants
    // The VS user SGPRs at run time (SPI_SHADER_USER_DATA_VS) must equal the translation-time values.
    for (int k = 8; k < 12; ++k) s.vs_user[k] = cfg.user_sgpr[k];
    SetRectUd(s, 0.0, 0.0, kW, kH);
    SetConstUd(s, 1.0f, 0.0f, 0.0f, 1.0f);
    RunResult r = Run(s, msl.c_str(), entry.c_str(), info.param_count, kPsConstMsl, "gcn_ps_const", 1, false, kRT,
                      kW * kH * 4);
    const bool diag = r.err.find("first at pc 1, address 0x2000000, code 0x00000001") != std::string::npos;
    Report("translated_vs_fault_pc_address", r.rc == -6 && diag && r.guard_ok,
           "rc=" + std::to_string(r.rc) + " " + r.err);
}

// Depth: LESS/LEQUAL/ALWAYS, write and no-write, on a sub-rectangle and on the full target.
void TestDepthRectOrder() {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    FillDepth(1.0f);
    // 1. ALWAYS + write, full screen, z 0 (depth 0.5), red.
    GcnDrawState s1 = WithDepth(BaseState(0x11, 3, 0x80008828), DcFunc(kAlways, true));
    SetRectUd(s1, 0.0, 0.0, kW, kH);
    SetRectZ(s1, 0.0f);
    SetConstUd(s1, 1.0f, 0.0f, 0.0f, 1.0f);
    RunResult r1 = Run(s1, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    if (r1.rc != 0) {
        Report("depth_always_write_full", false, "rc=" + std::to_string(r1.rc) + " " + r1.err);
        return;
    }
    CheckDepth("depth_always_write_full_depth", [](int, int) { return 0.5f; });
    // 2. LESS + write, sub-rectangle [64,192)x[32,96), z -0.5 (depth 0.25), green. Passes where the stored value is 0.5.
    GcnDrawState s2 = WithDepth(BaseState(0x11, 3, 0x80008828), DcFunc(kLess, true));
    SetRectUd(s2, 64.0, 32.0, 192.0, 96.0);
    SetRectZ(s2, -0.5f);
    SetConstUd(s2, 0.0f, 1.0f, 0.0f, 1.0f);
    RunResult r2 = Run(s2, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    // 3. LESS + write, full screen, z -0.5 (depth 0.25), blue. Equal depth (0.25) inside the sub-rectangle
    //    fails, so it stays green; outside it passes (0.25 < 0.5) and becomes blue.
    GcnDrawState s3 = WithDepth(BaseState(0x11, 3, 0x80008828), DcFunc(kLess, true));
    SetRectUd(s3, 0.0, 0.0, kW, kH);
    SetRectZ(s3, -0.5f);
    SetConstUd(s3, 0.0f, 0.0f, 1.0f, 1.0f);
    RunResult r3 = Run(s3, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    if (r2.rc != 0 || r3.rc != 0) {
        Report("depth_less_region", false, "rc=" + std::to_string(r2.rc) + "/" + std::to_string(r3.rc) + " " + r2.err + r3.err);
        return;
    }
    auto inside = [](int x, int y) { return x >= 64 && x < 192 && y >= 32 && y < 96; };
    CheckRgba8("depth_less_region_color", kRT, true, 0, [&](int x, int y) {
        PixExp e{true, {0, 0, 0, 1}};
        if (inside(x, y)) { e.c[1] = 1.0; } else { e.c[2] = 1.0; }
        return e;
    });
    CheckDepth("depth_less_region_depth", [&](int x, int y) { return 0.25f; });
    // 4. LEQUAL + no write, full screen, z 0 (depth 0.5), yellow: 0.5 LEQUAL 0.25 fails everywhere; nothing changes.
    GcnDrawState s4 = WithDepth(BaseState(0x11, 3, 0x80008828), DcFunc(kLequal, false));
    SetRectUd(s4, 0.0, 0.0, kW, kH);
    SetRectZ(s4, 0.0f);
    SetConstUd(s4, 1.0f, 1.0f, 0.0f, 1.0f);
    RunResult r4 = Run(s4, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    if (r4.rc != 0) {
        Report("depth_lequal_no_write", false, "rc=" + std::to_string(r4.rc) + " " + r4.err);
        return;
    }
    CheckRgba8("depth_lequal_no_write_color", kRT, true, 0, [&](int x, int y) {
        PixExp e{true, {0, 0, 0, 1}};
        if (inside(x, y)) { e.c[1] = 1.0; } else { e.c[2] = 1.0; }
        return e;
    });
    CheckDepth("depth_lequal_no_write_depth", [&](int, int) { return 0.25f; });
    // 5. LEQUAL + write, full screen, z -0.5 (depth 0.25), yellow: equal passes, so everything becomes yellow.
    GcnDrawState s5 = WithDepth(BaseState(0x11, 3, 0x80008828), DcFunc(kLequal, true));
    SetRectUd(s5, 0.0, 0.0, kW, kH);
    SetRectZ(s5, -0.5f);
    SetConstUd(s5, 1.0f, 1.0f, 0.0f, 1.0f);
    RunResult r5 = Run(s5, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    if (r5.rc != 0) {
        Report("depth_lequal_equal_pass", false, "rc=" + std::to_string(r5.rc) + " " + r5.err);
        return;
    }
    CheckRgba8("depth_lequal_equal_pass_color", kRT, true, 0, [](int, int) {
        return PixExp{true, {1.0, 1.0, 0.0, 1.0}};
    });
    Report("depth_lequal_guard", r5.guard_ok, r5.guard_ok ? "only the render target and depth surface changed" : "bytes outside the target changed");
}

// Depth with two overlapping triangles drawn in order: the near one (LESS + write) must hide the far one
// wherever both cover a pixel, and the far one stays visible where the near one does not cover.
void TestDepthOverlappingTriangles() {
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    FillDepth(1.0f);
    const std::vector<CpuVert> near = {
        {40.25, 20.5, 1.0, {1.0, 0.0, 0.0, 1.0}, -0.5},
        {200.5, 30.0, 1.0, {1.0, 0.0, 0.0, 1.0}, -0.5},
        {90.5, 110.75, 1.0, {1.0, 0.0, 0.0, 1.0}, -0.5},
    };
    const std::vector<CpuVert> far = {
        {20.5, 60.0, 1.0, {0.0, 0.0, 1.0, 1.0}, 0.5},
        {230.0, 40.25, 1.0, {0.0, 0.0, 1.0, 1.0}, 0.5},
        {120.75, 120.0, 1.0, {0.0, 0.0, 1.0, 1.0}, 0.5},
    };
    // Vertex records at kVtx (near) and kVtx + 96 (far), auto-indexed draws of 3 vertices.
    std::vector<CpuVert> all = near;
    all.insert(all.end(), far.begin(), far.end());
    WriteVertices(all);
    GcnDrawState a = WithDepth(BaseState(0x04, 3, 0x80008828), DcFunc(kLess, true));
    a.vs_user[0] = static_cast<uint32_t>(kVtx);
    RunResult ra = Run(a, kVsVtxMsl, "gcn_vs_vtx", 1, kPsColorMsl, "gcn_ps_color", 1, false, kRT, kW * kH * 4);
    GcnDrawState b = WithDepth(BaseState(0x04, 3, 0x80008828), DcFunc(kLess, true));
    b.vs_user[0] = static_cast<uint32_t>(kVtx + 96);
    RunResult rb = Run(b, kVsVtxMsl, "gcn_vs_vtx", 1, kPsColorMsl, "gcn_ps_color", 1, false, kRT, kW * kH * 4);
    if (ra.rc != 0 || rb.rc != 0) {
        Report("depth_overlap_triangles", false, "rc=" + std::to_string(ra.rc) + "/" + std::to_string(rb.rc) + " " + ra.err + rb.err);
        return;
    }
    const CpuVert nv[3] = {near[0], near[1], near[2]};
    const CpuVert fv[3] = {far[0], far[1], far[2]};
    CheckRgba8("depth_overlap_triangles_color", kRT, true, 1, [&](int x, int y) {
        const CpuPix pn = CpuSample(nv, x, y);
        const CpuPix pf = CpuSample(fv, x, y);
        if (pn.covered) return PixExp{true, {1.0, 0.0, 0.0, 1.0}};
        if (pf.covered) return PixExp{true, {0.0, 0.0, 1.0, 1.0}};
        return PixExp{false, {0, 0, 0, 0}};
    });
    CheckDepth("depth_overlap_triangles_depth", [&](int x, int y) {
        if (CpuSample(nv, x, y).covered) return 0.25f;
        if (CpuSample(fv, x, y).covered) return 0.75f;
        return 1.0f;
    });
}

void TestNegatives() {
    GcnDrawState base = BaseState(0x11, 3, 0x80008828);
    SetRectUd(base, 0.0, 0.0, kW, kH);
    SetConstUd(base, 1.0f, 0.0f, 0.0f, 1.0f);

    GcnDrawState line = base;
    line.primitive_type = 0x02;  // LINELIST, not implemented
    ExpectError("neg_unsupported_prim_linelist", line, 1, kRT, kW * kH * 4, -2, "0x00000002");

    GcnDrawState fmt = base;
    fmt.cb_info[0] = (12u << 2) | 0x80000000u;  // FORMAT 12, UNORM: not implemented
    ExpectError("neg_unsupported_cb_format", fmt, 1, kRT, kW * kH * 4, -2, "FORMAT=12");

    GcnDrawState outside = base;
    outside.cb_base[0] = static_cast<uint32_t>(0x2000000ull >> 8);  // 32 MiB: outside window A
    ExpectError("neg_rt_outside_windows", outside, 1, 0x2000000ull, kW * kH * 4, -3, "outside the guest windows");

    GcnDrawState edge = base;
    const uint64_t edge_rt = kWinASize - 1024;  // straddles the end of window A
    edge.cb_base[0] = static_cast<uint32_t>(edge_rt >> 8);
    ExpectError("neg_rt_straddles_window_end", edge, 1, edge_rt, kW * kH * 4, -3, "outside the guest windows");

    GcnDrawState mode2 = base;
    mode2.cb_color_control = 0x00cc0020;  // MODE 2: not implemented
    ExpectError("neg_color_mode_2", mode2, 1, kRT, kW * kH * 4, -2, "MODE=2");

    GcnDrawState idx = base;
    idx.draw_initiator = 0;  // DMA index buffer far outside the windows
    idx.index_base = kWinASize + 0x1000;
    idx.index_count = 3;
    ExpectError("neg_index_outside_windows", idx, 1, kRT, kW * kH * 4, -6, "outside the windows");

    GcnDrawState dwrite = WithDepth(base, 0x4);  // Z write without Z test
    ExpectError("neg_depth_write_without_test", dwrite, 1, kRT, kW * kH * 4, -2, "depth write without depth test");

    GcnDrawState z24 = WithDepth(base, DcFunc(kLess, true));
    z24.db_z_info = 0xa0000002u;  // FORMAT 2 = Z24
    ExpectError("neg_depth_z24", z24, 1, kRT, kW * kH * 4, -2, "FORMAT=2");

    GcnDrawState mismatch = WithDepth(base, DcFunc(kLess, true));
    mismatch.db_z_read_base += 1;  // read and write bases differ
    ExpectError("neg_depth_read_write_base", mismatch, 1, kRT, kW * kH * 4, -2, "DB_Z_READ_BASE");

    GcnDrawState tile5 = WithDepth(base, DcFunc(kLess, true));
    tile5.db_z_info = kDbZInfo | (5u << 20);  // tile mode 5 (1D thin depth): not implemented
    ExpectError("neg_depth_tile_mode_5", tile5, 1, kRT, kW * kH * 4, -2, "tile mode 5");

    GcnDrawState dout = WithDepth(base, DcFunc(kAlways, true));
    dout.db_z_write_base = static_cast<uint32_t>(0x2000000ull >> 8);  // outside window A
    ExpectError("neg_depth_outside_windows", dout, 1, kRT, kW * kH * 4, -3, "outside the guest windows");

    GcnDrawState zrange = WithDepth(base, DcFunc(kAlways, true));
    SetRectZ(zrange, 1.5f);  // depth 1.25: clip is not implemented, the draw must fail closed
    ExpectError("neg_depth_value_out_of_range", zrange, 1, kRT, kW * kH * 4, -2, "RECTLIST corner outside the depth range");

    GcnDrawState cull = base;
    cull.su_sc_mode_cntl = 0x1;  // CULL_FRONT
    ExpectError("neg_culling", cull, 1, kRT, kW * kH * 4, -2, "culling");

    GcnDrawState vte = base;
    vte.vte_cntl = 0x43f | (1u << 8);  // VTX_XY_FMT=1: not implemented
    ExpectError("neg_vte_xy_fmt", vte, 1, kRT, kW * kH * 4, -2, "PA_CL_VTE_CNTL");
}

// Derivatives do not change results: the same constant gradient draw with the flag on.
void TestDerivativeFlagInvariant() {
    const double X0 = 12.5, Y0 = 9.75, X1 = 200.25, Y1 = 70.5;
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    GcnDrawState s = BaseState(0x11, 3, 0x80008828);
    SetRectUd(s, X0, Y0, X1, Y1);
    RunResult r = Run(s, kVsRectMsl, "gcn_vs_rect", 1, kPsColorMsl, "gcn_ps_color", 1, true, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report("derivs_helpers_no_write", false, "rc=" + std::to_string(r.rc) + " " + r.err);
        return;
    }
    CheckRgba8("derivs_helpers_no_write", kRT, true, 1, [&](int x, int y) {
        PixExp e{InRect(x, y, X0, Y0, X1, Y1), {0, 0, 0, 1}};
        e.c[0] = (x + 0.5 - X0) / (X1 - X0);
        e.c[1] = (y + 0.5 - Y0) / (Y1 - Y0);
        return e;
    });
}

// Rect and triangle geometry sanity: the executor's RECTLIST uses a top-left rule.
void TestRectExactEdges() {
    // Edges at exact pixel centers exercise the top-left rule: X0 = 10.5 and X1 = 20.5
    // include x = 10 (center 10.5) and exclude x = 20 (center 20.5).
    const double X0 = 10.5, Y0 = 5.5, X1 = 20.5, Y1 = 15.5;
    std::memset(g_a + kRT, 0x5a, kW * kH * 4);
    GcnDrawState s = BaseState(0x11, 3, 0x80008828);
    SetRectUd(s, X0, Y0, X1, Y1);
    SetConstUd(s, 1.0f, 1.0f, 1.0f, 1.0f);
    RunResult r = Run(s, kVsRectMsl, "gcn_vs_rect", 1, kPsConstMsl, "gcn_ps_const", 1, false, kRT, kW * kH * 4);
    if (r.rc != 0) {
        Report("rect_centers_on_edges_top_left", false, "rc=" + std::to_string(r.rc) + " " + r.err);
        return;
    }
    CheckWord("rect_centers_on_edges_top_left", kRT, 0xffffffffu, [&](int x, int y) {
        return InRect(x, y, X0, Y0, X1, Y1);
    });
}

}  // namespace

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        void *a = nullptr;
        void *b = nullptr;
        if (posix_memalign(&a, 16384, kWinASize) != 0 || posix_memalign(&b, 16384, kWinBSize) != 0) {
            std::fprintf(stderr, "allocation failed\n");
            return 2;
        }
        g_a = static_cast<uint8_t *>(a);
        g_b = static_cast<uint8_t *>(b);
        std::memset(g_a, 0, kWinASize);
        std::memset(g_b, 0, kWinBSize);
        g_win.a_host = g_a;
        g_win.a_base = 0;
        g_win.a_size = kWinASize;
        g_win.b_host = g_b;
        g_win.b_base = kWinBBase;
        g_win.b_size = kWinBSize;

        TestRectFullScreen();
        TestRectSubConst();
        TestRectGradient();
        TestRectExactEdges();
        TestDerivativeFlagInvariant();
        TestTriList();
        TestTriStripAndOrder();
        TestTriFan();
        TestDepthClipTriangle();
        TestFmt2101010("fmt_2_10_10_10_unorm_std", 0x80008024, false);
        TestFmt2101010("fmt_2_10_10_10_unorm_alt", 0x80008824, true);
        // COLOR_10_11_11 FLOAT, ROUND_MODE=Truncate (0x80040718).
        // A: R=0, G=1.0 (960), B=0.5 (448).
        TestFloat10_11_11("fmt_10_11_11_zero_one_half_trunc", 0x80040718, 0.0f, 1.0f, 0.5f,
                          (0u) | (960u << 11) | (448u << 22));
        // B: R=1e6 saturates to max finite (1983), G=NaN -> 0, B=-0.5 -> 0.
        TestFloat10_11_11("fmt_10_11_11_saturate_nan_negative", 0x80040718, 1e6f, NAN, -0.5f, 1983u);
        // C: R=1+1/128 truncates to 960; G=2^-16 is subnormal (m=16); B=1+3/128 (1.0234375) truncates to 480.
        TestFloat10_11_11("fmt_10_11_11_truncate_subnormal", 0x80040718, 1.0078125f, 1.52587890625e-5f, 1.0234375f,
                          (960u) | (16u << 11) | (480u << 22));
        // D: same inputs with ROUND_MODE=ByHalf (0x80000718): R 0.5 -> 961, B 0.75 -> 481.
        TestFloat10_11_11("fmt_10_11_11_byhalf_rounding", 0x80000718, 1.0078125f, 1.52587890625e-5f, 1.0234375f,
                          (961u) | (16u << 11) | (481u << 22));
        // E: values below the subnormal range and B max finite (10-bit max = 991).
        TestFloat10_11_11("fmt_10_11_11_underflow_and_b_max", 0x80040718, 1e-30f, 0.0f, 1e6f, 991u << 22);
        TestTranslatedVsFault();
        TestDepthRectOrder();
        TestDepthOverlappingTriangles();
        TestBlend();
        TestModeZeroNoOp();
        TestTargetMask();
        TestNegatives();
    }
    std::printf("SUMMARY pass=%d fail=%d\n", g_passes, g_failures);
    return g_failures == 0 ? 0 : 1;
}
