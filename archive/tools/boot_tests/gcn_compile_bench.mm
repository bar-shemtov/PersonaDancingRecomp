// SPDX-License-Identifier: GPL-2.0-or-later
//
// Cold compile benchmark for translated P3D draw pipelines (dev tool, not shipped).
//
// Arguments: <manifest> <jobs> <out_dir_or_dash>
//   manifest  lines written by gcn_gfx_test.py build_manifest (captured VS/PS, read at runtime)
//   jobs      one job per line:
//               raster <vs_line> <ps_line> <label>   translate both stages, compose the draw
//                                                     library with ps4_gcn_compose_draw_msl,
//                                                     compile it cold and create both pipelines
//               file <path> <label>                  compile an already composed draw library
//                                                     (for example an executor MSL dump)
//   out_dir   when not "-", each composed library is written there as <label>.metal
//
// Cold means: every library gets a unique salt comment, so no Metal disk cache entry can match.
// Output: one RESULT line per job (tab separated), see gcn_compile_bench.py for the columns.
// Translation errors and Metal compile failures are reported as the job status; nothing is
// substituted.

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <sys/mman.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <thread>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "ps4_gcn_draw.h"
#include "ps4_gcn_msl.h"

namespace {

using Clock = std::chrono::steady_clock;

// Per-job budget. A job that is still running when the budget expires is reported as over
// budget and the process exits with status 3; the harness restarts with the remaining jobs.
std::atomic<int64_t> g_job_start_ns{0};  // 0 when no job is running
std::atomic<int> g_cap_s{240};
std::string g_job_label, g_job_kind;     // written before g_job_start_ns is set

void StartWatchdog() {
    std::thread([] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            const int64_t t0 = g_job_start_ns.load();
            if (t0 == 0) continue;
            const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                Clock::now().time_since_epoch()).count();
            if (now - t0 > int64_t(g_cap_s.load()) * 1000000000ll) {
                std::printf("RESULT\t%s\t%s\t0\t0.0\t0.0\t0.0\t0.0\tover budget (%d s cap)\n", g_job_label.c_str(),
                            g_job_kind.c_str(), g_cap_s.load());
                std::fflush(stdout);
                std::_Exit(3);
            }
        }
    }).detach();
}

void BeginJob(const std::string& label, const std::string& kind) {
    g_job_label = label;
    g_job_kind = kind;
    g_job_start_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
        Clock::now().time_since_epoch()).count());
}

void EndJob() { g_job_start_ns.store(0); }

