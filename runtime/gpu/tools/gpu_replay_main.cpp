// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu step-3 harness: replays ONE captured P3D submission (ps4-gpu-replay-v1 capture written
// by the runtime's development capture, local/p3d/replay/<name>; format read here, the capture
// tools are not modified) through shadPS4's Liverpool + Vulkan rasterizer on arm64, then reads
// the flipped VideoOut buffer back and writes a PNG.
//
//   gpu_replay <replay-dir> <first-event> <last-event> <out-prefix>
//       writes <out-prefix>-e<N>.png per event. Deltas after the first event are written
//       through the tracked (primary) guest view while the GPU state persists, so CPU writes
//       to pages the tracker protected go through the fault path (ps4gpu_handle_fault).
//
// Guest memory: a 512 GiB window (as the runtime) with a mach_vm_remap backing view; every
// captured page of deltas 0..event is placed at its guest address. Register state: regs-<e>.bin.
// Commands: submit-<e>.bin (its command words are also written at their guest addresses).
// The flip of the event (events.tsv "flip" after "done <e>") names the scanout buffer.
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <signal.h>
#include <sys/mman.h>

#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "ps4gpu.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace fs = std::filesystem;

namespace {

constexpr uint64_t kWindow = 0x8000000000ULL;
constexpr uint64_t kPage = 16384;
uint8_t* g_guest = nullptr;

bool ReadFile(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

[[noreturn]] void Die(const char* fmt, const char* arg = "") {
    std::fprintf(stderr, "gpu_replay: ");
    std::fprintf(stderr, fmt, arg);
    std::fprintf(stderr, "\n");
    std::exit(2);
}

volatile uint64_t g_handled_faults = 0;

void FaultHandler(int sig, siginfo_t* info, void* uctx) {
    if (ps4gpu_handle_fault(uctx, info->si_addr)) {
        g_handled_faults = g_handled_faults + 1;
        return;
    }
    std::fprintf(stderr, "gpu_replay: unhandled signal %d at %p\n", sig, info->si_addr);
    signal(sig, SIG_DFL);
    raise(sig);
}

std::map<std::string, std::string> Fields(const std::string& line) {
    std::map<std::string, std::string> m;
    std::istringstream is(line);
    std::string tok;
    while (std::getline(is, tok, '\t')) {
        const auto eq = tok.find('=');
        if (eq != std::string::npos) {
            m[tok.substr(0, eq)] = tok.substr(eq + 1);
        }
    }
    return m;
}

uint64_t Num(const std::string& s) {
    return std::stoull(s, nullptr, 0);
}

// Writes one delta's pages through the primary guest view (tracked pages fault and are
// invalidated by the GPU library once it is initialized). Returns the page count.
uint64_t ApplyDelta(const fs::path& dir, uint32_t e) {
    char name[64];
    std::snprintf(name, sizeof name, "delta-%06u.bin", e);
    std::vector<uint8_t> d;
    if (!ReadFile(dir / name, d) || d.size() < 24 || std::memcmp(d.data(), "P4RPAGE1", 8)) {
        Die("bad or missing %s", name);
    }
    uint64_t page, n;
    std::memcpy(&page, d.data() + 8, 8);
    std::memcpy(&n, d.data() + 16, 8);
    if (page != kPage) {
        Die("unexpected page size in %s", name);
    }
    size_t off = 24;
    for (uint64_t k = 0; k < n; ++k) {
        if (off + 12 > d.size()) {
            Die("%s truncated", name);
        }
        uint64_t addr;
        uint32_t kind;
        std::memcpy(&addr, d.data() + off, 8);
        std::memcpy(&kind, d.data() + off + 8, 4);
        off += 12;
        if (addr % kPage || addr > kWindow - kPage) {
            Die("page outside window in %s", name);
        }
        if (kind == 1) {
            if (off + kPage > d.size()) {
                Die("%s truncated", name);
            }
            std::memcpy(g_guest + addr, d.data() + off, kPage);
            off += kPage;
        } else {
            std::memset(g_guest + addr, 0, kPage);
        }
    }
    return n;
}

// Finds the first guest page the GPU library's CPU-write tracker made read-only, writes one
// byte to it through the tracked view (must fault, be handled and unprotect the 16 KiB page),
// then restores the byte. Returns false when the fault path misbehaves.
bool ProbeTracking() {
    mach_vm_address_t addr = reinterpret_cast<mach_vm_address_t>(g_guest);
    const mach_vm_address_t end = addr + kWindow;
    while (addr < end) {
        mach_vm_size_t size = 0;
        vm_region_basic_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t obj;
        mach_vm_address_t a = addr;
        if (mach_vm_region(mach_task_self(), &a, &size, VM_REGION_BASIC_INFO_64,
                           reinterpret_cast<vm_region_info_t>(&info), &count, &obj) != KERN_SUCCESS ||
            a >= end) {
            break;
        }
        if ((info.protection & VM_PROT_READ) && !(info.protection & VM_PROT_WRITE)) {
            uint8_t* p = reinterpret_cast<uint8_t*>(a);
            const uint64_t guest = a - reinterpret_cast<mach_vm_address_t>(g_guest);
            const uint64_t before = g_handled_faults;
            const uint8_t old = *p;
            *p = uint8_t(old ^ 0x5a); // tracked write: faults, handler invalidates and unprotects
            const bool faulted = g_handled_faults == before + 1;
            *p = old;
            std::printf("tracking probe: guest page 0x%" PRIx64 " (region 0x%llx bytes read-only): "
                        "write %s; handled faults %" PRIu64 " -> %" PRIu64 "\n",
                        guest, (unsigned long long)size, faulted ? "faulted once and was handled" : "DID NOT FAULT AS EXPECTED",
                        before, uint64_t(g_handled_faults));
            return faulted;
        }
        addr = a + size;
    }
    std::printf("tracking probe: no read-only (tracked) guest page found\n");
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 5) {
        std::fprintf(stderr, "usage: gpu_replay <replay-dir> <first-event> <last-event> <out-prefix>\n");
        return 2;
    }
    const fs::path dir = argv[1];
    const uint32_t first_event = uint32_t(std::stoul(argv[2]));
    const uint32_t last_event = uint32_t(std::stoul(argv[3]));
    const std::string out_prefix = argv[4];
    if (last_event < first_event) {
        Die("last event before first event");
    }
    const auto t0 = std::chrono::steady_clock::now();
    const auto ms = [&] {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };

    // events.tsv: windows and the flip that follows this event.
    std::ifstream ev(dir / "events.tsv");
    if (!ev) {
        Die("missing %s/events.tsv", dir.c_str());
    }
    std::vector<std::pair<uint64_t, uint64_t>> windows;
    std::map<uint32_t, std::map<std::string, std::string>> flips;
    int64_t done_event = -1;
    for (std::string line; std::getline(ev, line);) {
        const std::string kind = line.substr(0, line.find('\t'));
        if (kind == "format" && line.find("ps4-gpu-replay-v1") == std::string::npos) {
            Die("unsupported capture format");
        }
        if (kind == "window") {
            auto f = Fields(line);
            windows.emplace_back(Num(f["guest"]), Num(f["bytes"]));
        } else if (kind == "done") {
            std::istringstream is(line);
            std::string k, e;
            is >> k >> e;
            done_event = int64_t(std::stoul(e));
        } else if (kind == "flip" && done_event >= 0) {
            flips.emplace(uint32_t(done_event), Fields(line));
            done_event = -1;
        } else if (kind == "submit" || kind == "ring") {
            done_event = -1;
        }
    }

    // Guest window + backing view.
    void* p = mmap(nullptr, kWindow, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE,
                   -1, 0);
    if (p == MAP_FAILED) {
        Die("mmap guest window failed");
    }
    g_guest = static_cast<uint8_t*>(p);
    mach_vm_address_t alias = 0;
    vm_prot_t cur, max;
    if (mach_vm_remap(mach_task_self(), &alias, kWindow, 0, VM_FLAGS_ANYWHERE, mach_task_self(),
                      reinterpret_cast<mach_vm_address_t>(g_guest), FALSE, &cur, &max,
                      VM_INHERIT_NONE) != KERN_SUCCESS) {
        Die("mach_vm_remap backing view failed");
    }

    uint64_t pages = 0;
    for (uint32_t e = 0; e <= first_event; ++e) {
        pages += ApplyDelta(dir, e);
    }
    std::printf("[%.0f ms] loaded %" PRIu64 " pages (deltas 0..%u)\n", ms(), pages, first_event);

    struct sigaction sa{};
    sa.sa_sigaction = FaultHandler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr);

