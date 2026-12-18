// SPDX-License-Identifier: GPL-2.0-or-later
// See sharp_oracle.h. Encodings follow the AMD "Sea Islands" (GFX7) ISA manual.
#include "sharp_oracle.h"

#include <cstdio>
#include "guest_memory.h"

namespace Ps4Gpu {

namespace {

constexpr std::uint32_t kNumSgpr = 104;
constexpr std::uint32_t kVccLo = 106, kM0 = 124, kExecLo = 126;

struct Sgprs {
    std::array<std::uint32_t, 128> v{};
    std::array<bool, 128> known{};
    bool scc = false, scc_known = false;

    void Set(std::uint32_t r, std::uint32_t val) {
        if (r < 128) {
            v[r] = val;
            known[r] = true;
        }
    }
    void Taint(std::uint32_t r, std::uint32_t n = 1) {
        for (std::uint32_t i = 0; i < n && r + i < 128; ++i) {
            known[r + i] = false;
        }
    }
    bool Known(std::uint32_t r, std::uint32_t n = 1) const {
        for (std::uint32_t i = 0; i < n; ++i) {
            if (r + i >= 128 || !known[r + i]) {
                return false;
            }
        }
        return true;
    }
};

// Scalar source operand: returns false when unknown.
bool Src(const Sgprs& s, std::uint32_t enc, std::uint32_t literal, std::uint32_t& out) {
    if (enc < kNumSgpr || enc == kVccLo || enc == kVccLo + 1 || enc == kM0 || enc == kExecLo ||
        enc == kExecLo + 1) {
        if (!s.Known(enc)) {
            return false;
        }
        out = s.v[enc];
        return true;
    }
    if (enc >= 128 && enc <= 192) {
        out = enc - 128;
        return true;
    }
    if (enc >= 193 && enc <= 208) {
        out = static_cast<std::uint32_t>(-static_cast<std::int32_t>(enc - 192));
        return true;
    }
    if (enc == 255) {
        out = literal;
        return true;
    }
    return false; // float constants etc. are not used for addresses here
}

} // namespace

OracleResult EvaluateScalarPrologue(const std::uint32_t* code, std::size_t n,
                                    const std::array<std::uint32_t, 16>& user_data,
                                    std::uint32_t num_user_sgprs) {
    OracleResult res;
    Sgprs s;
    for (std::uint32_t i = 0; i < num_user_sgprs && i < 16; ++i) {
        s.Set(i, user_data[i]);
    }
    std::size_t pc = 0;
    const auto stop = [&](const char* why) {
        res.stopped_at_dw = static_cast<std::uint32_t>(pc);
        res.stop_reason = why;
    };
    const auto record = [&](OracleSharp::Kind kind, std::uint32_t sgpr, std::uint32_t count) {
        if (!s.Known(sgpr, count)) {
            char buf[96];
            std::snprintf(buf, sizeof buf, "kind=%d pc=%zu s%u..s%u unknown", int(kind), pc, sgpr,
                          sgpr + count - 1);
            res.unknown.emplace_back(buf);
            return;
        }
        OracleSharp sh{kind, static_cast<std::uint32_t>(pc), sgpr, {}};
        for (std::uint32_t i = 0; i < count; ++i) {
            sh.dwords.push_back(s.v[sgpr + i]);
        }
        res.sharps.push_back(std::move(sh));
    };
    while (pc < n) {
        const std::uint32_t w = code[pc];
        const std::uint32_t lit = pc + 1 < n ? code[pc + 1] : 0;
        if ((w >> 23) == 0x17D) { // SOP1
            const std::uint32_t op = (w >> 8) & 0xff, sdst = (w >> 16) & 0x7f, ssrc = w & 0xff;
            const std::uint32_t len = ssrc == 255 ? 2 : 1;
            std::uint32_t a;
            if (op == 3) { // S_MOV_B32
                if (Src(s, ssrc, lit, a)) {
                    s.Set(sdst, a);
                } else {
                    s.Taint(sdst);
                }
            } else if (op == 4) { // S_MOV_B64
                std::uint32_t b;
                if (ssrc < kNumSgpr && Src(s, ssrc, lit, a) && Src(s, ssrc + 1, lit, b)) {
                    s.Set(sdst, a);
                    s.Set(sdst + 1, b);
                } else if (ssrc >= 128 && Src(s, ssrc, lit, a)) {
                    s.Set(sdst, a);
                    s.Set(sdst + 1, (ssrc >= 193 && ssrc <= 208) ? 0xffffffffu : 0);
                } else {
                    s.Taint(sdst, 2);
                }
            } else if (op == 32 || op == 33) { // S_SETPC / S_SWAPPC: control transfer
                stop("setpc/swappc");
                return res;
            } else if (op == 31) { // S_GETPC_B64: PC of the next instruction
                s.Taint(sdst, 2);
            } else {
                s.Taint(sdst, 2); // conservatively, 64-bit forms write two
            }
            pc += len;
            continue;
        }
        if ((w >> 23) == 0x17E) { // SOPC
            pc += ((w & 0xff) == 255 || ((w >> 8) & 0xff) == 255) ? 2 : 1;
            s.scc_known = false;
            continue;
        }
        if ((w >> 23) == 0x17F) { // SOPP
            const std::uint32_t op = (w >> 16) & 0x7f;
            if (op == 1) { // S_ENDPGM
                stop("endpgm");
                return res;
            }
            if (op == 2 || (op >= 4 && op <= 9) || op == 10) { // branches / barrier
                stop("branch");
                return res;
            }
            pc += 1; // s_waitcnt, s_nop, s_setprio, ...
            continue;
        }
        if ((w >> 28) == 0xB) { // SOPK
            const std::uint32_t op = (w >> 23) & 0x1f, sdst = (w >> 16) & 0x7f;
            if (op == 0) { // S_MOVK_I32
                s.Set(sdst, static_cast<std::uint32_t>(static_cast<std::int32_t>(
                                static_cast<std::int16_t>(w & 0xffff))));
            } else if (op >= 3 && op <= 14) {
                s.scc_known = false; // compares
            } else {
                s.Taint(sdst);
            }
            pc += 1;
            continue;
        }
        if ((w >> 30) == 0x2) { // SOP2
            const std::uint32_t op = (w >> 23) & 0x7f, sdst = (w >> 16) & 0x7f;
            const std::uint32_t s0 = w & 0xff, s1 = (w >> 8) & 0xff;
            const std::uint32_t len = (s0 == 255 || s1 == 255) ? 2 : 1;
            std::uint32_t a, b;
            const bool ka = Src(s, s0, lit, a), kb = Src(s, s1, lit, b);
            bool ok = ka && kb;
            std::uint32_t r = 0;
            switch (op) {
            case 0: // S_ADD_U32
                if (ok) {
                    r = a + b;
                    s.scc = r < a;
                    s.scc_known = true;
                } else {
                    s.scc_known = false;
                }
                break;
            case 4: // S_ADDC_U32
                ok = ok && s.scc_known;
                if (ok) {
                    const std::uint64_t t = std::uint64_t(a) + b + (s.scc ? 1 : 0);
                    r = std::uint32_t(t);
                    s.scc = (t >> 32) != 0;
                } else {
                    s.scc_known = false;
                }
                break;
            case 1: // S_SUB_U32
                if (ok) {
                    r = a - b;
                    s.scc = b > a;
                    s.scc_known = true;
                } else {
                    s.scc_known = false;
                }
                break;
            case 14: r = a & b; s.scc_known = false; break;   // S_AND_B32
            case 16: r = a | b; s.scc_known = false; break;   // S_OR_B32
            case 18: r = a ^ b; s.scc_known = false; break;   // S_XOR_B32
            case 30: r = a << (b & 31); s.scc_known = false; break; // S_LSHL_B32
            case 32: r = a >> (b & 31); s.scc_known = false; break; // S_LSHR_B32
            case 38: r = a * b; break;                          // S_MUL_I32
            case 39:                                            // S_BFE_U32
                r = ((b >> 16) & 0x7f) == 0
                        ? 0
                        : (a >> (b & 31)) & ((((b >> 16) & 0x7f) >= 32)
                                                 ? 0xffffffffu
                                                 : ((1u << ((b >> 16) & 0x7f)) - 1u));
                s.scc_known = false;
                break;
            default:
                ok = false;
                s.scc_known = false;
                break;
            }
            const bool wide = op == 15 || op == 17 || op == 19 || op == 21 || op == 23 ||
                              op == 25 || op == 27 || op == 29 || op == 31 || op == 33 ||
                              op == 35 || op == 37 || op == 11 || op == 41 || op == 42;
            if (ok && !wide) {
                s.Set(sdst, r);
            } else {
                s.Taint(sdst, wide ? 2 : 1);
            }
            pc += len;
            continue;
        }
        if ((w >> 27) == 0x18) { // SMRD
            const std::uint32_t op = (w >> 22) & 0x1f, sdst = (w >> 15) & 0x7f;
            const std::uint32_t sbase = ((w >> 9) & 0x3f) * 2, imm = (w >> 8) & 1, off = w & 0xff;
            std::uint32_t len = 1, byte_off = 0;
            bool off_known = true;
            if (imm) {
                byte_off = off * 4;
            } else if (off == 255) {
                byte_off = lit; // CI literal byte offset
                len = 2;
            } else {
                off_known = s.Known(off);
                byte_off = off_known ? s.v[off] : 0;
            }
            static const std::uint32_t counts[] = {1, 2, 4, 8, 16};
            const std::uint32_t idx = op & 7;
            if (idx > 4 || (op != idx && op != idx + 8)) {
                s.Taint(sdst, 1); // s_memtime etc.
                pc += len;
                continue;
            }
            const std::uint32_t count = counts[idx];
            const bool buffer = op >= 8;
            if (buffer) {
                record(OracleSharp::Buffer, sbase, 4);
            }
            std::uint64_t base = 0;
            bool base_known = off_known;
            if (buffer) {
                base_known = base_known && s.Known(sbase, 2);
                if (base_known) {
                    base = (std::uint64_t(s.v[sbase + 1] & 0xffff) << 32) | s.v[sbase];
                }
            } else {
                base_known = base_known && s.Known(sbase, 2);
                if (base_known) {
                    base = ((std::uint64_t(s.v[sbase + 1]) << 32) | s.v[sbase]) & 0xFFFFFFFFFFFFull;
                }
            }
            std::vector<std::uint32_t> data(count);
            if (base_known && TryGuestRead((base + byte_off) & ~3ull, data.data(), count * 4)) {
                for (std::uint32_t i = 0; i < count; ++i) {
                    s.Set(sdst + i, data[i]);
                }
            } else {
                s.Taint(sdst, count);
            }
            pc += len;
            continue;
        }
        // Vector encodings: only track SGPR writes (taint) and sharps used.
        if ((w >> 31) == 0) { // VOP2
            pc += (w & 0x1ff) == 255 ? 2 : 1;
            const std::uint32_t op = (w >> 25) & 0x3f;
            if (op == 37 || op == 38 || op == 39 || op == 40 || op == 41 || op == 42) {
                s.Taint(kVccLo, 2); // v_add/sub/addc/subb write VCC
            }
            continue;
        }
        if ((w >> 25) == 0x3F) { // VOP1
            const std::uint32_t op = (w >> 9) & 0xff;
            if (op == 2) { // V_READFIRSTLANE_B32 writes an SGPR
                s.Taint((w >> 17) & 0xff);
            }
            pc += (w & 0x1ff) == 255 ? 2 : 1;
            continue;
        }
        if ((w >> 25) == 0x3E) { // VOPC
            s.Taint(kVccLo, 2);
            pc += (w & 0x1ff) == 255 ? 2 : 1;
            continue;
        }
        if ((w >> 26) == 0x34) { // VOP3
            const std::uint32_t op = (w >> 17) & 0x1ff;
            if (op < 256) {
                s.Taint(w & 0xff, 2); // compare results to an SGPR pair
            } else if ((op >= 293 && op <= 298) || op == 365 || op == 366) {
                s.Taint((w >> 8) & 0x7f, 2); // VOP3b carry-out / div_scale sdst
            }
            pc += 2;
            continue;
        }
        if ((w >> 26) == 0x32) { // VINTRP
            pc += 1;
            continue;
        }
        if ((w >> 26) == 0x36 || (w >> 26) == 0x3E) { // DS, EXP
            pc += 2;
            continue;
        }
        if ((w >> 26) == 0x38 || (w >> 26) == 0x3A) { // MUBUF / MTBUF
            const std::uint32_t w1 = lit;
            record(OracleSharp::Buffer, ((w1 >> 16) & 0x1f) * 4, 4);
            pc += 2;
            continue;
        }
        if ((w >> 26) == 0x3C) { // MIMG
            const std::uint32_t w1 = lit;
            const std::uint32_t op = (w >> 18) & 0x7f;
            const std::uint32_t r128 = (w >> 15) & 1;
            record(OracleSharp::Image, ((w1 >> 16) & 0x1f) * 4, r128 ? 4 : 8);
            // sampling ops (IMAGE_SAMPLE*, IMAGE_GATHER4*) use an S#
            if (op >= 0x20 && op <= 0x6f) {
                record(OracleSharp::Sampler, ((w1 >> 21) & 0x1f) * 4, 4);
            }
            pc += 2;
            continue;
        }
        stop("unknown encoding");
        return res;
    }
    stop("end of code");
    return res;
}

} // namespace Ps4Gpu