double MsSince(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

bool ReadFile(const std::string& path, std::string* out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    *out = ss.str();
    return true;
}

std::vector<std::string> Split(const std::string& line) {
    std::vector<std::string> t;
    std::istringstream ss(line);
    std::string w;
    while (ss >> w) t.push_back(w);
    return t;
}

// Guest windows: A at 0 (16 MiB) and B at 0x10_0000_0000 (2 GiB, sparse). Code is placed at its
// guest address, exactly as the manifest records it.
struct Guest {
    uint8_t* a = nullptr;
    uint8_t* b = nullptr;
    uint64_t a_size = 16ull << 20;
    uint64_t b_base = 0x1000000000ull;
    uint64_t b_size = 2ull << 30;

    bool Init() {
        a = static_cast<uint8_t*>(mmap(nullptr, a_size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0));
        b = static_cast<uint8_t*>(mmap(nullptr, b_size, PROT_READ | PROT_WRITE,
                                       MAP_ANON | MAP_PRIVATE | MAP_NORESERVE, -1, 0));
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

struct Line {
    std::string stage;   // "vs" or "ps"
    std::string name;    // "d<draw> <addr>"
    std::string code_path;
    uint64_t addr = 0;
    GcnGfxStageConfig cfg;
    std::string fetch_path;  // VS only; "-" when none
    uint64_t fetch_addr = 0;
};

bool ParseLine(const std::vector<std::string>& t, Line* L, std::string* why) {
    if (t.size() < 6) { *why = "short manifest line"; return false; }
    L->stage = t[0];
    L->name = t[1] + " " + t[2];
    L->addr = std::stoull(t[2], nullptr, 0);
    L->code_path = t[3];
    L->cfg.rsrc1 = static_cast<uint32_t>(std::stoul(t[4], nullptr, 0));
    L->cfg.rsrc2 = static_cast<uint32_t>(std::stoul(t[5], nullptr, 0));
    for (int i = 0; i < 16 && 6 + i < static_cast<int>(t.size()); ++i) {
        L->cfg.user_sgpr[i] = static_cast<uint32_t>(std::stoul(t[6 + i], nullptr, 0));
    }
    if (L->stage == "vs") {
        if (t.size() < 24) { *why = "VS manifest line lacks fetch fields"; return false; }
        L->fetch_path = t[22];
        L->fetch_addr = std::stoull(t[23], nullptr, 0);
    } else {
        if (t.size() < 58) { *why = "PS manifest line lacks SPI fields"; return false; }
        L->cfg.spi_ps_input_ena = static_cast<uint32_t>(std::stoul(t[22], nullptr, 0));
        L->cfg.spi_ps_input_addr = static_cast<uint32_t>(std::stoul(t[23], nullptr, 0));
        L->cfg.spi_ps_in_control = static_cast<uint32_t>(std::stoul(t[24], nullptr, 0));
        L->cfg.spi_shader_col_format = static_cast<uint32_t>(std::stoul(t[25], nullptr, 0));
        for (int i = 0; i < 32; ++i) {
            L->cfg.spi_ps_input_cntl[i] = static_cast<uint32_t>(std::stoul(t[26 + i], nullptr, 0));
        }
    }
    return true;
}

std::string EntryName(const std::string& msl, const char* prefix) {
    size_t p = msl.find(prefix);
    if (p == std::string::npos) return std::string();
    size_t e = p;
    while (e < msl.size() && (std::isalnum(static_cast<unsigned char>(msl[e])) || msl[e] == '_')) ++e;
    return msl.substr(p, e - p);
}

// Cold-compile one composed library and create its two draw pipelines. Returns the status text
// ("ok" or the failure) and fills the timings.
struct ColdResult {
    std::string status = "ok";
    double lib_ms = 0, vs_ms = 0, raster_ms = 0;
    size_t bytes = 0;
};

ColdResult ColdCompile(id<MTLDevice> dev, const std::string& composed, const std::string& label, const std::string& out_dir) {
    static uint64_t counter = 0;
    ColdResult r;
    char salt[160];
    std::snprintf(salt, sizeof salt, "\n// ps4-bench-salt %llu pid %d t %llu label %s\n",
                  static_cast<unsigned long long>(++counter), static_cast<int>(getpid()),
                  static_cast<unsigned long long>(Clock::now().time_since_epoch().count()), label.c_str());
    std::string src = composed + salt;
    r.bytes = src.size();
    if (out_dir != "-") {
        std::ofstream f(out_dir + "/" + label + ".metal", std::ios::binary);
        f << src;
    }
    @autoreleasepool {
        MTLCompileOptions* opts = [MTLCompileOptions new];
        opts.mathMode = MTLMathModeSafe;
        NSError* error = nil;
        auto t0 = Clock::now();
        id<MTLLibrary> lib = [dev newLibraryWithSource:[NSString stringWithUTF8String:src.c_str()]
                                               options:opts
                                                 error:&error];
        r.lib_ms = MsSince(t0);
        if (!lib) {
            r.status = std::string("metal library: ") + [[error localizedDescription] UTF8String];
            return r;
        }
        id<MTLFunction> fvs = [lib newFunctionWithName:@"gcn_draw_vs_main"];
        id<MTLFunction> frs = [lib newFunctionWithName:@"gcn_draw_raster_main"];
        if (!fvs || !frs) { r.status = "draw kernels missing from library"; return r; }
        t0 = Clock::now();
        id<MTLComputePipelineState> pvs = [dev newComputePipelineStateWithFunction:fvs error:&error];
        r.vs_ms = MsSince(t0);
        if (!pvs) { r.status = std::string("vs pipeline: ") + [[error localizedDescription] UTF8String]; return r; }
        t0 = Clock::now();
        id<MTLComputePipelineState> prs = [dev newComputePipelineStateWithFunction:frs error:&error];
        r.raster_ms = MsSince(t0);
        if (!prs) { r.status = std::string("raster pipeline: ") + [[error localizedDescription] UTF8String]; return r; }
    }
    return r;
}

void Report(const std::string& label, const std::string& kind, size_t msl_bytes, double translate_ms,
            const ColdResult& c) {
    EndJob();
    std::printf("RESULT\t%s\t%s\t%zu\t%.1f\t%.1f\t%.1f\t%.1f\t%s\n", label.c_str(), kind.c_str(), msl_bytes,
                translate_ms, c.lib_ms, c.vs_ms, c.raster_ms, c.status.c_str());
    std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 4 && argc != 5) {
        std::fprintf(stderr, "usage: gcn_compile_bench <manifest> <jobs> <out_dir|-> [cap_seconds]\n");
        return 2;
    }
    if (argc == 5) g_cap_s.store(std::atoi(argv[4]));
    StartWatchdog();
    std::string manifest_text, jobs_text;
    if (!ReadFile(argv[1], &manifest_text) || !ReadFile(argv[2], &jobs_text)) {
        std::fprintf(stderr, "cannot read manifest or jobs\n");
        return 2;
    }
    const std::string out_dir = argv[3];

    Guest guest;
    if (!guest.Init()) {
        std::fprintf(stderr, "guest windows mmap failed\n");
        return 2;
    }
    std::vector<Line> lines;
    {
        std::istringstream in(manifest_text);
        std::string text;
        while (std::getline(in, text)) {
            if (text.empty()) continue;
            Line L;
            std::string why;
            if (!ParseLine(Split(text), &L, &why)) {
                std::fprintf(stderr, "manifest: %s\n", why.c_str());
                return 2;
            }
            std::string code;
            if (!ReadFile(L.code_path, &code) || code.size() < 4) {
                std::fprintf(stderr, "manifest: code unreadable: %s\n", L.code_path.c_str());
                return 2;
            }
            if (!guest.Write(L.addr, code.data(), code.size())) {
                std::fprintf(stderr, "manifest: program %s does not fit the guest windows\n", L.name.c_str());
                return 2;
            }
            if (L.stage == "vs" && L.fetch_path != "-") {
                std::string fetch;
                if (!ReadFile(L.fetch_path, &fetch) || !guest.Write(L.fetch_addr, fetch.data(), fetch.size())) {
                    std::fprintf(stderr, "manifest: fetch shader unreadable or misplaced for %s\n", L.name.c_str());
                    return 2;
                }
            }
            lines.push_back(L);
        }
    }

    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    if (!dev) {
        std::fprintf(stderr, "no Metal device\n");
        return 2;
    }

    std::istringstream jobs(jobs_text);
    std::string jl;
    while (std::getline(jobs, jl)) {
        std::vector<std::string> t = Split(jl);
        if (t.empty() || t[0][0] == '#') continue;
        if (t[0] == "raster" && t.size() >= 4) {
            const size_t vi = std::stoul(t[1]), pi = std::stoul(t[2]);
            const std::string label = t[3];
            if (vi >= lines.size() || pi >= lines.size() || lines[vi].stage != "vs" || lines[pi].stage != "ps") {
                Report(label, "raster", 0, 0, ColdResult{"bad job line indices"});
                continue;
            }
            BeginJob(label, "raster");
            GcnGuestWindows w = guest.Windows();
            char err[512] = {0};
            char* vout = nullptr;
            GcnVsInfo vinfo;
            auto t0 = Clock::now();
            int rc = ps4_gcn_translate_vs(&w, lines[vi].addr, &lines[vi].cfg, &vout, &vinfo, err, sizeof err);
            const double vms = MsSince(t0);
            if (rc != 0) {
                Report(label, "raster", 0, vms, ColdResult{std::string("vs translate: ") + err});
                continue;
            }
            std::string vs_msl = vout;
            std::free(vout);
            char* pout = nullptr;
            GcnPsInfo pinfo;
            t0 = Clock::now();
            rc = ps4_gcn_translate_ps(&w, lines[pi].addr, &lines[pi].cfg, &pout, &pinfo, err, sizeof err);
            const double pms = MsSince(t0);
            if (rc != 0) {
                Report(label, "raster", 0, vms + pms, ColdResult{std::string("ps translate: ") + err});
                std::free(pout);
                continue;
            }
            std::string ps_msl = pout;
            std::free(pout);
            const std::string vfn = EntryName(vs_msl, "gcn_vs_");
            const std::string pfn = EntryName(ps_msl, "gcn_ps_");
            if (vfn.empty() || pfn.empty()) {
                Report(label, "raster", 0, vms + pms, ColdResult{"translated entry point missing"});
                continue;
            }
            const std::string composed =
                ps4_gcn_compose_draw_msl(vs_msl.c_str(), vfn.c_str(), ps_msl.c_str(), pfn.c_str());
            ColdResult c = ColdCompile(dev, composed, label, out_dir);
            EndJob();
            Report(label, "raster", composed.size(), vms + pms, c);
        } else if (t[0] == "file" && t.size() >= 3) {
            std::string src;
            if (!ReadFile(t[1], &src)) {
                Report(t[2], "file", 0, 0, ColdResult{"cannot read MSL dump"});
                continue;
            }
            BeginJob(t[2], "file");
            ColdResult fc = ColdCompile(dev, src, t[2], out_dir);
            EndJob();
            Report(t[2], "file", src.size(), 0, fc);
        } else {
            std::fprintf(stderr, "bad job: %s\n", jl.c_str());
            return 2;
        }
    }
    return 0;
}
