// SPDX-License-Identifier: GPL-2.0-or-later
// Offline GPU replay harness. Loads a capture written by ps4_gpu_replay.cpp (PS4_GPU_REPLAY_CAPTURE),
// maps its guest pages at their guest addresses in a fresh guest address space, and replays every
// captured submission and compute ring through the production command processor
// (ps4_gnm_metal_process_command_buffers / ps4_gnm_strict_process_ring) and the production scanout
// detile, `--iterations` times. Every iteration checks the SHA-256 of each written render/depth
// target and of each presented scanout against the capture; --verify-pages also compares every
// GPU window page with the capture's post-event page hashes. Built and driven by gpu_replay.py.
#include "ps4_gnm_metal.h"
#include "ps4_gpu_prof.h"
#include "ps4_gpu_replay.h"
#include "ps4_videoout_scanout.h"

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" int32_t ps4_gnm_strict_process_ring(GuestContext *ctx, uint32_t vqid, uint64_t ring_address,
                                               uint32_t ring_dw, uint32_t previous, uint32_t next,
                                               const char *metadata);

namespace {

constexpr uint64_t kPage = 16384;

double NowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

[[noreturn]] void Die(const std::string &msg) {
    std::fprintf(stderr, "gpu_replay: %s\n", msg.c_str());
    std::exit(2);
}

// Pages the VM holds (present or compressed/swapped). See PageHasData in ps4_gpu_replay.cpp for why
// mincore is not usable once the GPU has used the window buffers.
inline bool HasData(int d) { return (d & (VM_PAGE_QUERY_PAGE_PRESENT | VM_PAGE_QUERY_PAGE_PAGED_OUT)) != 0; }

// Page dispositions of [host, host + bytes).
std::vector<int> Dispositions(uint8_t *host, uint64_t bytes) {
    const uint64_t pages = bytes / kPage;
    std::vector<int> d(pages, 0);
    constexpr uint64_t kChunk = 1u << 16;
    for (uint64_t p = 0; p < pages; p += kChunk) {
        mach_vm_size_t n = std::min<uint64_t>(kChunk, pages - p);
        if (mach_vm_page_range_query(mach_task_self(), reinterpret_cast<mach_vm_offset_t>(host + p * kPage), n * kPage,
                                     reinterpret_cast<mach_vm_address_t>(d.data() + p), &n) != KERN_SUCCESS)
            Die("mach_vm_page_range_query failed");
    }
    return d;
}

std::vector<uint8_t> ReadAll(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) Die("cannot read " + path);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

struct Reader {
    const std::vector<uint8_t> &b;
    size_t at = 0;
    std::string name;
    template <typename T>
    T Get() {
        if (b.size() - at < sizeof(T)) Die(name + ": truncated");
        T v;
        std::memcpy(&v, b.data() + at, sizeof(T));
        at += sizeof(T);
        return v;
    }
    void Magic(const char *m) {
        if (b.size() < 8 || std::memcmp(b.data(), m, 8) != 0) Die(name + ": bad magic");
        at = 8;
    }
    const uint8_t *Take(size_t n) {
        if (b.size() - at < n) Die(name + ": truncated");
        const uint8_t *p = b.data() + at;
        at += n;
        return p;
    }
};

using Fields = std::map<std::string, std::string>;

struct Target {
    uint64_t base = 0, bytes = 0;
    std::string sha;
};

struct Delta {
    std::vector<uint64_t> addr;
    std::vector<uint32_t> offset;  // into data, or UINT32_MAX for a zero page
    std::vector<uint8_t> data;
};

struct Event {
    enum Kind { kSubmit, kRing } kind = kSubmit;
    uint64_t e = 0;
    uint64_t flip = 0;
    Delta delta;
    std::vector<uint32_t> reg_keys, reg_values;
    // Submit.
    uint32_t count = 0;
    bool has_ccb = false;
    std::vector<uint64_t> dcb_addr, ccb_addr;
    std::vector<uint32_t> dcb_size, ccb_size;
    std::vector<uint8_t> words;  // DCB then CCB per buffer
    // Ring.
    uint32_t vqid = 0, ring_dw = 0, previous = 0, next = 0;
    uint64_t ring_addr = 0;
    std::vector<uint8_t> ring_words;
    std::vector<Target> targets;
    std::unordered_map<uint64_t, uint64_t> pagehash;
    bool has_pagehash = false;
    int rc = 0;
    uint64_t win_a = 0, win_b = 0;  // windows the live run had wrapped after this event (0: not recorded)
};

struct Flip {
    uint64_t ordinal = 0;
    int64_t arg = 0;
    uint64_t addr = 0;
    uint32_t width = 0, height = 0, pitch = 0, format = 0, tmode = 0;
    std::string sha;
    size_t events_before = 0;  // number of events that precede this flip
};

struct CaptureData {
    uint64_t mem_size = 0;
    std::vector<std::pair<uint64_t, uint64_t>> windows;
    std::vector<Event> events;
    std::vector<Flip> flips;
    bool complete = false;
};

Fields ParseFields(const std::vector<std::string> &cols, size_t from) {
    Fields f;
    for (size_t i = from; i < cols.size(); ++i) {
        const size_t eq = cols[i].find('=');
        if (eq != std::string::npos) f[cols[i].substr(0, eq)] = cols[i].substr(eq + 1);
    }
    return f;
}

uint64_t Num(const Fields &f, const char *key) {
    auto it = f.find(key);
    if (it == f.end()) Die(std::string("events.tsv: missing ") + key);
    return std::strtoull(it->second.c_str(), nullptr, 0);
}

void LoadDelta(const std::string &path, Delta *d) {
    const std::vector<uint8_t> b = ReadAll(path);
    Reader r{b, 0, path};
    r.Magic("P4RPAGE1");
    if (r.Get<uint64_t>() != kPage) Die(path + ": page size");
    const uint64_t n = r.Get<uint64_t>();
    for (uint64_t i = 0; i < n; ++i) {
        const uint64_t addr = r.Get<uint64_t>();
        const uint32_t kind = r.Get<uint32_t>();
        d->addr.push_back(addr);
        if (kind == 1) {
            d->offset.push_back(static_cast<uint32_t>(d->data.size() / kPage));
            const uint8_t *p = r.Take(kPage);
            d->data.insert(d->data.end(), p, p + kPage);
        } else if (kind == 0) {
            d->offset.push_back(UINT32_MAX);
        } else {
            Die(path + ": bad page kind");
        }
    }
}

CaptureData Load(const std::string &dir) {
    CaptureData c;
    std::ifstream f(dir + "/events.tsv");
    if (!f) Die("no events.tsv in " + dir);
    std::string line;
    std::map<uint64_t, size_t> index;  // event id -> position
    auto ev = [&](uint64_t e) -> Event & {
        auto it = index.find(e);
        if (it == index.end()) {
            index[e] = c.events.size();
            c.events.emplace_back();
            c.events.back().e = e;
            return c.events.back();
        }
        return c.events[it->second];
    };
    bool seen_format = false;
    while (std::getline(f, line)) {
        std::vector<std::string> cols;
        std::stringstream ss(line);
        std::string col;
        while (std::getline(ss, col, '\t')) cols.push_back(col);
        if (cols.empty()) continue;
        const std::string &k = cols[0];
        if (k == "format") {
            if (cols.size() < 2 || cols[1] != "ps4-gpu-replay-v1") Die("unsupported capture format");
            seen_format = true;
        } else if (k == "memory") {
            const Fields fl = ParseFields(cols, 1);
            c.mem_size = Num(fl, "mem_size");
            if (Num(fl, "page") != kPage) Die("capture page size differs");
        } else if (k == "window") {
            const Fields fl = ParseFields(cols, 1);
            c.windows.emplace_back(Num(fl, "guest"), Num(fl, "bytes"));
        } else if (k == "regs" || k == "delta" || k == "submit" || k == "ring" || k == "target" || k == "done") {
            if (cols.size() < 2) Die("events.tsv: short line");
            const uint64_t e = std::strtoull(cols[1].c_str(), nullptr, 0);
            const Fields fl = ParseFields(cols, 2);
            Event &x = ev(e);
            if (k == "regs") {
                const std::vector<uint8_t> b = ReadAll(dir + "/" + fl.at("file"));
                Reader r{b, 0, fl.at("file")};
                r.Magic("P4RREGS1");
                const uint64_t n = r.Get<uint64_t>();
                for (uint64_t i = 0; i < n; ++i) {
                    x.reg_keys.push_back(r.Get<uint32_t>());
                    x.reg_values.push_back(r.Get<uint32_t>());
                }
            } else if (k == "delta") {
                LoadDelta(dir + "/" + fl.at("file"), &x.delta);
            } else if (k == "submit") {
                x.kind = Event::kSubmit;
                x.flip = Num(fl, "flip");
                const std::vector<uint8_t> b = ReadAll(dir + "/" + fl.at("file"));
                Reader r{b, 0, fl.at("file")};
                r.Magic("P4RSUBM1");
                x.count = r.Get<uint32_t>();
                x.has_ccb = r.Get<uint32_t>() != 0;
                uint64_t total = 0;
                for (uint32_t i = 0; i < x.count; ++i) {
                    x.dcb_addr.push_back(r.Get<uint64_t>());
                    x.dcb_size.push_back(r.Get<uint32_t>());
                    x.ccb_addr.push_back(r.Get<uint64_t>());
                    x.ccb_size.push_back(r.Get<uint32_t>());
                    total += x.dcb_size.back() + (x.has_ccb ? x.ccb_size.back() : 0);
                }
                const uint8_t *w = r.Take(total);
                x.words.assign(w, w + total);
            } else if (k == "ring") {
                x.kind = Event::kRing;
                x.flip = Num(fl, "flip");
                const std::vector<uint8_t> b = ReadAll(dir + "/" + fl.at("file"));
                Reader r{b, 0, fl.at("file")};
                r.Magic("P4RRING1");
                x.vqid = r.Get<uint32_t>();
                x.ring_dw = r.Get<uint32_t>();
                x.ring_addr = r.Get<uint64_t>();
                x.previous = r.Get<uint32_t>();
                x.next = r.Get<uint32_t>();
                const uint8_t *w = r.Take(uint64_t(x.ring_dw) * 4);
                x.ring_words.assign(w, w + uint64_t(x.ring_dw) * 4);
            } else if (k == "target") {
                Target t{Num(fl, "base"), Num(fl, "bytes"), fl.at("sha256")};
                x.targets.push_back(t);
            } else if (k == "done") {
                x.rc = static_cast<int>(std::strtol(fl.at("rc").c_str(), nullptr, 0));
                if (fl.count("win_a")) x.win_a = Num(fl, "win_a");
                if (fl.count("win_b")) x.win_b = Num(fl, "win_b");
                const std::vector<uint8_t> b = ReadAll(dir + "/" + fl.at("pagehash"));
                Reader r{b, 0, fl.at("pagehash")};
                r.Magic("P4RHASH1");
                if (r.Get<uint64_t>() != kPage) Die("pagehash page size");
                const uint64_t n = r.Get<uint64_t>();
                x.pagehash.reserve(n);
                for (uint64_t i = 0; i < n; ++i) {
                    const uint64_t a = r.Get<uint64_t>();
                    x.pagehash[a] = r.Get<uint64_t>();
                }
                x.has_pagehash = true;
            }
        } else if (k == "flip") {
            const Fields fl = ParseFields(cols, 2);
            Flip fp;
            fp.ordinal = std::strtoull(cols[1].c_str(), nullptr, 0);
            fp.arg = static_cast<int64_t>(std::strtoll(fl.at("arg").c_str(), nullptr, 0));
            fp.addr = Num(fl, "addr");
            fp.width = static_cast<uint32_t>(Num(fl, "width"));
            fp.height = static_cast<uint32_t>(Num(fl, "height"));
            fp.pitch = static_cast<uint32_t>(Num(fl, "pitch"));
            fp.format = static_cast<uint32_t>(Num(fl, "format"));
            fp.tmode = static_cast<uint32_t>(Num(fl, "tmode"));
            fp.sha = fl.at("bgra_sha256");
            fp.events_before = c.events.size();
            c.flips.push_back(fp);
        } else if (k == "complete") {
            c.complete = true;
        } else if (k == "error") {
            Die("capture recorded an error: " + line);
        }
    }
    if (!seen_format || !c.mem_size || c.windows.empty()) Die("incomplete capture header");
    for (const Event &x : c.events) {
        if (x.rc != 0) Die("captured event " + std::to_string(x.e) + " failed in the live run");
        if (!x.has_pagehash) Die("captured event " + std::to_string(x.e) + " has no done record");
    }
    return c;
}

bool WritePng(const std::string &path, const uint8_t *bgra, uint32_t w, uint32_t h) {
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef bm = CGBitmapContextCreate(const_cast<uint8_t *>(bgra), w, h, 8, size_t(w) * 4, cs,
                                            kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
    CGImageRef img = bm ? CGBitmapContextCreateImage(bm) : nullptr;
    bool ok = false;
    if (img) {
        NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
        CGImageDestinationRef dst = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, CFSTR("public.png"), 1, nullptr);
        if (dst) {
            CGImageDestinationAddImage(dst, img, nullptr);
            ok = CGImageDestinationFinalize(dst);
            CFRelease(dst);
        }
        CGImageRelease(img);
    }
    if (bm) CGContextRelease(bm);
    CGColorSpaceRelease(cs);
    return ok;
}

struct Options {
    std::string dir;
    int iterations = 3;
    bool verify_pages = false;
    std::string png_dir;
    bool no_check = false;
};

}  // namespace

