// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: drawing primitives of the in-game settings menu (docs/dev/ui-design.md, "In-game settings
// menu"): outlined heavy text, the button glyphs of the prompt bar, sparkles, confetti, the dotted ring,
// switches, arrow buttons and name tags. Original shapes drawn with ImGui draw lists in pixels; no game
// images or fonts. Colours come from ui_theme.h.
#pragma once

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "ui_theme.h"

namespace ps4gpu_draw {

// Whose look the settings menu has: Persona 5's, or Persona 3's. Set before a frame is drawn.
inline bool g_p5 = false;

// The colour of Persona 5's look that has the same part as a colour of Persona 3's.
inline unsigned Tone(unsigned rgb) {
    if (!g_p5) {
        return rgb;
    }
    switch (rgb) {
    case PS4_UI_NIGHT:
    case PS4_UI_PANEL:
    case PS4_UI_INK:
        return PS4_UI_P5_BLACK;
    case PS4_UI_DEEP:
        return PS4_UI_P5_DEEP;
    case PS4_UI_ROW:
        return PS4_UI_P5_RED;
    case PS4_UI_ORANGE:
        return PS4_UI_P5_CYAN;
    case PS4_UI_PAPER:
        return PS4_UI_WHITE;
    default:
        return rgb;
    }
}

inline ImU32 Col(unsigned rgb, float alpha = 1.f) {
    rgb = Tone(rgb);
    const int a = static_cast<int>(std::clamp(alpha, 0.f, 1.f) * 255.f + 0.5f);
    return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, a);
}

// A colour as it is in both looks: what belongs to one of the games.
inline ImU32 Raw(unsigned rgb, float alpha = 1.f) {
    const int a = static_cast<int>(std::clamp(alpha, 0.f, 1.f) * 255.f + 0.5f);
    return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, a);
}

inline float EaseOut(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return 1.f - (1.f - t) * (1.f - t) * (1.f - t);
}

inline ImVec2 TextSize(ImFont* font, float size, const char* text, const char* end = nullptr) {
    return font->CalcTextSizeA(size, FLT_MAX, 0.f, text, end);
}

// Text at pos (top-left, pixels). outline > 0 draws a hard INK edge of that width around it (the game's
// white captions); bold thickens the strokes by drawing again slightly to the right.
inline void Text(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 color, const char* text,
                 float outline = 0.f, ImU32 outline_color = 0, bool bold = false, const char* end = nullptr) {
    pos = ImVec2(std::floor(pos.x), std::floor(pos.y));
    const float bold_dx = bold ? std::max(0.6f, size * 0.035f) : 0.f;
    if (outline > 0.f) {
        const int steps = outline > 2.5f ? 16 : 8;
        for (int i = 0; i < steps; ++i) {
            const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(steps);
            const ImVec2 p(pos.x + std::cos(a) * outline, pos.y + std::sin(a) * outline);
            dl->AddText(font, size, p, outline_color, text, end);
            if (bold) {
                dl->AddText(font, size, ImVec2(p.x + bold_dx, p.y), outline_color, text, end);
            }
        }
    }
    dl->AddText(font, size, pos, color, text, end);
    if (bold) {
        dl->AddText(font, size, ImVec2(pos.x + bold_dx * 0.5f, pos.y), color, text, end);
        dl->AddText(font, size, ImVec2(pos.x + bold_dx, pos.y), color, text, end);
    }
}

// Text fitted into max_width: shortened with an ellipsis at the end when it does not fit.
inline void TextFit(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 color, const char* text,
                    float max_width, bool bold = false) {
    const float extra = bold ? std::max(0.6f, size * 0.035f) : 0.f;
    if (TextSize(font, size, text).x + extra <= max_width) {
        Text(dl, font, size, pos, color, text, 0.f, 0, bold);
        return;
    }
    const float dots = TextSize(font, size, "...").x;
    const char* end = text + std::strlen(text);
    while (end > text && TextSize(font, size, text, end).x + dots + extra > max_width) {
        --end;
        while (end > text && (static_cast<unsigned char>(*end) & 0xC0) == 0x80) {
            --end; // keep UTF-8 sequences whole
        }
    }
    Text(dl, font, size, pos, color, text, 0.f, 0, bold, end);
    const float w = TextSize(font, size, text, end).x + extra;
    dl->AddText(font, size, ImVec2(std::floor(pos.x + w), std::floor(pos.y)), color, "...");
}

