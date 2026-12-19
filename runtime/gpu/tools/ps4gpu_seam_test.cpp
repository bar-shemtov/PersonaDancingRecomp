// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu integration-seam tests (synthetic PM4 packets built here from the AMD/shadPS4 packet
// layouts; no game data). Exercises, through ps4gpu.h on KosmicKrisp (headless):
//   - fail-closed address translation: command buffers and packet addresses outside the guest
//     window abort with the guest address; an unknown PM4 opcode aborts naming the packet;
//   - event ordering: an EOP / compute RELEASE_MEM label is visible through the guest view when
//     on_irq runs (the host posts equeue events from on_irq);
//   - compute queues: DingDong submits ring ranges, including a packet split at the ring end,
//     and advances the guest read pointer;
//   - the fault hook: a host fault inside the window is dispatched with the GUEST address;
//     faults outside the window are not claimed;
//   - VideoOut: CPU flip and submit-and-flip (prepareFlip patching, labels, EOP interrupt
//     variant) present the registered buffer; the presented pixels equal the buffer's pixels.
// Run under tools/with_game_lock.py (GPU work). Exit status 0 only when every check passed.
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/signals.h"
#include "ps4gpu.h"
#if defined(__linux__)
extern "C" {
#include "../../linux/guest_memory.h"
}
#endif

namespace {

constexpr uint64_t kWindow = 8ull << 30;
constexpr uint64_t kDcb = 0x100000, kLabels = 0x200000, kRing = 0x300000, kReadPtr = 0x310000;
constexpr uint64_t kVoLabels = 0x200800, kBuf0 = 0x400000, kBuf1 = 0x404000;
constexpr uint64_t kFaultPage = 0x4000000; // not GPU-mapped: the page manager does not claim it
constexpr uint32_t kRingDw = 256;
constexpr uint32_t kNopPrepareFlip = 0x68750777u, kNopPrepareFlipIntLabel = 0x68750781u;

uint8_t* g_guest = nullptr;
#if defined(__linux__)
LinuxGuestMemory g_window{};
#endif
int g_failures = 0;

void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        ++g_failures;
    }
}

uint32_t Type3(uint32_t opcode, uint32_t body_dwords) {
    return (3u << 30) | ((body_dwords - 1) << 16) | (opcode << 8);
}

uint32_t* G32(uint64_t guest) {
    return reinterpret_cast<uint32_t*>(g_guest + guest);
}

// EVENT_WRITE_EOP: 32-bit data to `label`, interrupt after the write (int_sel 2).
size_t PutEop(uint32_t* p, uint64_t label, uint32_t value) {
    p[0] = Type3(0x47, 5);
    p[1] = 0x504; // event type 4 (CACHE_FLUSH_AND_INV_TS), index 5
    p[2] = uint32_t(label);
    p[3] = uint32_t(label >> 32) | (2u << 24) | (1u << 29);
    p[4] = value;
    p[5] = 0;
    return 6;
}

// RELEASE_MEM (compute): 32-bit data to `label`, interrupt after the write.
size_t PutReleaseMem(uint32_t* p, uint64_t label, uint32_t value) {
    p[0] = Type3(0x49, 6) | (1u << 1); // compute shader type
    p[1] = 0x504;
    p[2] = (2u << 24) | (1u << 29);
    p[3] = uint32_t(label);
    p[4] = uint32_t(label >> 32);
    p[5] = value;
    p[6] = 0;
    return 7;
}

// 64-dword prepareFlip NOP as the Gnm library emits at the end of a frame's DCB.
size_t PutPrepareFlip(uint32_t* p, uint32_t payload, uint64_t label = 0, uint32_t value = 0) {
    std::memset(p, 0, 64 * 4);
    p[0] = 0xc03e1000u;
    p[1] = payload;
    p[2] = uint32_t(label);
    p[3] = uint32_t(label >> 32);
    p[4] = value;
    p[5] = 4; // EOP event type
    p[6] = 5; // event index
    return 64;
}

