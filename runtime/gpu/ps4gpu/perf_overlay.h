// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: minimal performance overlay (project code). The presenter records each presentation and
// copies the rasterized panel into the top-left corner of the swapchain image, so it is visible
// without Apple's Metal HUD. Enabled with PS4_PERF_OVERLAY=1. It shows the present rate and the
// present-to-present interval (mean and maximum over a 0.5 s window); it does not measure GPU
// time (Apple's Metal HUD reports that). Header-only and free of Vulkan types so it is unit tested.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>

#include "ui_theme.h"

namespace Ps4Gpu {

class PerfOverlay {
public:
    using Clock = std::chrono::steady_clock;
    // Glyph scale in drawable pixels. Scale is the unscaled size (macOS, and any host that does not
    // report a pixels-per-point). iOS asks for a larger one so the text is about 12 pt tall.
    static constexpr uint32_t Scale = 2;
    static constexpr uint32_t MaxScale = 8;
    static constexpr uint32_t Columns = 17;
    static constexpr uint32_t Margin(uint32_t scale) { return 3 * scale; }
    static constexpr uint32_t CellWidth(uint32_t scale) { return 6 * scale; } // 5x7 glyph, 1 column gap
    static constexpr uint32_t LineHeight(uint32_t scale) { return 8 * scale; } // 7 rows, 1 row gap
    static constexpr uint32_t Width(uint32_t scale) {
        return Columns * CellWidth(scale) + 2 * Margin(scale);
    }
    static constexpr uint32_t Height(uint32_t scale) {
        return 2 * LineHeight(scale) + 2 * Margin(scale);
    }

    // Glyph scale for a display with the given drawable pixels per point (0: unknown, keep Scale).
    // 12 pt glyph height is 7 * scale pixels, so scale = 12 * ppp / 7 (3x iPhone: 5, 2x: 3).
    static uint32_t ScaleFor(float pixels_per_point) {
        if (!(pixels_per_point > 0.f)) {
            return Scale;
        }
        const float scaled = 12.f * pixels_per_point / 7.f;
        const uint32_t rounded = static_cast<uint32_t>(scaled + 0.5f);
        return std::clamp(rounded, Scale, MaxScale);
    }

    // Records one presentation. Statistics are refreshed every 0.5 s from the presents in that window.
    void OnPresent(Clock::time_point now) {
        if (has_last) {
            const double interval = std::chrono::duration<double, std::milli>(now - last).count();
            window_max_ms = std::max(window_max_ms, interval);
            ++window_intervals;
        } else {
            window_start = now;
        }
        has_last = true;
        last = now;
        const double elapsed = std::chrono::duration<double>(now - window_start).count();
        if (elapsed >= 0.5 && window_intervals > 0) {
            SetStats(window_intervals / elapsed, elapsed * 1000.0 / window_intervals, window_max_ms);
            window_start = now;
            window_intervals = 0;
            window_max_ms = 0.0;
        }
    }

    void SetStats(double fps, double mean_ms, double max_ms) {
        char text[32];
        std::snprintf(text, sizeof(text), "FPS %5.1f", std::min(fps, 999.9));
        lines[0] = text;
        std::snprintf(text, sizeof(text), "FT %4.1f MAX %5.1f", std::min(mean_ms, 99.9),
                      std::min(max_ms, 999.9));
        lines[1] = text;
    }

    const std::string& Line(int index) const {
        return lines[index];
    }

    // Writes Width(scale) x Height(scale) pixels, 4 bytes each, row pitch Width(scale) * 4: B,G,R,A
    // when bgra, otherwise R,G,B,A. Opaque dark panel with light text.
    void Render(uint8_t* pixels, bool bgra, uint32_t scale) const {
        const uint32_t width = Width(scale);
        const uint32_t height = Height(scale);
        const uint32_t margin = Margin(scale);
        for (uint32_t i = 0; i < width * height; ++i) {
            Put(pixels + i * 4, Background, bgra);
        }
        for (uint32_t line = 0; line < 2; ++line) {
            const uint32_t top = margin + line * LineHeight(scale);
            for (uint32_t column = 0; column < lines[line].size() && column < Columns; ++column) {
                const uint8_t* glyph = Glyph(lines[line][column]);
                const uint32_t left = margin + column * CellWidth(scale);
                for (uint32_t row = 0; row < 7; ++row) {
                    for (uint32_t bit = 0; bit < 5; ++bit) {
                        if (!(glyph[row] & (0x10u >> bit))) {
                            continue;
                        }
                        for (uint32_t dy = 0; dy < scale; ++dy) {
                            for (uint32_t dx = 0; dx < scale; ++dx) {
                                const uint32_t x = left + bit * scale + dx;
                                const uint32_t y = top + row * scale + dy;
                                Put(pixels + (y * width + x) * 4, Foreground, bgra);
                            }
                        }
                    }
                }
            }
        }
    }

    // 5x7 rows, bit 4 is the leftmost column. Characters outside the set render blank.
    static const uint8_t* Glyph(char c) {
        static constexpr uint8_t Digits[10][7] = {
            {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
            {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},
            {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
            {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
            {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
        };
        static constexpr uint8_t Blank[7] = {};
        static constexpr uint8_t Dot[7] = {0, 0, 0, 0, 0, 0x0C, 0x0C};
        static constexpr uint8_t Dash[7] = {0, 0, 0, 0x1F, 0, 0, 0};
        static constexpr uint8_t F[7] = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10};
        static constexpr uint8_t P[7] = {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10};
        static constexpr uint8_t S[7] = {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E};
        static constexpr uint8_t T[7] = {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04};
        static constexpr uint8_t M[7] = {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11};
        static constexpr uint8_t A[7] = {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
        static constexpr uint8_t X[7] = {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11};
        if (c >= '0' && c <= '9') {
            return Digits[c - '0'];
        }
        switch (c) {
        case '.': return Dot;
        case '-': return Dash;
        case 'F': return F;
        case 'P': return P;
        case 'S': return S;
        case 'T': return T;
        case 'M': return M;
        case 'A': return A;
        case 'X': return X;
        default: return Blank;
        }
    }

private:
    struct Rgb {
        uint8_t r, g, b;
    };
    // PS4_UI_INK and PS4_UI_WHITE (ui_theme.h, docs/dev/ui-design.md).
    static constexpr Rgb Background{PS4_UI_INK >> 16 & 255, PS4_UI_INK >> 8 & 255, PS4_UI_INK & 255};
    static constexpr Rgb Foreground{PS4_UI_WHITE >> 16 & 255, PS4_UI_WHITE >> 8 & 255, PS4_UI_WHITE & 255};

    static void Put(uint8_t* pixel, Rgb color, bool bgra) {
        pixel[0] = bgra ? color.b : color.r;
        pixel[1] = color.g;
        pixel[2] = bgra ? color.r : color.b;
        pixel[3] = 255;
    }

    std::string lines[2]{"FPS  --.-", "FT --.- MAX  --.-"};
    bool has_last{false};
    Clock::time_point last{};
    Clock::time_point window_start{};
    uint32_t window_intervals{0};
    double window_max_ms{0.0};
};

} // namespace Ps4Gpu