    Ps4GpuConfig cfg{};
    cfg.guest_base = g_guest;
    cfg.backing_base = reinterpret_cast<uint8_t*>(alias);
    cfg.guest_size = kWindow;
    cfg.validation = std::getenv("PS4GPU_VK_VALIDATION") != nullptr;
    static uint32_t irq_counts[0x41] = {};
    cfg.on_irq = [](uint32_t id, void*) {
        if (id <= 0x40) {
            ++irq_counts[id];
        }
    };
    if (ps4gpu_init(&cfg) != 0) {
        Die("ps4gpu_init failed");
    }
    for (auto [b, s] : windows) {
        ps4gpu_memory_mapped(b, s);
    }
    std::printf("[%.0f ms] ps4gpu initialized; %zu GPU window(s) mapped\n", ms(), windows.size());

    // Register state at the start of the event. Keys: (pm4 opcode << 16) | register offset.
    char name[64];
    std::snprintf(name, sizeof name, "regs-%06u.bin", first_event);
    std::vector<uint8_t> r;
    if (!ReadFile(dir / name, r) || r.size() < 16 || std::memcmp(r.data(), "P4RREGS1", 8)) {
        Die("bad or missing %s", name);
    }
    uint64_t nregs;
    std::memcpy(&nregs, r.data() + 8, 8);
    uint32_t seeded = 0;
    for (uint64_t k = 0; k < nregs && 16 + k * 8 + 8 <= r.size(); ++k) {
        uint32_t key, value;
        std::memcpy(&key, r.data() + 16 + k * 8, 4);
        std::memcpy(&value, r.data() + 16 + k * 8 + 4, 4);
        uint32_t base;
        switch (key >> 16) {
        case 0x68: base = 0x2000; break;
        case 0x69: base = 0xA000; break;
        case 0x76: base = 0x2C00; break;
        case 0x79: base = 0xC000; break;
        default: continue; // draw-packet state (index type/base, instances): set by the DCB
        }
        ps4gpu_set_register(base + (key & 0xffff), value);
        ++seeded;
    }

