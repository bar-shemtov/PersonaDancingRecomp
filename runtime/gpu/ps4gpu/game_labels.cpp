// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: the port's labels on the game's screens (game_labels.h).
//
// QUIT in the main menu. The game's item names (DANCING! ... SYSTEM) are pictures in the game data and
// there is none for QUIT, so the port draws its own letters in the same manner: heavy, wide capitals with
// a dark outline, lavender grey when not selected and twice the size, white with orange and cyan parts,
// when selected. The colours were measured from window captures of the main menu. Original shapes drawn
// with ImGui's draw list; nothing is loaded from the game.
#include "game_labels.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <ctime>

#include <imgui.h>

#include "ps4gpu.h"

namespace {

std::atomic<uint64_t> g_quit_stamp_us{0}; // last report, NowUs clock (0: never)
std::atomic<int> g_quit_selected{0};
std::atomic<float> g_quit_x{0.f}, g_quit_top{0.f};
std::atomic<int> g_quit_alpha{255};
float g_draw_alpha = 1.f; // present thread: opacity of the label being drawn
uint64_t g_select_change_us = 0; // present thread: when the drawn selection last changed
int g_drawn_selected = -1;

constexpr uint64_t kFreshUs = 100000; // the game draws the menu every frame; hidden soon after it stops

uint64_t NowUsLocal() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000u + static_cast<uint64_t>(ts.tv_nsec) / 1000u;
}

ImU32 Rgb(unsigned rgb) {
    return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, static_cast<int>(g_draw_alpha * 255.f));
}

// Measured from the game's labels.
constexpr unsigned kIdleFill = 0x8992b7, kIdleEdge = 0x222c51;
constexpr unsigned kWhite = 0xffffff, kSelectedEdge = 0x323232, kOrange = 0xffaf00, kCyan = 0x11f0de,
                   kBlue = 0x1fbdde, kPink = 0xf30085;

// One stroke of a letter in em units (cap height 1, y down), with its fill colour when selected.
struct Stroke {
    enum Kind { Line, Ring, Arc } kind;
    float x0, y0, x1, y1; // Line: end points; Ring/Arc: centre (x0, y0) and radii (x1, y1)
    float a0, a1;         // Arc: angles
    unsigned selected_fill;
};

constexpr float kStem = 0.34f; // stroke width in em

// Q U I T, each letter's strokes with its advance.
struct Letter {
    float advance;
    Stroke strokes[3];
    int count;
};

constexpr float kHalf = kStem * 0.5f;
const Letter kQuit[] = {
    // Q: an oval ring and a tail through its lower right.
    {1.34f,
     {{Stroke::Ring, 0.64f, 0.5f, 0.64f - kHalf, 0.5f - kHalf, 0.f, 0.f, kWhite},
      {Stroke::Line, 0.80f, 0.70f, 1.30f, 1.04f, 0.f, 0.f, kOrange}},
     2},
    // U: the left stem, then the bowl and the right stem.
    {1.24f,
     {{Stroke::Line, kHalf, 0.f, kHalf, 0.56f, 0.f, 0.f, kCyan},
      {Stroke::Arc, 0.58f, 0.56f, 0.58f - kHalf, 0.44f - kHalf, 0.f, 3.14159265f, kWhite},
      {Stroke::Line, 1.16f - kHalf, 0.f, 1.16f - kHalf, 0.56f, 0.f, 0.f, kWhite}},
     3},
    // I
    {0.42f, {{Stroke::Line, kHalf, 0.f, kHalf, 1.f, 0.f, 0.f, kOrange}}, 1},
    // T: the bar, then the stem.
    {1.10f,
     {{Stroke::Line, 0.f, kHalf, 1.10f, kHalf, 0.f, 0.f, kWhite},
      {Stroke::Line, 0.55f, kHalf, 0.55f, 1.f, 0.f, 0.f, kBlue}},
     2},
};