struct Events {
    std::mutex m;
    std::vector<std::pair<uint32_t, uint32_t>> irqs; // (id, label value seen in on_irq)
    std::vector<Ps4GpuFlipDone> flips;
    std::vector<uint8_t> frame;
    uint32_t frame_w = 0, frame_h = 0;
    uint64_t irq_label = kLabels;
} g_events;

void OnIrq(uint32_t id, void*) {
    std::scoped_lock lk{g_events.m};
    uint32_t seen;
    std::memcpy(&seen, g_guest + g_events.irq_label, 4); // guest (CPU) view, as the game reads it
    g_events.irqs.emplace_back(id, seen);
}

void OnFlip(const Ps4GpuFlipDone* done, void*) {
    std::scoped_lock lk{g_events.m};
    g_events.flips.push_back(*done);
}

void OnFrame(const uint8_t* bgra, uint32_t w, uint32_t h, uint64_t, void*) {
    std::scoped_lock lk{g_events.m};
    g_events.frame.assign(bgra, bgra + size_t(w) * h * 4);
    g_events.frame_w = w;
    g_events.frame_h = h;
}

template <typename Pred>
bool WaitFor(Pred pred, int ms = 5000) {
    for (int i = 0; i < ms; ++i) {
        {
            std::scoped_lock lk{g_events.m};
            if (pred()) {
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

void FaultSignal(int sig, siginfo_t* info, void* uctx) {
    if (ps4gpu_handle_fault(uctx, info->si_addr)) {
        return;
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

std::atomic<uint64_t> g_fault_guest{0};
bool TestFaultHandler(void*, void* guest_fault_address) {
    const uint64_t guest = reinterpret_cast<uintptr_t>(guest_fault_address);
    if (guest < kFaultPage || guest >= kFaultPage + 0x4000) {
        return false;
    }
    g_fault_guest = guest;
    mprotect(g_guest + kFaultPage, 0x4000, PROT_READ | PROT_WRITE);
    return true;
}

void SetupWindow() {
#if defined(__linux__)
    if (linux_guest_create(&g_window, kWindow)) {
        std::perror("linux_guest_create");
        std::exit(2);
    }
    g_guest = g_window.cpu;
#else
    void* p = mmap(nullptr, kWindow, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE,
                   -1, 0);
    if (p == MAP_FAILED) {
        std::perror("mmap");
        std::exit(2);
    }
    g_guest = static_cast<uint8_t*>(p);
#endif
}

int InitGpu() {
#if defined(__linux__)
    uint8_t* backing = g_window.backing;
#else
    uint8_t* backing = nullptr;
    if (ps4gpu_create_backing_view(g_guest, kWindow, &backing) != 0) {
        return -1;
    }
#endif
    Ps4GpuConfig cfg{};
    cfg.guest_base = g_guest;
    cfg.backing_base = backing;
    cfg.guest_size = kWindow;
    cfg.vo_label_addr = kVoLabels;
    cfg.on_irq = OnIrq;
    cfg.on_flip = OnFlip;
    if (ps4gpu_init(&cfg) != 0) {
        return -1;
    }
    ps4gpu_memory_mapped(0, 0x2000000);
    return 0;
}

// Runs `body` in a child after a fresh ps4gpu_init; expects SIGABRT and `needle` on stderr.
void ExpectAbort(const char* what, const char* needle, void (*body)()) {
    std::fflush(stdout); // the child must not repeat buffered output
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        std::exit(2);
    }
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(pipefd[1], 2);
        close(pipefd[0]);
        if (InitGpu() != 0) {
            _exit(3);
        }
        body();
        ps4gpu_wait_idle();
        _exit(0); // reached only when nothing failed closed
    }
    close(pipefd[1]);
    std::string err;
    char buf[4096];
    ssize_t n;
    while ((n = read(pipefd[0], buf, sizeof buf)) > 0) {
        err.append(buf, size_t(n));
    }
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    const bool aborted = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
    const bool named = err.find(needle) != std::string::npos;
    if (!aborted || !named) {
        std::fprintf(stderr, "--- child stderr (%s) ---\n%s\n---\n", what, err.c_str());
    }
    Check(aborted && named, what);
}

void SubmitOne(uint64_t dcb, uint32_t dwords) {
    const uint64_t addr[1] = {dcb};
    const uint32_t bytes[1] = {dwords * 4};
    if (ps4gpu_submit(1, addr, bytes, nullptr, nullptr) != 0) {
        Check(false, "ps4gpu_submit accepted a valid command buffer");
    }
}

} // namespace

int main() {
    SetupWindow();

    // --- fail-closed address translation (each in a child process) ---
    ExpectAbort("DCB outside the guest window aborts with its guest address",
                "DCB addr=0x1fffffff0", [] {
                    const uint64_t addr[1] = {kWindow - 0x10};
                    const uint32_t bytes[1] = {64};
                    ps4gpu_submit(1, addr, bytes, nullptr, nullptr);
                });
    ExpectAbort("WRITE_DATA beyond the window aborts naming the packet's guest address",
                "while processing the PM4 packet at guest 0x100000", [] {
                    uint32_t* p = G32(kDcb);
                    p[0] = Type3(0x37, 4);
                    p[1] = 0x500;
                    p[2] = 0;
                    p[3] = uint32_t((kWindow + 0x1000) >> 32);
                    p[4] = 1;
                    SubmitOne(kDcb, 5);
                });
    ExpectAbort("unknown PM4 opcode aborts (UNREACHABLE) naming the packet",
                "while processing the PM4 packet at guest 0x100008", [] {
                    uint32_t* p = G32(kDcb + 8);
                    p[0] = Type3(0xEE, 1); // no such IT opcode
                    p[1] = 0;
                    SubmitOne(kDcb + 8, 2);
                });

    if (InitGpu() != 0) {
        std::printf("FAIL: ps4gpu_init\n");
        return 1;
    }

    // --- EOP: the label is visible when on_irq runs ---
    {
        constexpr uint32_t kIter = 32;
        bool ordered = true;
        for (uint32_t i = 1; i <= kIter; ++i) {
            const size_t n = PutEop(G32(kDcb), kLabels, 0xe0f0000u + i);
            SubmitOne(kDcb, uint32_t(n));
            if (!WaitFor([&] { return g_events.irqs.size() == i; })) {
                ordered = false;
                break;
            }
            std::scoped_lock lk{g_events.m};
            ordered &= g_events.irqs.back() == std::make_pair(0x40u, 0xe0f0000u + i);
        }
        ps4gpu_wait_idle();
        Check(ordered, "EOP label written through the backing view before on_irq (32 submissions)");
        ps4gpu_submit_done();
        SubmitOne(kDcb, uint32_t(PutEop(G32(kDcb), kLabels, 0x5d0e)));
        Check(WaitFor([] { return g_events.irqs.size() == kIter + 1 &&
                                  g_events.irqs.back().second == 0x5d0e; }),
              "submission after sceGnmSubmitDone waits for idle and still completes");
        ps4gpu_wait_idle();
    }

    // --- compute queue: RELEASE_MEM ordering, read pointer, split packet at ring end ---
    {
        g_events.m.lock();
        g_events.irqs.clear();
        g_events.irq_label = kLabels + 0x100;
        g_events.m.unlock();
        const int vqid = ps4gpu_map_compute_queue(0, 0, kRing, kRingDw, kReadPtr);
        Check(vqid >= 1 && *G32(kReadPtr) == 0, "MapComputeQueue returns a vqid and zeroes the read pointer");
        uint32_t offs = 0, expect_irqs = 0;
        bool ok = true;
        // 37 packets of 7 dwords: the 37th (dwords 252..258) is split at the 256-dword ring end.
        for (uint32_t k = 0; k < 37 && ok; ++k) {
            uint32_t pkt[7];
            PutReleaseMem(pkt, kLabels + 0x100, 0xc0de00u + k);
            for (uint32_t d = 0; d < 7; ++d) {
                G32(kRing)[(offs + d) % kRingDw] = pkt[d];
            }
            offs = (offs + 7) % kRingDw;
            ok &= ps4gpu_ding_dong(uint32_t(vqid), offs) == 0;
            ++expect_irqs;
            ok &= WaitFor([&] { return g_events.irqs.size() == expect_irqs; });
            if (ok) {
                std::scoped_lock lk{g_events.m};
                ok &= g_events.irqs.back() == std::make_pair(0u, 0xc0de00u + k);
            }
        }
        ps4gpu_wait_idle();
        Check(ok, "compute RELEASE_MEM label visible in on_irq(pipe 0) for 37 DingDongs incl. a ring-end split");
        Check(*G32(kReadPtr) == offs, "compute read pointer advanced to the last DingDong offset");
        Check(ps4gpu_unmap_compute_queue(uint32_t(vqid)) == 0, "UnmapComputeQueue");
    }

    // --- fault hook: guest-address dispatch ---
    {
        struct sigaction sa{};
        sa.sa_sigaction = FaultSignal;
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGSEGV, &sa, nullptr);
        sigaction(SIGBUS, &sa, nullptr);
        Core::Signals::Instance()->RegisterAccessViolationHandler(TestFaultHandler, 1000);
        g_guest[kFaultPage + 0x123] = 1;
        mprotect(g_guest + kFaultPage, 0x4000, PROT_READ);
        g_guest[kFaultPage + 0x123] = 7; // faults; dispatched with the guest address
        Check(g_fault_guest == kFaultPage + 0x123 && g_guest[kFaultPage + 0x123] == 7,
              "host fault in the window reaches handlers as guest address 0x4000123");
        int outside = 0;
        Check(ps4gpu_handle_fault(nullptr, &outside) == 0,
              "a fault outside the guest window is not claimed");
    }

    // --- VideoOut: CPU flip and submit-and-flip ---
    {
        ps4gpu_set_frame_dump(1, OnFrame, nullptr);
        const uint8_t c0[4] = {0x20, 0x40, 0x80, 0x11}; // B,G,R,A in memory (A8R8G8B8)
        const uint8_t c1[4] = {0xc0, 0x10, 0x30, 0x22};
        for (uint32_t i = 0; i < 64 * 64; ++i) {
            std::memcpy(g_guest + kBuf0 + i * 4, c0, 4);
            std::memcpy(g_guest + kBuf1 + i * 4, c1, 4);
        }
        const uint64_t bufs[2] = {kBuf0, kBuf1};
        const Ps4GpuBufferAttr attr{0x80000000u, 1 /* linear */, 64, 64, 64};
        Check(ps4gpu_register_buffers(0, bufs, 2, &attr) == 0, "RegisterBuffers (2 linear 64x64)");
        Check(ps4gpu_flip(5, 1) == -4, "flip of an unregistered buffer is rejected");

        const auto pixel_ok = [](const uint8_t* c) {
            std::scoped_lock lk{g_events.m};
            if (g_events.frame_w != 64 || g_events.frame_h != 64) {
                return false;
            }
            const uint8_t* p = &g_events.frame[(32 * 64 + 32) * 4];
            bool ok = p[3] == 255;
            for (int k = 0; k < 3; ++k) {
                ok &= std::abs(int(p[k]) - int(c[k])) <= 1;
            }
            return ok;
        };
        Check(ps4gpu_flip(0, 77) == 0 &&
                  WaitFor([] { return g_events.flips.size() == 1; }),
              "CPU flip is presented and reported");
        {
            std::scoped_lock lk{g_events.m};
            Check(g_events.flips[0].buffer_index == 0 && g_events.flips[0].flip_arg == 77 &&
                      !g_events.flips[0].is_eop,
                  "CPU flip report carries buffer 0, flip_arg 77, not EOP");
        }
        Check(pixel_ok(c0), "presented frame equals buffer 0 pixels (BGRA, alpha forced to 255)");

        // submit-and-flip, plain prepareFlip.
        const size_t n = PutPrepareFlip(G32(kDcb), kNopPrepareFlip);
        const uint64_t addr[1] = {kDcb};
        const uint32_t bytes[1] = {uint32_t(n * 4)};
        Check(ps4gpu_submit_flip(1, addr, bytes, nullptr, nullptr, 1, 99) == 0 &&
                  WaitFor([] { return g_events.flips.size() == 2; }),
              "submit-and-flip presents through the patched flip packet");
        {
            std::scoped_lock lk{g_events.m};
            Check(g_events.flips[1].buffer_index == 1 && g_events.flips[1].flip_arg == 99 &&
                      g_events.flips[1].is_eop,
                  "EOP flip report carries buffer 1, flip_arg 99, EOP");
        }
        Check(G32(kDcb)[0] == Type3(0x37, 4) && G32(kDcb)[6] == 0x68750776u,
              "prepareFlip patched to WRITE_DATA(label) + PatchedFlip NOP");
        Check(*reinterpret_cast<uint64_t*>(g_guest + kVoLabels + 8) == 1 &&
                  *reinterpret_cast<uint64_t*>(g_guest + kVoLabels) == 0,
              "VideoOut labels: buffer 1 locked (1), previous buffer 0 released (0)");
        Check(pixel_ok(c1), "presented frame equals buffer 1 pixels");

        // submit-and-flip with interrupt + label: EOP writes the guest label, then on_irq.
        g_events.m.lock();
        g_events.irqs.clear();
        g_events.irq_label = kLabels + 0x200;
        g_events.m.unlock();
        PutPrepareFlip(G32(kDcb), kNopPrepareFlipIntLabel, kLabels + 0x200, 0xf11b);
        Check(ps4gpu_submit_flip(1, addr, bytes, nullptr, nullptr, 0, 100) == 0 &&
                  WaitFor([] { return g_events.flips.size() == 3 && !g_events.irqs.empty(); }),
              "submit-and-flip (interrupt+label) presents and raises EOP");
        {
            std::scoped_lock lk{g_events.m};
            Check(g_events.irqs[0] == std::make_pair(0x40u, 0xf11bu),
                  "flip EOP label visible when on_irq runs");
        }
        Check(pixel_ok(c0), "presented frame equals buffer 0 pixels again");

        // Negative: no prepareFlip packet.
        G32(kDcb)[0] = Type3(0x10, 63);
        uint64_t presented = 0;
        uint32_t pending = 0;
        Check(ps4gpu_submit_flip(1, addr, bytes, nullptr, nullptr, 0, 101) == -3,
              "submit-and-flip without a prepareFlip packet is rejected");
        ps4gpu_wait_idle();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        ps4gpu_flip_counts(&presented, &pending);
        Check(presented == 3 && pending == 0, "flip counters: 3 presented, none pending");
    }

    // --- Present cadence: 60 Hz vblank ticks from a fixed epoch ---
    {
        constexpr uint64_t kPeriodNum = 1'000'000'000, kPeriodDen = 60; // 16.6667 ms
        const auto tick = [](uint64_t n) { return ps4gpu_vblank_tick_ns(n); };
        Check(tick(60) == 1'000'000'000 && tick(3) == 50'000'000 && tick(1) == 16'666'666,
              "vblank ticks are n * 1000/60 ms (60 Hz)");
        Check(tick(3'600'000'000ull) == 3'600'000'000ull * kPeriodNum / kPeriodDen,
              "tick times stay exact after 600 days of ticks (no accumulated rounding)");
        const uint64_t t10 = tick(10);
        Check(ps4gpu_next_flip_tick(t10 + 500'000, 0, 0, 0) == 10,
              "a flip requested 0.5 ms after a tick is presented on that tick");
        Check(ps4gpu_next_flip_tick(t10 + 2'000'000, 0, 0, 0) == 11,
              "a flip requested 2 ms after a tick waits for the next tick");
        Check(ps4gpu_next_flip_tick(t10 + 200'000, 1, 10, 0) == 11,
              "never two flips on one tick");
        Check(ps4gpu_next_flip_tick(tick(11) + 100, 1, 10, 1) == 12,
              "flip rate 1: one flip per two ticks");
        Check(ps4gpu_next_flip_tick(tick(15) + 3'000'000, 1, 10, 0) == 16,
              "a late flip skips ahead to the next tick (no catch-up burst)");

        // Real time: 300 queued CPU flips must be presented one per tick, on the tick grid.
        ps4gpu_set_frame_dump(0, nullptr, nullptr);
        size_t base;
        {
            std::scoped_lock lk{g_events.m};
            base = g_events.flips.size();
        }
        constexpr size_t kFlips = 300;
        // The flip queue holds 16 (FLIP_QUEUE_FULL beyond); keep it topped up like a guest.
        for (size_t i = 0; i < kFlips; ++i) {
            while (ps4gpu_flip(int32_t(i & 1), int64_t(1000 + i)) == -5) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        Check(WaitFor([&] { return g_events.flips.size() >= base + kFlips; }, 15000),
              "300 queued CPU flips are presented");
        std::vector<uint64_t> t;
        {
            std::scoped_lock lk{g_events.m};
            for (size_t i = base; i < g_events.flips.size(); ++i) {
                t.push_back(g_events.flips[i].present_ns);
            }
        }
        if (t.size() >= kFlips) {
            const double period = double(kPeriodNum) / double(kPeriodDen);
            size_t one_tick = 0, other = 0;
            double worst_phase = 0;
            for (size_t i = 0; i < t.size(); ++i) {
                if (i > 0) {
                    const double ticks = double(t[i] - t[i - 1]) / period;
                    (ticks > 0.5 && ticks < 1.5) ? ++one_tick : ++other;
                }
                // Presentation completes shortly after its tick: phase from the tick grid.
                const uint64_t n = uint64_t(double(t[i]) / period);
                const double phase = double(t[i]) - double(tick(n));
                worst_phase = std::max(worst_phase, phase);
            }
            const double mean = double(t.back() - t.front()) / double(t.size() - 1);
            const double first_half = double(t[t.size() / 2] - t.front()) / double(t.size() / 2);
            const double second_half =
                double(t.back() - t[t.size() / 2]) / double(t.size() - 1 - t.size() / 2);
            std::printf("present cadence: %zu flips, mean period %.4f ms (tick %.4f ms, %+.4f%%), "
                        "halves %.4f / %.4f ms, %zu one-tick intervals, %zu other, max phase "
                        "after tick %.3f ms\n",
                        t.size(), mean / 1e6, period / 1e6, 100.0 * (mean - period) / period,
                        first_half / 1e6, second_half / 1e6, one_tick, other, worst_phase / 1e6);
            Check(std::abs(mean - period) < 0.001 * period, "mean present period within 0.1%");
            Check(std::abs(first_half - second_half) < 0.001 * period,
                  "no drift between the first and second half");
            Check(other == 0, "every flip on the next tick (no skipped or doubled ticks)");
            Check(worst_phase < 4e6, "presentation stays within 4 ms after its vblank tick");
        }
    }

    // --- High frame rate (decision 0006): present clock at the cap only while gameplay frames are marked ---
    {
        const auto ptick = [](uint64_t n, uint32_t hz) { return ps4gpu_present_tick_ns(n, hz); };
        Check(ptick(120, 120) == 1'000'000'000 && ptick(1, 120) == 8'333'333 && ptick(240, 240) == 1'000'000'000,
              "present ticks are n * 1e9 / hz ns");
        bool aligned = true;
        for (uint64_t n = 0; n < 100'000; ++n) {
            aligned = aligned && ptick(2 * n, 120) == ps4gpu_vblank_tick_ns(n) &&
                      ptick(4 * n, 240) == ps4gpu_vblank_tick_ns(n);
        }
        Check(aligned, "every 60 Hz vblank is also a 120 Hz and a 240 Hz present tick (same epoch)");
        const uint64_t t20 = ptick(20, 120);
        Check(ps4gpu_next_present_tick(t20 + 200'000, 1, 20, 0, 120) == 21,
              "120 Hz, guest flip rate 0: one flip per present tick");
        Check(ps4gpu_next_present_tick(t20 + 200'000, 1, 20, 1, 120) == 24,
              "120 Hz, guest flip rate 1 (30 FPS): four present ticks, the PS4's wall time");
        Check(ps4gpu_next_present_tick(ptick(80, 240) + 100, 1, 80, 2, 240) == 92,
              "240 Hz, guest flip rate 2 (20 FPS): twelve present ticks");
        Check(ps4gpu_next_present_tick(t20 + 2'000'000, 0, 0, 0, 120) == 21,
              "120 Hz: a flip 2 ms after a tick waits for the next tick");
        Check(ps4gpu_set_frame_cap(90) == -1 && ps4gpu_set_frame_cap(144) == -1,
              "frame caps other than 30, 60, 120, 240 are rejected");
        Check(ps4gpu_set_frame_cap(120) == 0, "frame cap 120 accepted");
        Check(ps4gpu_present_hz() == 60, "cap 120 without gameplay frames: present clock 60 Hz");
        ps4gpu_high_rate_frame();
        Check(ps4gpu_present_hz() == 120, "cap 120 with a gameplay frame: present clock 120 Hz");

        // Real time: queued flips while gameplay frames are marked are presented one per 120 Hz tick.
        size_t base;
        {
            std::scoped_lock lk{g_events.m};
            base = g_events.flips.size();
        }
        constexpr size_t kFlips = 240;
        for (size_t i = 0; i < kFlips; ++i) {
            ps4gpu_high_rate_frame();
            while (ps4gpu_flip(int32_t(i & 1), int64_t(5000 + i)) == -5) {
                ps4gpu_high_rate_frame();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        // Keep marking gameplay frames (as the game's note-input hook does every frame) until done.
        for (int k = 0; k < 400 && !WaitFor([&] { return g_events.flips.size() >= base + kFlips; }, 10); ++k) {
            ps4gpu_high_rate_frame();
        }
        std::vector<uint64_t> t;
        {
            std::scoped_lock lk{g_events.m};
            for (size_t i = base; i < g_events.flips.size(); ++i) {
                t.push_back(g_events.flips[i].present_ns);
            }
        }
        Check(t.size() >= kFlips, "240 queued flips are presented at 120 Hz");
        if (t.size() >= kFlips) {
            // Skip the first flips: the switch from the 60 Hz clock happens at the first of them.
            const size_t from = 8;
            const double period = 1e9 / 120.0;
            size_t one_tick = 0, other = 0;
            for (size_t i = from + 1; i < t.size(); ++i) {
                const double ticks = double(t[i] - t[i - 1]) / period;
                (ticks > 0.5 && ticks < 1.5) ? ++one_tick : ++other;
            }
            const double mean = double(t.back() - t[from]) / double(t.size() - 1 - from);
            std::printf("present cadence at cap 120: %zu flips, mean period %.4f ms (tick %.4f ms), "
                        "%zu one-tick intervals, %zu other\n",
                        t.size() - from, mean / 1e6, period / 1e6, one_tick, other);
            Check(std::abs(mean - period) < 0.001 * period, "cap 120: mean present period 8.333 ms within 0.1%");
            Check(other == 0, "cap 120: every flip on the next 120 Hz tick");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        Check(ps4gpu_present_hz() == 60, "250 ms after the last gameplay frame the present clock is back at 60 Hz");
        Check(ps4gpu_set_frame_cap(60) == 0, "frame cap 60 restored");
    }

    ps4gpu_shutdown();
#if defined(__linux__)
    Check(linux_guest_destroy(&g_window) == 0, "release both guest memory views");
#endif
    std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "ALL PASSED", g_failures);
    return g_failures ? 1 : 0;
}