int main(int argc, char **argv) {
    @autoreleasepool {
        Options o;
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--iterations" && i + 1 < argc) o.iterations = std::atoi(argv[++i]);
            else if (a == "--verify-pages") o.verify_pages = true;
            else if (a == "--png-dir" && i + 1 < argc) o.png_dir = argv[++i];
            else if (a == "--no-check") o.no_check = true;
            else if (o.dir.empty() && a[0] != '-') o.dir = a;
            else Die("usage: gpu_replay_harness <capture-dir> [--iterations N] [--verify-pages] [--png-dir D] [--no-check]");
        }
        if (o.dir.empty() || o.iterations < 1) Die("need a capture directory and iterations >= 1");
        const double load0 = NowMs();
        CaptureData cap = Load(o.dir);
        if (cap.events.empty()) Die("capture has no events");
        if (!cap.complete) std::printf("note: capture has no complete record (run ended early); replaying what exists\n");
        uint64_t base_pages = 0;
        for (const Event &x : cap.events) base_pages += x.delta.addr.size();
        std::printf("loaded %zu events, %zu flips, %llu delta pages (%.0f MiB) in %.0f ms\n", cap.events.size(),
                    cap.flips.size(), (unsigned long long)base_pages, double(base_pages) * kPage / 1048576.0,
                    NowMs() - load0);

        GuestContext ctx{};
        void *mem = mmap(nullptr, cap.mem_size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
        if (mem == MAP_FAILED) Die("guest mmap failed");
        ctx.mem_base = static_cast<uint8_t *>(mem);
        ctx.mem_size = cap.mem_size;
        uint64_t a_size = 0, b_base = 0, b_size = 0;
        if (ps4_gnm_gpu_windows(&ctx, &a_size, &b_base, &b_size) != 0) Die("windows");
        // Wrap the same window sizes as the live run (its largest), so faults and memory use match it.
        uint64_t live_a = 0, live_b = 0;
        for (const Event &x : cap.events) {
            live_a = std::max(live_a, x.win_a);
            live_b = std::max(live_b, x.win_b);
        }
        if (std::getenv("GPU_REPLAY_FULL_WINDOWS")) {
            live_a = live_b = 0;  // A/B: wrap the full 4 GiB windows as the runtime did before window sizing
            std::printf("windows: full 4 GiB (GPU_REPLAY_FULL_WINDOWS)\n");
        }
        if (live_a || live_b) {
            ps4_gnm_set_window_limits(live_a, live_b);
            std::printf("windows: A 0x%llx B 0x%llx (as recorded)\n", (unsigned long long)live_a,
                        (unsigned long long)live_b);
        }
        std::vector<std::pair<uint64_t, uint64_t>> wins;
        if (a_size) wins.emplace_back(0, a_size);
        if (b_size) wins.emplace_back(b_base, b_size);
        if (wins != cap.windows) Die("capture windows differ from this runtime's GPU windows");

        const bool prof = ps4_gpu_prof_enabled() != 0;
        std::vector<uint8_t> staging;
        uint64_t mismatches = 0;
        std::vector<double> iter_ms;
        std::vector<std::vector<double>> flip_ms(o.iterations);
        std::vector<std::string> first_flip_sha;
        for (int it = 0; it < o.iterations; ++it) {
            // Reset the windows to zero (pages not in the base are cleared; the first delta restores the rest).
            for (const auto &w : wins) {
                uint8_t *host = ctx.mem_base + w.first;
                const uint64_t pages = w.second / kPage;
                const std::vector<int> vec = Dispositions(host, w.second);
                for (uint64_t p = 0; p < pages; ++p)
                    if (HasData(vec[p])) std::memset(host + p * kPage, 0, kPage);
            }
            ps4_gnm_import_registers(cap.events[0].reg_keys.data(), cap.events[0].reg_values.data(),
                                     cap.events[0].reg_keys.size());
            double it_gpu = 0.0, flip_t0 = NowMs(), flip_gpu = 0.0, flip_delta = 0.0, last_flip_start = 0.0;
            size_t ev_i = 0, flip_i = 0;
            uint64_t reg_mismatch = 0;
            auto run_flip = [&](const Flip &fp) {
                const double t0 = NowMs();
                const uint64_t bytes = uint64_t(fp.width) * fp.height * 4u;
                staging.assign(bytes, 0);
                int rc;
                const bool gpu = fp.tmode == PS4_VIDEOOUT_TILING_TILE &&
                                 (fp.format == PS4_VIDEOOUT_FORMAT_A8R8G8B8_SRGB ||
                                  fp.format == PS4_VIDEOOUT_FORMAT_A8B8G8R8_SRGB);
                if (gpu) {
                    rc = ps4_gnm_scanout_detile(&ctx, fp.addr, ctx.mem_size - fp.addr, fp.width, fp.height, fp.pitch,
                                                fp.format == PS4_VIDEOOUT_FORMAT_A8B8G8R8_SRGB ? 1u : 0u,
                                                staging.data(), staging.size());
                } else {
                    rc = ps4_videoout_scanout_to_bgra8(ctx.mem_base + fp.addr, ctx.mem_size - fp.addr, fp.format,
                                                       fp.tmode, fp.width, fp.height, fp.pitch, staging.data(),
                                                       staging.size());
                }
                const double detile = NowMs() - t0;
                flip_gpu += detile;
                it_gpu += detile;
                if (rc != 0) Die("scanout detile failed for flip " + std::to_string(fp.ordinal));
                // The GPU detile must equal the CPU reference detile (ps4_videoout_scanout.c) byte for byte.
                const char *detile_check = "cpu-path";
                if (gpu && it == 0) {
                    std::vector<uint8_t> ref(bytes, 0);
                    const int cpu = ps4_videoout_scanout_to_bgra8(ctx.mem_base + fp.addr, ctx.mem_size - fp.addr,
                                                                  fp.format, fp.tmode, fp.width, fp.height, fp.pitch,
                                                                  ref.data(), ref.size());
                    if (cpu != 0 || ref != staging) {
                        ++mismatches;
                        detile_check = "GPU-CPU-DIFFER";
                    } else {
                        detile_check = "gpu=cpu";
                    }
                } else if (gpu) {
                    detile_check = "gpu";
                }
                char hex[65];
                ps4_gpu_replay_sha256_hex(staging.data(), staging.size(), hex);
                const bool match = fp.sha == hex;
                if (!match && !o.no_check) ++mismatches;
                if (it == 0) first_flip_sha.push_back(hex);
                else if (first_flip_sha[&fp - cap.flips.data()] != hex) {
                    ++mismatches;
                    std::printf("NONDETERMINISTIC flip %llu: iteration %d scanout differs from iteration 0\n",
                                (unsigned long long)fp.ordinal, it);
                }
                if (!o.png_dir.empty() && it == 0) {
                    const std::string path = o.png_dir + "/replay-flip-" + std::to_string(fp.ordinal) + ".png";
                    if (!WritePng(path, staging.data(), fp.width, fp.height)) Die("png write failed: " + path);
                }
                const double now = NowMs();
                if (prof) {
                    ps4_gpu_prof_flip((long long)fp.arg, last_flip_start > 0 ? t0 - last_flip_start : 0.0,
                                      t0 - flip_t0, now - t0);
                }
                last_flip_start = t0;
                std::printf("replay iter=%d flip=%llu gpu_ms=%.2f detile_ms=%.2f delta_ms=%.2f wall_ms=%.2f "
                            "scanout=%s detile=%s sha256=%s\n", it, (unsigned long long)fp.ordinal, flip_gpu, detile,
                            flip_delta, now - flip_t0, match ? "match" : "MISMATCH", detile_check, hex);
                flip_ms[it].push_back(flip_gpu);
                flip_gpu = 0.0;
                flip_delta = 0.0;
                flip_t0 = NowMs();
            };
            for (ev_i = 0; ev_i < cap.events.size(); ++ev_i) {
                while (flip_i < cap.flips.size() && cap.flips[flip_i].events_before == ev_i) run_flip(cap.flips[flip_i++]);
                const Event &x = cap.events[ev_i];
                const double d0 = NowMs();
                for (size_t p = 0; p < x.delta.addr.size(); ++p) {
                    uint8_t *dst = ctx.mem_base + x.delta.addr[p];
                    if (x.delta.offset[p] == UINT32_MAX) std::memset(dst, 0, kPage);
                    else std::memcpy(dst, x.delta.data.data() + size_t(x.delta.offset[p]) * kPage, kPage);
                }
                if (ev_i > 0) {
                    std::vector<uint32_t> keys(1u << 16), vals(1u << 16);
                    const size_t n = ps4_gnm_export_registers(keys.data(), vals.data(), keys.size());
                    keys.resize(n);
                    vals.resize(n);
                    if (keys != x.reg_keys || vals != x.reg_values) ++reg_mismatch;
                }
                ps4_gpu_replay_set_tracking(1);
                int32_t rc = 0;
                double g0 = 0.0;
                if (x.kind == Event::kSubmit) {
                    size_t off = 0;
                    for (uint32_t i = 0; i < x.count; ++i) {
                        std::memcpy(ctx.mem_base + x.dcb_addr[i], x.words.data() + off, x.dcb_size[i]);
                        off += x.dcb_size[i];
                        if (x.has_ccb && x.ccb_size[i]) {
                            std::memcpy(ctx.mem_base + x.ccb_addr[i], x.words.data() + off, x.ccb_size[i]);
                            off += x.ccb_size[i];
                        }
                    }
                    flip_delta += NowMs() - d0;
                    g0 = NowMs();
                    rc = ps4_gnm_metal_process_command_buffers(&ctx, x.count, x.dcb_addr.data(), x.dcb_size.data(),
                                                               x.has_ccb ? x.ccb_addr.data() : nullptr,
                                                               x.has_ccb ? x.ccb_size.data() : nullptr);
                } else {
                    std::memcpy(ctx.mem_base + x.ring_addr, x.ring_words.data(), x.ring_words.size());
                    flip_delta += NowMs() - d0;
                    g0 = NowMs();
                    rc = ps4_gnm_strict_process_ring(&ctx, x.vqid, x.ring_addr, x.ring_dw, x.previous, x.next,
                                                     "replay");
                }
                const double g = NowMs() - g0;
                flip_gpu += g;
                it_gpu += g;
                if (rc != 0) Die("event " + std::to_string(x.e) + " failed in replay (rc " + std::to_string(rc) + ")");
                std::vector<uint64_t> bases(256), sizes(256);
                const size_t nt = ps4_gpu_replay_take_targets(bases.data(), sizes.data(), bases.size());
                ps4_gpu_replay_set_tracking(0);
                if (!o.no_check) {
                    if (nt != x.targets.size()) {
                        ++mismatches;
                        std::printf("MISMATCH event %llu: %zu targets written, capture has %zu\n",
                                    (unsigned long long)x.e, nt, x.targets.size());
                    }
                    for (size_t i = 0; i < std::min(nt, x.targets.size()); ++i) {
                        char hex[65];
                        ps4_gpu_replay_sha256_hex(ctx.mem_base + bases[i], sizes[i], hex);
                        if (bases[i] != x.targets[i].base || sizes[i] != x.targets[i].bytes || x.targets[i].sha != hex) {
                            ++mismatches;
                            std::printf("MISMATCH event %llu target 0x%llx (%llu bytes): replay %s capture %s\n",
                                        (unsigned long long)x.e, (unsigned long long)bases[i],
                                        (unsigned long long)sizes[i], hex, x.targets[i].sha.c_str());
                        }
                    }
                }
                if (o.verify_pages) {
                    uint64_t bad = 0, checked = 0;
                    std::vector<uint64_t> first_bad;
                    for (const auto &w : wins) {
                        uint8_t *host = ctx.mem_base + w.first;
                        const uint64_t pages = w.second / kPage;
                        const std::vector<int> vec = Dispositions(host, w.second);
                        for (uint64_t p = 0; p < pages; ++p) {
                            const uint64_t addr = w.first + p * kPage;
                            auto e = x.pagehash.find(addr);
                            const uint64_t want = e == x.pagehash.end() ? 0 : e->second;
                            if (!HasData(vec[p]) && !want) continue;
                            const uint64_t got = HasData(vec[p]) ? ps4_gpu_replay_page_hash(host + p * kPage, kPage) : 0;
                            ++checked;
                            if (got != want) {
                                ++bad;
                                if (first_bad.size() < 8) first_bad.push_back(addr);
                            }
                        }
                    }
                    std::printf("pages event %llu: %llu checked, %llu differ", (unsigned long long)x.e,
                                (unsigned long long)checked, (unsigned long long)bad);
                    for (uint64_t a : first_bad) std::printf(" 0x%llx", (unsigned long long)a);
                    std::printf("\n");
                    if (bad && !o.no_check) ++mismatches;
                }
            }
            while (flip_i < cap.flips.size()) run_flip(cap.flips[flip_i++]);
            if (reg_mismatch) {
                std::printf("NOTE iteration %d: register state differed from the capture at %llu event starts\n", it,
                            (unsigned long long)reg_mismatch);
            }
            iter_ms.push_back(it_gpu);
            std::printf("iteration %d: gpu_ms=%.2f over %zu flips\n", it, it_gpu, cap.flips.size());
        }
        double steady = 0.0;
        size_t steady_n = 0;
        for (int it = (o.iterations > 1 ? 1 : 0); it < o.iterations; ++it)
            for (double v : flip_ms[it]) {
                steady += v;
                ++steady_n;
            }
        std::printf("RESULT iterations=%d flips=%zu events=%zu mismatches=%llu first_iteration_ms=%.2f "
                    "steady_ms_per_flip=%.2f\n", o.iterations, cap.flips.size(), cap.events.size(),
                    (unsigned long long)mismatches, iter_ms[0], steady_n ? steady / double(steady_n) : 0.0);
        return mismatches ? 1 : 0;
    }
}