// The strokes of the word at (x, y) (top left of the capitals) with cap height h. grow widens every
// stroke and extends the ends of lines, for the outline.
void DrawWord(ImDrawList* dl, float x, float y, float h, float grow, bool outline, bool selected, ImU32 idle) {
    float pen = x;
    for (const Letter& letter : kQuit) {
        for (int i = 0; i < letter.count; ++i) {
            const Stroke& s = letter.strokes[i];
            const ImU32 col = outline ? idle : (selected ? Rgb(s.selected_fill) : idle);
            const float width = kStem * h + 2.f * grow;
            auto at = [&](float ex, float ey) { return ImVec2(pen + ex * h, y + ey * h); };
            switch (s.kind) {
            case Stroke::Line: {
                ImVec2 a = at(s.x0, s.y0), b = at(s.x1, s.y1);
                const float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
                if (grow > 0.f && len > 0.f) {
                    a = ImVec2(a.x - dx / len * grow, a.y - dy / len * grow);
                    b = ImVec2(b.x + dx / len * grow, b.y + dy / len * grow);
                }
                dl->AddLine(a, b, col, width);
                break;
            }
            case Stroke::Ring:
                dl->AddEllipse(at(s.x0, s.y0), ImVec2(s.x1 * h, s.y1 * h), col, 0.f, 48, width);
                break;
            case Stroke::Arc:
                dl->PathClear();
                dl->PathEllipticalArcTo(at(s.x0, s.y0), ImVec2(s.x1 * h, s.y1 * h), 0.f, s.a0, s.a1, 24);
                dl->PathStroke(col, ImDrawFlags_None, width);
                break;
            }
        }
        pen += (letter.advance + 0.08f) * h;
    }
}

// A word with its outline: every outline stroke first, so the outline only shows around the union.
void DrawLabel(ImDrawList* dl, float x, float y, float h, float edge, bool selected) {
    DrawWord(dl, x, y, h, edge, true, selected, Rgb(selected ? kSelectedEdge : kIdleEdge));
    DrawWord(dl, x, y, h, 0.f, false, selected, Rgb(kIdleFill));
    if (selected) {
        // A pink corner on the T's bar, like the coloured cuts of the game's selected labels.
        float pen = x;
        for (int i = 0; i < 3; ++i) pen += (kQuit[i].advance + 0.08f) * h;
        dl->AddTriangleFilled(ImVec2(pen, y), ImVec2(pen + 0.34f * h, y), ImVec2(pen, y + kStem * h), Rgb(kPink));
    }
}

// Help line at the bottom left, where the game shows its own (pictures, none for QUIT): white with a
// dark edge.
void DrawHelp(ImDrawList* dl, float x, float y, float scale) {
    ImFont* font = ImGui::GetFont();
    const char* text = "Quit the game.";
    const float size = 17.f * scale;
    const ImVec2 p(std::floor(x + 20.f * scale), std::floor(y + 512.f * scale));
    const float e = std::max(1.f, 1.6f * scale);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx || dy) dl->AddText(font, size, ImVec2(p.x + dx * e, p.y + dy * e), Rgb(kSelectedEdge), text);
        }
    }
    dl->AddText(font, size, p, Rgb(kWhite), text);
    dl->AddText(font, size, ImVec2(p.x + 0.6f * scale, p.y), Rgb(kWhite), text); // bold
}

} // namespace

extern "C" void ps4gpu_set_main_menu_quit(int selected, float x_offset, float row_top, int alpha) {
    g_quit_alpha = std::clamp(alpha, 0, 255);
    g_quit_selected = selected ? 1 : 0;
    g_quit_x = x_offset;
    g_quit_top = row_top;
    g_quit_stamp_us = NowUsLocal();
}

namespace Ps4Gpu::GameLabels {

bool Wanted(uint64_t now) {
    (void)now;
    const uint64_t at = g_quit_stamp_us.load();
    return at != 0 && NowUsLocal() - at < kFreshUs;
}

void Draw(ImDrawList* dl, float x, float y, float scale, uint64_t now) {
    if (!Wanted(now)) {
        g_drawn_selected = -1;
        return;
    }
    const uint64_t t = NowUsLocal();
    const int selected = g_quit_selected.load();
    if (selected != g_drawn_selected) {
        g_select_change_us = g_drawn_selected < 0 ? 0 : t; // no growth when the menu appears
        g_drawn_selected = selected;
    }
    // The selected label grows to twice the height over 120 ms (ease out).
    float k = g_select_change_us ? std::min(1.f, static_cast<float>(t - g_select_change_us) / 120000.f) : 1.f;
    k = 1.f - (1.f - k) * (1.f - k);
    const float grown = selected ? k : 1.f - k;
    // Layout units: a row is 46 high, the selected row 93 (ps4_p3d_menu_mouse.c main_menu_hit).
    const float cap = 26.f + 26.f * grown;
    const float edge = (3.f + 1.5f * grown) * scale;
    g_draw_alpha = static_cast<float>(g_quit_alpha.load()) / 255.f;
    if (g_draw_alpha <= 0.f) return;
    const float lx = 9.f + g_quit_x.load(), ly = g_quit_top.load() + 10.f + 4.f * grown;
    DrawLabel(dl, x + lx * scale, y + ly * scale, cap * scale, edge, selected != 0);
    if (selected) DrawHelp(dl, x, y, scale);
}

} // namespace Ps4Gpu::GameLabels