// A four-point sparkle (two thin diamonds) of radius r.
inline void Sparkle(ImDrawList* dl, ImVec2 c, float r, ImU32 color) {
    const float t = r * 0.22f;
    dl->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + t, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - t, c.y), color);
    dl->AddQuadFilled(ImVec2(c.x - r, c.y), ImVec2(c.x, c.y - t), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + t), color);
}

// A ring of short dashes (the game's dotted white circles), thickness in pixels.
inline void DottedRing(ImDrawList* dl, ImVec2 c, float r, float dash, float gap, float thickness, ImU32 color,
                       float a_min = 0.f, float a_max = 6.2831853f) {
    if (r <= 1.f) {
        return;
    }
    const float step = (dash + gap) / r;
    const float span = dash / r;
    for (float a = a_min; a < a_max; a += step) {
        dl->PathArcTo(c, r, a, a + span, 4);
        dl->PathStroke(color, ImDrawFlags_None, thickness);
    }
}

// The leftmost x of a circle at height y (the arc that clips the list rows); +inf outside the circle.
inline float CircleLeftX(ImVec2 c, float r, float y) {
    const float dy = y - c.y;
    if (std::fabs(dy) >= r) {
        return 1e30f;
    }
    return c.x - std::sqrt(r * r - dy * dy);
}

// A band from the circle's arc to x1 between y0 and y1 (the list rows and the focus band).
inline void ArcBand(ImDrawList* dl, ImVec2 c, float r, float y0, float y1, float x1, ImU32 color, float inset = 0.f) {
    constexpr int N = 8;
    ImVec2 pts[N + 2];
    int n = 0;
    for (int i = 0; i < N; ++i) {
        const float y = y0 + (y1 - y0) * static_cast<float>(i) / static_cast<float>(N - 1);
        const float x = CircleLeftX(c, r, y);
        if (x > 1e29f) {
            continue;
        }
        pts[n++] = ImVec2(x + inset, y);
    }
    if (n < 2) {
        return;
    }
    pts[n++] = ImVec2(x1, y1);
    pts[n++] = ImVec2(x1, y0);
    dl->AddConvexPolyFilled(pts, n, color);
}

// A box whose edges do not meet at right angles, as in Persona 5's menus; lean in pixels.
inline void CrookedBox(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float lean, ImU32 fill) {
    dl->AddQuadFilled(ImVec2(p0.x + lean, p0.y), ImVec2(p1.x, p0.y + lean * 0.5f), ImVec2(p1.x - lean * 1.2f, p1.y),
                      ImVec2(p0.x, p1.y - lean * 0.6f), fill);
}

// A box: rounded, or crooked in Persona 5's look.
inline void Box(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 fill, float round) {
    if (g_p5) {
        CrookedBox(dl, p0, p1, (p1.y - p0.y) * 0.12f, fill);
    } else {
        dl->AddRectFilled(p0, p1, fill, round);
    }
}

// The outline of a five-pointed star.
inline void Star(ImDrawList* dl, ImVec2 c, float r, float turn, ImU32 color, float thickness) {
    for (int i = 0; i < 10; ++i) {
        const float a = turn - 1.5707963f + 0.62831853f * static_cast<float>(i), k = i % 2 == 0 ? r : r * 0.46f;
        dl->PathLineTo(ImVec2(c.x + std::cos(a) * k, c.y + std::sin(a) * k));
    }
    dl->PathStroke(color, ImDrawFlags_Closed, thickness);
}