    for (uint32_t event = first_event; event <= last_event; ++event) {
        const double t_event = ms();
        if (event != first_event) {
            const uint64_t n = ApplyDelta(dir, event);
            std::printf("[%.0f ms] event %u: applied %" PRIu64 " delta pages through the tracked view "
                        "(%" PRIu64 " tracked-page faults handled so far)\n",
                        ms(), event, n, uint64_t(g_handled_faults));
        }
        // Submission.
        std::snprintf(name, sizeof name, "submit-%06u.bin", event);
        std::vector<uint8_t> s;
        if (!ReadFile(dir / name, s) || s.size() < 16 || std::memcmp(s.data(), "P4RSUBM1", 8)) {
            Die("bad or missing %s", name);
        }
        uint32_t count, has_ccb;
        std::memcpy(&count, s.data() + 8, 4);
        std::memcpy(&has_ccb, s.data() + 12, 4);
        std::vector<uint64_t> dcb_a(count), ccb_a(count);
        std::vector<uint32_t> dcb_b(count), ccb_b(count);
        size_t off = 16;
        for (uint32_t k = 0; k < count; ++k) {
            std::memcpy(&dcb_a[k], s.data() + off, 8);
            std::memcpy(&dcb_b[k], s.data() + off + 8, 4);
            std::memcpy(&ccb_a[k], s.data() + off + 12, 8);
            std::memcpy(&ccb_b[k], s.data() + off + 20, 4);
            off += 24;
        }
        for (uint32_t k = 0; k < count; ++k) {
            if (off + dcb_b[k] + ccb_b[k] > s.size() || dcb_a[k] + dcb_b[k] > kWindow ||
                (ccb_b[k] && ccb_a[k] + ccb_b[k] > kWindow)) {
                Die("submit record out of range");
            }
            const bool same = std::memcmp(g_guest + dcb_a[k], s.data() + off, dcb_b[k]) == 0;
            std::memcpy(g_guest + dcb_a[k], s.data() + off, dcb_b[k]);
            off += dcb_b[k];
            if (ccb_b[k]) {
                std::memcpy(g_guest + ccb_a[k], s.data() + off, ccb_b[k]);
                off += ccb_b[k];
            }
            std::printf("  dcb[%u] 0x%" PRIx64 " %u bytes (memory %s capture)\n", k, dcb_a[k], dcb_b[k],
                        same ? "matched" : "differed from");
        }
        std::printf("[%.0f ms] seeded %u registers; submitting %u buffer(s)\n", ms(), seeded, count);
        if (ps4gpu_submit(count, dcb_a.data(), dcb_b.data(), has_ccb ? ccb_a.data() : nullptr,
                          has_ccb ? ccb_b.data() : nullptr) != 0) {
            Die("ps4gpu_submit failed");
        }
        ps4gpu_wait_idle();
        std::printf("[%.0f ms] GPU idle; irqs: eop=%u flip=%u\n", ms(), irq_counts[0x40], irq_counts[0x08]);

        if (!flips.count(event)) {
            std::printf("event %u has no flip; no scanout\n", event);
            continue;
        }
        auto& flip = flips[event];
        const uint64_t addr = Num(flip["addr"]);
        const uint32_t w = uint32_t(Num(flip["width"])), h = uint32_t(Num(flip["height"]));
        const uint32_t pitch = uint32_t(Num(flip["pitch"]));
        const uint32_t fmt = uint32_t(Num(flip["format"]));
        const int32_t tmode = int32_t(Num(flip["tmode"]));
        std::vector<uint8_t> rgba(size_t(w) * h * 4);
        if (ps4gpu_read_scanout(addr, w, h, pitch, fmt, tmode, rgba.data()) != 0) {
            Die("scanout readback failed");
        }
        const std::string out_png = out_prefix + "-e" + std::to_string(event) + ".png";
        if (!stbi_write_png(out_png.c_str(), int(w), int(h), 4, rgba.data(), int(w * 4))) {
            Die("PNG write failed");
        }
        uint64_t nonblack = 0;
        for (size_t i = 0; i < size_t(w) * h; ++i) {
            nonblack += (rgba[i * 4] | rgba[i * 4 + 1] | rgba[i * 4 + 2]) != 0;
        }
        std::printf("[%.0f ms] scanout 0x%" PRIx64 " %ux%u fmt=0x%x tmode=%d -> %s (%.1f%% non-black)\n",
                    ms(), addr, w, h, fmt, tmode, out_png.c_str(), 100.0 * nonblack / (double(w) * h));
        std::printf("event %u: %.0f ms from delta to PNG\n", event, ms() - t_event);
        if (event == first_event && !ProbeTracking()) {
            Die("CPU-write tracking probe failed");
        }
    }
    ps4gpu_shutdown();
    return 0;
}
