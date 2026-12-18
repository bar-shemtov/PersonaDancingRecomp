// SPDX-License-Identifier: GPL-2.0-or-later
// Unit test for the PS4_PERF_OVERLAY statistics and rasterizer (ps4gpu/perf_overlay.h):
// synthetic present timestamps with hand-computed rates, text layout, channel order, and the
// pixels of a known glyph. No GPU and no game data.
#include <chrono>
#include <cstdio>
#include <vector>
#include "perf_overlay.h"

using Ps4Gpu::PerfOverlay;

namespace {
int g_fail = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);                             \
            ++g_fail;                                                                              \
        }                                                                                          \
    } while (0)

using Ms = std::chrono::duration<double, std::milli>;

PerfOverlay::Clock::time_point At(double ms) {
    return PerfOverlay::Clock::time_point{} +
           std::chrono::duration_cast<PerfOverlay::Clock::duration>(Ms{ms});
}

constexpr uint8_t Lit = PS4_UI_WHITE & 255; // the blue byte (green is as bright for white)
constexpr uint8_t Dark = PS4_UI_INK & 255;

const uint8_t* Pixel(const std::vector<uint8_t>& pixels, uint32_t width, uint32_t x, uint32_t y) {
    return pixels.data() + (y * width + x) * 4;
}
} // namespace

int main() {
    {
        PerfOverlay overlay;
        CHECK(overlay.Line(0) == "FPS  --.-");
        // 60 Hz: 30 intervals of 50/3 ms reach 0.5 s exactly.
        for (int i = 0; i <= 30; ++i) {
            overlay.OnPresent(At(i * 50.0 / 3.0));
        }
        CHECK(overlay.Line(0) == "FPS  60.0");
        CHECK(overlay.Line(1) == "FT 16.7 MAX  16.7");
        // Next window: 14 intervals of 25 ms and one of 150 ms = 500 ms, 15 presents.
        double t = 500.0;
        for (int i = 0; i < 14; ++i) {
            t += 25.0;
            overlay.OnPresent(At(t));
        }
        CHECK(overlay.Line(0) == "FPS  60.0"); // not refreshed before 0.5 s
        t += 150.0;
        overlay.OnPresent(At(t));
        CHECK(overlay.Line(0) == "FPS  30.0");
        CHECK(overlay.Line(1) == "FT 33.3 MAX 150.0");
    }
    {
        PerfOverlay overlay;
        overlay.SetStats(1234.0, 0.8, 7.3);
        CHECK(overlay.Line(0) == "FPS 999.9");
        CHECK(overlay.Line(1) == "FT  0.8 MAX   7.3");
        overlay.SetStats(1.0, 250.0, 5000.0);
        CHECK(overlay.Line(1) == "FT 99.9 MAX 999.9"); // clamped to the panel width
        CHECK(overlay.Line(0).size() <= PerfOverlay::Columns);
        CHECK(overlay.Line(1).size() <= PerfOverlay::Columns);
    }
    {
        // Glyph table: every character the overlay prints has pixels; unknown ones are blank.
        for (char c : std::string("0123456789.-FPSTMAX")) {
            const uint8_t* glyph = PerfOverlay::Glyph(c);
            int lit = 0;
            for (int row = 0; row < 7; ++row) {
                lit += glyph[row] != 0;
            }
            CHECK(lit > 0);
        }
        const uint8_t* blank = PerfOverlay::Glyph('?');
        for (int row = 0; row < 7; ++row) {
            CHECK(blank[row] == 0);
        }
    }
    {
        PerfOverlay overlay;
        overlay.SetStats(60.0, 16.7, 18.0);
        const uint32_t s = PerfOverlay::Scale;
        const uint32_t w = PerfOverlay::Width(s), h = PerfOverlay::Height(s);
        std::vector<uint8_t> bgra(w * h * 4, 0xAA);
        std::vector<uint8_t> rgba(bgra.size(), 0xAA);
        overlay.Render(bgra.data(), true, s);
        overlay.Render(rgba.data(), false, s);
        // Every pixel written and opaque.
        bool opaque = true;
        for (size_t i = 3; i < bgra.size(); i += 4) {
            opaque &= bgra[i] == 255 && rgba[i] == 255;
        }
        CHECK(opaque);
        // 'F' top row is 0x1F: the first glyph row is lit across 5 columns, column 6 is the gap.
        const uint32_t m = PerfOverlay::Margin(s);
        CHECK(Pixel(bgra, w, m, m)[0] == Lit && Pixel(bgra, w, m + 4 * s + 1, m + 1)[1] == Lit);
        CHECK(Pixel(bgra, w, m + 5 * s, m)[0] == Dark);
        // 'F' second row 0x10: only the left column is lit.
        CHECK(Pixel(bgra, w, m, m + s)[0] == Lit && Pixel(bgra, w, m + s, m + s)[0] == Dark);
        // Corner background; channel order differs only in R/B, and these colors are gray.
        CHECK(Pixel(bgra, w, 0, 0)[0] == Dark && Pixel(rgba, w, 0, 0)[2] == Dark);
        // Last row of the panel is background (glyphs stay inside the margins).
        CHECK(Pixel(bgra, w, w - 1, h - 1)[0] == Dark);
    }
    {
        // Scale for the display: unknown (macOS) keeps the unscaled 2 px glyphs; iPhone 3x gets 5 px,
        // about 12 pt tall; 2x gets 3 px. Clamped to the buffer's maximum.
        CHECK(PerfOverlay::ScaleFor(0.f) == 2);
        CHECK(PerfOverlay::ScaleFor(-1.f) == 2);
        CHECK(PerfOverlay::ScaleFor(1.f) == 2);
        CHECK(PerfOverlay::ScaleFor(2.f) == 3);
        CHECK(PerfOverlay::ScaleFor(3.f) == 5);
        CHECK(PerfOverlay::ScaleFor(100.f) == PerfOverlay::MaxScale);
        CHECK(PerfOverlay::Width(PerfOverlay::MaxScale) >= PerfOverlay::Width(5));
        CHECK(PerfOverlay::Height(PerfOverlay::MaxScale) >= PerfOverlay::Height(5));
        // The 3x glyph is 7 rows of 5 px: 35 device pixels, 11.7 pt at 3x.
        CHECK(7 * PerfOverlay::ScaleFor(3.f) == 35);
        // Scale 5 renders the 'F' glyph into a 5 px block grid at the margin.
        PerfOverlay overlay;
        overlay.SetStats(60.0, 16.7, 18.0);
        const uint32_t s = PerfOverlay::ScaleFor(3.f);
        const uint32_t w = PerfOverlay::Width(s), h = PerfOverlay::Height(s);
        std::vector<uint8_t> bgra(w * h * 4, 0xAA);
        overlay.Render(bgra.data(), true, s);
        const uint32_t m = PerfOverlay::Margin(s);
        CHECK(Pixel(bgra, w, m, m)[0] == Lit && Pixel(bgra, w, m + s - 1, m + s - 1)[0] == Lit);
        CHECK(Pixel(bgra, w, m + 5 * s, m)[0] == Dark);
        CHECK(Pixel(bgra, w, w - 1, h - 1)[0] == Dark);
    }
    if (g_fail) {
        std::printf("perf_overlay_test: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("perf_overlay_test: all checks passed\n");
    return 0;
}