// Words cut from a newspaper, one box for each letter: Persona 5's headings. pos is the top left corner of the
// letters; returns the width.
inline float CutLetters(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, const char* text, float alpha = 1.f) {
    static constexpr float drops[] = {0.f, -0.06f, 0.04f, -0.03f}, grow[] = {0.f, 0.08f, 0.02f, 0.06f, 0.f};
    const float x0 = pos.x;
    int i = 0;
    for (const char* c = text; *c; ++c) {
        if (*c == ' ') {
            pos.x += size * 0.24f;
            continue;
        }
        const char letter[2] = {*c, 0};
        const bool dark = i % 3 == 1;
        const float w = TextSize(font, size, letter).x + size * 0.16f, y = pos.y + size * drops[i % 4], more = size * grow[i % 5];
        CrookedBox(dl, ImVec2(pos.x, y + size * 0.06f - more), ImVec2(pos.x + w, y + size * 1.02f + more),
                   size * (i % 2 == 0 ? 0.1f : -0.08f), Raw(dark ? PS4_UI_P5_BLACK : PS4_UI_WHITE, alpha));
        Text(dl, font, size, ImVec2(pos.x + size * 0.08f, y), Raw(dark ? PS4_UI_WHITE : PS4_UI_P5_BLACK, alpha), letter);
        pos.x += w + size * 0.05f;
        ++i;
    }
    return pos.x - x0;
}

// The marks of the three games, r = half the height: 3 on a ringed blue disc, 5 on crooked black paper, 4 on a yellow
// screen. on = false: the game is not there.
inline void GameMark(ImDrawList* dl, ImFont* font, ImVec2 c, float r, int number, bool on, float alpha = 1.f) {
    const float a = alpha * (on ? 1.f : 0.45f);
    unsigned ink = PS4_UI_WHITE;
    if (number == 3) {
        dl->AddCircleFilled(c, r, Raw(PS4_UI_WHITE, a), 32);
        dl->AddCircleFilled(c, r * 0.86f, Raw(PS4_UI_ROW, a), 32);
    } else if (number == 5) {
        CrookedBox(dl, ImVec2(c.x - r * 0.98f, c.y - r), ImVec2(c.x + r * 0.98f, c.y + r), r * 0.22f, Raw(PS4_UI_WHITE, a));
        CrookedBox(dl, ImVec2(c.x - r * 0.8f, c.y - r * 0.82f), ImVec2(c.x + r * 0.8f, c.y + r * 0.82f), r * 0.2f, Raw(PS4_UI_P5_BLACK, a));
    } else {
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r * 0.9f), ImVec2(c.x + r, c.y + r * 0.9f), Raw(PS4_UI_P5_BLACK, a), r * 0.45f);
        dl->AddRectFilled(ImVec2(c.x - r * 0.86f, c.y - r * 0.76f), ImVec2(c.x + r * 0.86f, c.y + r * 0.76f), Raw(PS4_UI_P4_YELLOW, a), r * 0.34f);
        ink = PS4_UI_P5_BLACK;
    }
    const char text[2] = {static_cast<char>('0' + number), 0};
    const float size = r * 1.7f;
    const ImVec2 t = TextSize(font, size, text);
    Text(dl, font, size, ImVec2(c.x - t.x * 0.5f, c.y - size * 0.54f), Raw(ink, a), text);
}

// A slanted name tag (parallelogram leaning right) holding text, the open page tab and dialog titles.
inline void NameTag(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 fill) {
    if (g_p5) {
        CrookedBox(dl, p0, p1, (p1.y - p0.y) * 0.16f, fill);
        return;
    }
    const float lean = (p1.y - p0.y) * static_cast<float>(PS4_UI_SLANT);
    dl->AddQuadFilled(ImVec2(p0.x + lean, p0.y), ImVec2(p1.x + lean, p0.y), ImVec2(p1.x - lean, p1.y),
                      ImVec2(p0.x - lean, p1.y), fill);
}

// Buttons drawn by Glyph.
enum class Button { Cross, Circle, Square, Triangle, L1, R1, L2, R2, Options, DpadLR, DpadUD, Dpad, L3R3 };
// Glyph styles: the DualShock 4 symbols or the letters of an Xbox-style controller.
enum class GlyphStyle { PlayStation, Xbox };

// Width of a glyph of height h (pixels).
inline float GlyphWidth(Button b, float h) {
    switch (b) {
    case Button::L1:
    case Button::R1:
    case Button::L2:
    case Button::R2:
        return h * 1.45f;
    case Button::Options:
        return h * 1.6f;
    case Button::L3R3:
        return h * 2.4f;
    default:
        return h;
    }
}

inline const char* ShoulderLabel(Button b, GlyphStyle style) {
    const bool x = style == GlyphStyle::Xbox;
    switch (b) {
    case Button::L1:
        return x ? "LB" : "L1";
    case Button::R1:
        return x ? "RB" : "R1";
    case Button::L2:
        return x ? "LT" : "L2";
    case Button::R2:
        return x ? "RT" : "R2";
    case Button::Options:
        return x ? "MENU" : "OPTIONS";
    case Button::L3R3:
        return x ? "LS+RS" : "L3+R3";
    default:
        return "";
    }
}

// A controller button at p (top-left), height h: an INK plate with a light rim and the symbol in its own
// colour (or a letter for Xbox style), a named pill for shoulders, a plus shape for the d-pad.
inline void Glyph(ImDrawList* dl, ImFont* font, ImVec2 p, float h, Button b, GlyphStyle style) {
    const ImU32 ink = Col(PS4_UI_INK), rim = Col(PS4_UI_WHITE, 0.92f);
    const float w = GlyphWidth(b, h);
    const ImVec2 c(p.x + w * 0.5f, p.y + h * 0.5f);
    const float edge = std::max(1.f, h * 0.07f);
    switch (b) {
    case Button::Cross:
    case Button::Circle:
    case Button::Square:
    case Button::Triangle: {
        const float r = h * 0.5f;
        dl->AddCircleFilled(c, r, rim, 32);
        dl->AddCircleFilled(c, r - edge, ink, 32);
        const float s = r * 0.48f, t = std::max(1.2f, h * 0.085f);
        if (style == GlyphStyle::Xbox) {
            const char* letter = b == Button::Cross ? "A" : b == Button::Circle ? "B" : b == Button::Square ? "X" : "Y";
            const unsigned color = b == Button::Cross    ? PS4_UI_TRIANGLE
                                   : b == Button::Circle ? PS4_UI_CIRCLE
                                   : b == Button::Square ? PS4_UI_CROSS
                                                         : PS4_UI_YELLOW;
            const float size = h * 0.72f;
            const ImVec2 ts = TextSize(font, size, letter);
            Text(dl, font, size, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), Col(color), letter, 0.f, 0, true);
            break;
        }
        if (b == Button::Cross) {
            dl->AddLine(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), Col(PS4_UI_CROSS), t);
            dl->AddLine(ImVec2(c.x - s, c.y + s), ImVec2(c.x + s, c.y - s), Col(PS4_UI_CROSS), t);
        } else if (b == Button::Circle) {
            dl->AddCircle(c, s * 1.05f, Col(PS4_UI_CIRCLE), 24, t);
        } else if (b == Button::Square) {
            dl->AddRect(ImVec2(c.x - s * 0.92f, c.y - s * 0.92f), ImVec2(c.x + s * 0.92f, c.y + s * 0.92f),
                        Col(PS4_UI_SQUARE), 0.f, 0, t);
        } else {
            const float k = s * 1.12f;
            dl->AddTriangle(ImVec2(c.x, c.y - k), ImVec2(c.x + k * 0.95f, c.y + k * 0.68f),
                            ImVec2(c.x - k * 0.95f, c.y + k * 0.68f), Col(PS4_UI_TRIANGLE), t);
        }
        break;
    }
    case Button::Dpad:
    case Button::DpadLR:
    case Button::DpadUD: {
        // A plus: light outline, INK arms; the arms the prompt uses are white.
        const float arm = h * 0.36f, half = h * 0.5f;
        auto plus = [&](float grow, ImU32 col) {
            dl->AddRectFilled(ImVec2(c.x - arm * 0.5f - grow, c.y - half - grow),
                              ImVec2(c.x + arm * 0.5f + grow, c.y + half + grow), col, h * 0.08f);
            dl->AddRectFilled(ImVec2(c.x - half - grow, c.y - arm * 0.5f - grow),
                              ImVec2(c.x + half + grow, c.y + arm * 0.5f + grow), col, h * 0.08f);
        };
        plus(0.f, rim);
        plus(-edge, ink);
        const ImU32 lit = Col(PS4_UI_WHITE);
        const float m = arm * 0.5f - edge * 0.5f;
        if (b != Button::DpadUD) {
            dl->AddTriangleFilled(ImVec2(c.x - half + edge * 2.f, c.y), ImVec2(c.x - m, c.y - m * 0.9f),
                                  ImVec2(c.x - m, c.y + m * 0.9f), lit);
            dl->AddTriangleFilled(ImVec2(c.x + half - edge * 2.f, c.y), ImVec2(c.x + m, c.y + m * 0.9f),
                                  ImVec2(c.x + m, c.y - m * 0.9f), lit);
        }
        if (b != Button::DpadLR) {
            dl->AddTriangleFilled(ImVec2(c.x, c.y - half + edge * 2.f), ImVec2(c.x + m * 0.9f, c.y - m),
                                  ImVec2(c.x - m * 0.9f, c.y - m), lit);
            dl->AddTriangleFilled(ImVec2(c.x, c.y + half - edge * 2.f), ImVec2(c.x - m * 0.9f, c.y + m),
                                  ImVec2(c.x + m * 0.9f, c.y + m), lit);
        }
        break;
    }
    default: {
        const ImVec2 p1(p.x + w, p.y + h);
        const float round = h * (b == Button::L2 || b == Button::R2 ? 0.22f : 0.5f);
        dl->AddRectFilled(p, p1, rim, round);
        dl->AddRectFilled(ImVec2(p.x + edge, p.y + edge), ImVec2(p1.x - edge, p1.y - edge), ink, round);
        const char* label = ShoulderLabel(b, style);
        float size = h * 0.55f;
        ImVec2 ts = TextSize(font, size, label);
        if (ts.x > w - h * 0.4f) {
            size *= (w - h * 0.4f) / ts.x;
            ts = TextSize(font, size, label);
        }
        Text(dl, font, size, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), Col(PS4_UI_WHITE), label, 0.f, 0, true);
        break;
    }
    }
}

// Keyboard key cap: light plate, INK label; arrows are drawn as triangles ("<", ">", "^", "v").
inline float KeyCapWidth(ImFont* font, float h, const char* label) {
    if (label[0] && !label[1] && std::strchr("<>^v", label[0])) {
        return h;
    }
    return std::max(h, TextSize(font, h * 0.52f, label).x + h * 0.6f);
}

inline void KeyCap(ImDrawList* dl, ImFont* font, ImVec2 p, float h, const char* label) {
    const float w = KeyCapWidth(font, h, label);
    const ImVec2 p1(p.x + w, p.y + h);
    const float round = h * 0.2f;
    dl->AddRectFilled(ImVec2(p.x, p.y + h * 0.06f), ImVec2(p1.x, p1.y + h * 0.06f), Col(PS4_UI_INK, 0.8f), round);
    dl->AddRectFilled(p, p1, Col(PS4_UI_PAPER), round);
    dl->AddRect(p, p1, Col(PS4_UI_PAPER_LINE), round, 0, std::max(1.f, h * 0.05f));
    const ImVec2 c(p.x + w * 0.5f, p.y + h * 0.5f);
    if (label[0] && !label[1] && std::strchr("<>^v", label[0])) {
        const float k = h * 0.2f;
        const ImU32 ink = Col(PS4_UI_INK);
        switch (label[0]) {
        case '<':
            dl->AddTriangleFilled(ImVec2(c.x - k, c.y), ImVec2(c.x + k * 0.7f, c.y - k), ImVec2(c.x + k * 0.7f, c.y + k), ink);
            break;
        case '>':
            dl->AddTriangleFilled(ImVec2(c.x + k, c.y), ImVec2(c.x - k * 0.7f, c.y + k), ImVec2(c.x - k * 0.7f, c.y - k), ink);
            break;
        case '^':
            dl->AddTriangleFilled(ImVec2(c.x, c.y - k), ImVec2(c.x + k, c.y + k * 0.7f), ImVec2(c.x - k, c.y + k * 0.7f), ink);
            break;
        default:
            dl->AddTriangleFilled(ImVec2(c.x, c.y + k), ImVec2(c.x - k, c.y - k * 0.7f), ImVec2(c.x + k, c.y - k * 0.7f), ink);
            break;
        }
        return;
    }
    const float size = h * 0.52f;
    const ImVec2 ts = TextSize(font, size, label);
    Text(dl, font, size, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), Col(PS4_UI_INK), label, 0.f, 0, true);
}

// A round INK arrow button (the game's difficulty arrows), pointing left or right.
inline void ArrowButton(ImDrawList* dl, ImVec2 c, float r, bool right, bool enabled, bool selected_row) {
    const float a = enabled ? 1.f : 0.3f;
    dl->AddCircleFilled(c, r, Col(selected_row && !g_p5 ? PS4_UI_ROW : PS4_UI_INK, a), 24);
    if (g_p5) {
        dl->AddCircle(c, r, Col(PS4_UI_WHITE, a), 24, r * 0.12f);
    }
    const float k = r * 0.45f;
    const ImU32 white = Col(PS4_UI_WHITE, a);
    if (right) {
        dl->AddTriangleFilled(ImVec2(c.x + k, c.y), ImVec2(c.x - k * 0.6f, c.y + k), ImVec2(c.x - k * 0.6f, c.y - k), white);
    } else {
        dl->AddTriangleFilled(ImVec2(c.x - k, c.y), ImVec2(c.x + k * 0.6f, c.y - k), ImVec2(c.x + k * 0.6f, c.y + k), white);
    }
}

// A padlock: settings fixed by an environment variable.
inline void Lock(ImDrawList* dl, ImVec2 c, float h, ImU32 color) {
    const float w = h * 0.7f, t = std::max(1.f, h * 0.11f);
    dl->AddRectFilled(ImVec2(c.x - w * 0.5f, c.y - h * 0.05f), ImVec2(c.x + w * 0.5f, c.y + h * 0.5f), color, h * 0.08f);
    dl->PathArcTo(ImVec2(c.x, c.y - h * 0.05f), w * 0.32f, 3.14159f, 6.28318f, 12);
    dl->PathStroke(color, ImDrawFlags_None, t);
    dl->AddLine(ImVec2(c.x - w * 0.32f, c.y - h * 0.05f), ImVec2(c.x - w * 0.32f, c.y + h * 0.02f), color, t);
    dl->AddLine(ImVec2(c.x + w * 0.32f, c.y - h * 0.05f), ImVec2(c.x + w * 0.32f, c.y + h * 0.02f), color, t);
}

// A yellow warning mark (a binding conflict): a triangle with an INK "!".
inline void Warning(ImDrawList* dl, ImVec2 c, float h) {
    const float k = h * 0.5f;
    dl->AddTriangleFilled(ImVec2(c.x, c.y - k), ImVec2(c.x + k * 1.1f, c.y + k * 0.85f), ImVec2(c.x - k * 1.1f, c.y + k * 0.85f),
                          Col(PS4_UI_YELLOW));
    const float t = std::max(1.f, h * 0.12f);
    dl->AddLine(ImVec2(c.x, c.y - k * 0.35f), ImVec2(c.x, c.y + k * 0.3f), Col(PS4_UI_INK), t);
    dl->AddCircleFilled(ImVec2(c.x, c.y + k * 0.58f), t * 0.6f, Col(PS4_UI_INK), 8);
}

} // namespace ps4gpu_draw
