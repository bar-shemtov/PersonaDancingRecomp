// SPDX-License-Identifier: GPL-2.0-only
//
// The project's look for the Linux launcher (docs/dev/ui-design.md), drawn with Dear ImGui: one window torn
// in two, Persona 3's blue discs and triangles beside Persona 5's red shards and stars. Colours and sizes come
// from runtime/gpu/ps4gpu/ui_theme.h; the shapes follow apps/macos-launcher/LauncherTheme.swift.
// Every shape is drawn in code; no images or other game files. Sizes are points.
#pragma once

#include <imgui.h>

#include <cfloat>
#include <cmath>
#include <string>
#include <vector>

#include "menu_theme.h"

namespace launcher_theme {

constexpr float kPi = 3.14159265f;

using ps4gpu_theme::Color;

// The type roles of ui-design.md; each is drawn in several sizes.
struct Fonts {
    ImFont* heavy = nullptr; // titles and buttons
    ImFont* bold = nullptr;  // text on the backdrop
    ImFont* body = nullptr;
    ImFont* mono = nullptr;
};
inline Fonts fonts;
constexpr float kTitle = 42.f, kBig = 24.f, kHeading = 17.f, kBody = 15.f, kCaption = 13.f;

// A colour of ui_theme.h with the current style alpha (disabled controls are faded).
inline ImU32 Col(unsigned rgb, float alpha = 1.f) { return ImGui::GetColorU32(Color(rgb, alpha)); }

inline std::string Upper(std::string text) {
    for (char& c : text) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return text;
}

// Whose style a part of the window has.
enum class Look { P3, P5 };
inline unsigned Accent(Look look) { return look == Look::P3 ? PS4_UI_ROW : PS4_UI_P5_RED; }
inline unsigned Plate(Look look) { return look == Look::P3 ? PS4_UI_ROW : PS4_UI_P5_BLACK; }
inline unsigned Shadow(Look look) { return look == Look::P3 ? PS4_UI_INK : PS4_UI_P5_BLACK; }

inline ImVec2 TextSize(ImFont* font, float size, const std::string& text, float wrap = 0.f) {
    return font->CalcTextSizeA(size, FLT_MAX, wrap, text.c_str());
}

// White with a hard drop shadow.
inline void ShadowText(ImDrawList* draw, ImFont* font, float size, ImVec2 pos, const std::string& text,
                       unsigned shadow = PS4_UI_INK, float offset = 2.f) {
    draw->AddText(font, size, ImVec2(pos.x + offset, pos.y + offset), Col(shadow), text.c_str());
    draw->AddText(font, size, pos, Col(PS4_UI_WHITE), text.c_str());
}

// Everything drawn since `first` (draw->VtxBuffer.Size) turned about `center`.
inline void Turn(ImDrawList* draw, int first, ImVec2 center, float degrees) {
    const float c = cosf(degrees * kPi / 180.f), s = sinf(degrees * kPi / 180.f);
    for (int i = first; i < draw->VtxBuffer.Size; ++i) {
        ImVec2& p = draw->VtxBuffer[i].pos;
        const float x = p.x - center.x, y = p.y - center.y;
        p = ImVec2(center.x + x * c - y * s, center.y + x * s + y * c);
    }
}

// MARK: - Backdrop

inline std::vector<ImVec2> Star(ImVec2 center, float radius, float turn = -0.12f) {
    std::vector<ImVec2> points;
    for (int i = 0; i < 10; ++i) {
        const float r = i % 2 == 0 ? radius : radius * 0.46f, a = turn - kPi / 2.f + i * kPi / 5.f;
        points.push_back(ImVec2(center.x + cosf(a) * r, center.y + sinf(a) * r));
    }
    return points;
}

// The tear between the halves: x at a height, both from 0 to 1.
constexpr ImVec2 kTear[] = {{0.560f, 0.f},   {0.545f, 0.14f}, {0.557f, 0.17f}, {0.527f, 0.38f}, {0.540f, 0.41f},
                            {0.497f, 0.63f}, {0.512f, 0.66f}, {0.477f, 0.86f}, {0.486f, 0.89f}, {0.470f, 1.f}};

inline void BackdropP3(ImDrawList* draw, ImVec2 size) {
    draw->AddRectFilledMultiColor(ImVec2(0, 0), size, Col(PS4_UI_DEEP), Col(PS4_UI_DEEP), Col(PS4_UI_SKY), Col(PS4_UI_SKY));
    // The song list's big disc with its dotted ring.
    const float radius = size.y * 0.60f;
    const ImVec2 center(size.x * 0.20f, size.y * 0.60f);
    draw->AddCircleFilled(center, radius, Col(PS4_UI_PANEL), 160);
    draw->AddCircle(center, radius, Col(PS4_UI_WHITE), 160, 4.f);
    const int dots = static_cast<int>(2.f * kPi * (radius + 13.f) / 12.f);
    for (int i = 0; i < dots; ++i) {
        const float angle = 2.f * kPi * i / dots;
        draw->AddCircleFilled(ImVec2(center.x + (radius + 13.f) * cosf(angle), center.y + (radius + 13.f) * sinf(angle)),
                              2.f, Col(PS4_UI_WHITE, 0.8f), 8);
    }
    // Triangles: a dense column at the edge, thinning out towards the disc.
    const unsigned tints[] = {PS4_UI_CYAN, PS4_UI_PURPLE, PS4_UI_CYAN, PS4_UI_PINK, PS4_UI_LIME, PS4_UI_YELLOW};
    const float side = 26.f, across = side * 0.86f;
    unsigned seed = 11;
    for (int row = -1; row < static_cast<int>(size.y / (side / 2.f)) + 1; ++row) {
        for (int column = 0; column < static_cast<int>(size.x * 0.6f / across); ++column) {
            seed = seed * 1103515245u + 12345u;
            const int dice = static_cast<int>((seed >> 16) % 100);
            const float x = column * across, y = row * side / 2.f;
            const bool inside = hypotf(x + side / 2.f - center.x, y + side / 2.f - center.y) < radius + 34.f;
            if (inside || dice > (y < size.y * 0.2f ? 34 : 16)) continue;
            const bool flip = ((row + column) & 1) == 0;
            const float left = flip ? x : x + across, tip = flip ? x + across : x;
            draw->AddTriangleFilled(ImVec2(left, y), ImVec2(tip, y + side / 2.f), ImVec2(left, y + side), Col(tints[dice % 6], 0.9f));
        }
    }
}

// Over the right half, from the tear on. No ornament reaches over the tear: Dear ImGui clips to boxes only.
inline void BackdropP5(ImDrawList* draw, ImVec2 size) {
    const auto p = [&](float x, float y) { return ImVec2(x * size.x, y * size.y); };
    // White paper under the red, torn a little differently.
    for (const bool paper : {true, false}) {
        int i = 0;
        for (const ImVec2& t : kTear) {
            const float inset = !paper ? 0.f : i++ % 2 == 0 ? 9.f : 17.f;
            draw->PathLineTo(ImVec2(t.x * size.x - inset, t.y * size.y));
        }
        draw->PathLineTo(size);
        draw->PathLineTo(ImVec2(size.x, 0.f));
        draw->PathFillConcave(Col(paper ? PS4_UI_WHITE : PS4_UI_P5_RED));
    }
    // Shards and thick black lines, like a broken window.
    const struct { unsigned tint; ImVec2 a, b, c; } shards[] = {
        {PS4_UI_P5_DEEP, p(0.565f, -0.02f), p(0.74f, -0.02f), p(0.60f, 0.30f)},
        {PS4_UI_P5_DEEP, p(1.02f, 0.36f), p(1.02f, 0.80f), p(0.90f, 0.58f)},
        {PS4_UI_P5_BLACK, p(0.48f, 1.02f), p(0.62f, 0.80f), p(0.78f, 1.02f)},
        {PS4_UI_P5_DEEP, p(0.84f, 1.02f), p(1.02f, 0.86f), p(1.02f, 1.02f)},
        {PS4_UI_P5_CYAN, p(0.955f, -0.02f), p(1.02f, -0.02f), p(1.02f, 0.12f)},
        {PS4_UI_YELLOW, p(0.955f, 1.02f), p(1.02f, 0.93f), p(1.02f, 1.02f)},
    };
    const ImVec2 corner[] = {p(0.80f, -0.02f), p(1.02f, -0.02f), p(1.02f, 0.30f)};
    draw->AddTriangleFilled(corner[0], corner[1], corner[2], Col(PS4_UI_P5_BLACK));
    for (const auto& s : shards) draw->AddTriangleFilled(s.a, s.b, s.c, Col(s.tint));
    const std::vector<ImVec2> lines[] = {{p(0.60f, -0.02f), p(0.72f, 0.36f), p(0.51f, 0.70f)},
                                         {p(0.72f, 0.36f), p(1.02f, 0.20f)},
                                         {p(0.72f, 0.36f), p(0.90f, 0.58f), p(0.84f, 1.02f)},
                                         {p(0.90f, 0.58f), p(1.02f, 0.62f)}};
    for (const auto& line : lines)
        draw->AddPolyline(line.data(), static_cast<int>(line.size()), Col(PS4_UI_P5_BLACK, 0.85f), 5.f);
    // Stars inside each other, as on the song's combo mark.
    for (int i = 0; i < 5; ++i) {
        const auto star = Star(p(0.83f, 0.80f), size.y * (0.13f + 0.075f * i));
        draw->AddPolyline(star.data(), 10, Col(PS4_UI_P5_BLACK, 0.55f - 0.09f * i), 5.f, ImDrawFlags_Closed);
    }
    const struct { float x, y, r; } stars[] = {{0.96f, 0.33f, 7.f}, {0.955f, 0.50f, 9.f}, {0.56f, 0.70f, 6.f}};
    for (const auto& s : stars) {
        const auto star = Star(p(s.x, s.y), s.r, 0.3f);
        draw->AddConcavePolyFilled(star.data(), 10, Col(PS4_UI_WHITE));
    }
}

inline void Backdrop(ImDrawList* draw, ImVec2 size) {
    BackdropP3(draw, size);
    BackdropP5(draw, size);
}

// MARK: - Boxes

// A game's box: Persona 3's rounded, Persona 5's with edges that do not meet at right angles.
inline void BoxPath(ImDrawList* draw, Look look, ImVec2 min, ImVec2 max, float corner, float lean, float inset) {
    min = ImVec2(min.x + inset, min.y + inset);
    max = ImVec2(max.x - inset, max.y - inset);
    if (look == Look::P3) {
        draw->PathRect(min, max, corner);
    } else {
        draw->PathLineTo(ImVec2(min.x + lean, min.y));
        draw->PathLineTo(ImVec2(max.x, min.y + lean * 0.5f));
        draw->PathLineTo(ImVec2(max.x - lean * 1.2f, max.y));
        draw->PathLineTo(ImVec2(min.x, max.y - lean * 0.6f));
    }
}
inline void Box(ImDrawList* draw, Look look, ImVec2 min, ImVec2 max, ImU32 fill, ImU32 line = 0, float width = 0.f,
                float corner = static_cast<float>(PS4_UI_CORNER), float lean = 5.f) {
    if (fill) {
        BoxPath(draw, look, min, max, corner, lean, 0.f);
        draw->PathFillConvex(fill);
    }
    if (line) {
        BoxPath(draw, look, min, max, corner, lean, width / 2.f);
        draw->PathStroke(line, width, ImDrawFlags_Closed);
    }
}

// The slanted plate of Persona 3's name tags.
inline void NameTag(ImDrawList* draw, ImVec2 min, ImVec2 max, ImU32 fill, ImU32 line) {
    const float lean = (max.y - min.y) * static_cast<float>(PS4_UI_SLANT);
    const ImVec2 quad[4] = {{min.x + lean, min.y}, {max.x, min.y}, {max.x - lean, max.y}, {min.x, max.y}};
    draw->AddConvexPolyFilled(quad, 4, fill);
    draw->AddPolyline(quad, 4, line, 2.f, ImDrawFlags_Closed);
}

// A game's name: Persona 3's upright with a shadow, Persona 5's in cut-out letters.
inline void GameTitle(Look look, const std::string& name, const std::string& subtitle) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    float bottom = pos.y + 52.f;
    if (look == Look::P3) {
        ShadowText(draw, fonts.heavy, kTitle, pos, Upper(name), PS4_UI_INK, 3.f);
        ShadowText(draw, fonts.heavy, kBody, ImVec2(pos.x, bottom), Upper(subtitle), PS4_UI_INK, 1.f);
    } else {
        const float sizes[] = {36.f, 42.f, 35.f, 39.f}, turns[] = {-5.f, 3.f, -2.f, 5.f, -3.f}, drops[] = {0.f, -3.f, 2.f};
        float x = pos.x;
        int i = 0;
        for (const char letter : Upper(name)) {
            if (letter == ' ') {
                x += 9.f;
            } else {
                const bool dark = i % 8 == 1 || i % 8 == 4 || i % 8 == 6;
                const std::string text(1, letter);
                const ImVec2 size = TextSize(fonts.heavy, sizes[i % 4], text);
                const ImVec2 min(x, pos.y + (50.f - size.y) / 2.f + drops[i % 3]), max(x + size.x + 10.f, min.y + size.y);
                const int first = draw->VtxBuffer.Size;
                Box(draw, Look::P5, min, max, Col(dark ? PS4_UI_P5_BLACK : PS4_UI_WHITE), 0, 0.f, 0.f, 3.f);
                draw->AddText(fonts.heavy, sizes[i % 4], ImVec2(min.x + 5.f, min.y), Col(dark ? PS4_UI_WHITE : PS4_UI_P5_BLACK), text.c_str());
                Turn(draw, first, ImVec2((min.x + max.x) / 2.f, (min.y + max.y) / 2.f), turns[i % 5]);
                x = max.x + 1.f;
            }
            ++i;
        }
        const ImVec2 size = TextSize(fonts.heavy, kBody, Upper(subtitle));
        bottom += 3.f;
        Box(draw, look, ImVec2(pos.x, bottom), ImVec2(pos.x + size.x + 16.f, bottom + size.y + 6.f), Col(PS4_UI_P5_BLACK), 0, 0.f, 0.f, 4.f);
        draw->AddText(fonts.heavy, kBody, ImVec2(pos.x + 8.f, bottom + 3.f), Col(PS4_UI_WHITE), Upper(subtitle).c_str());
    }
    ImGui::Dummy(ImVec2(300.f, bottom - pos.y + 24.f));
}

// A box behind content of unknown height: Begin, the content, End. The content's wrap width is the inner width.
struct Panel {
    ImVec2 min;
    float width = 0.f, pad = 0.f;

    void Begin(float width_, float pad_) {
        width = width_;
        pad = pad_;
        min = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->ChannelsSplit(2);
        ImGui::GetWindowDrawList()->ChannelsSetCurrent(1);
        ImGui::SetCursorScreenPos(ImVec2(min.x + pad, min.y + pad * 0.8f));
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width - 2.f * pad);
    }

    // Draws the box; returns its bottom right corner. `hug`: as wide as the content.
    ImVec2 End(Look look, ImU32 fill, ImU32 line = 0, float line_width = 0.f, bool hug = false) {
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        const ImVec2 content = ImGui::GetItemRectMax();
        const ImVec2 max(hug ? content.x + pad : min.x + width, content.y + pad * 0.8f);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->ChannelsSetCurrent(0);
        Box(draw, look, min, max, fill, line, line_width);
        draw->ChannelsMerge();
        ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
        ImGui::Dummy(ImVec2(0.f, 0.f));
        return max;
    }
};

// The name tag on top of a panel's edge. Drawn before the panel; the cursor ends where the panel starts.
inline void PanelTag(ImDrawList* over, Look look, const std::string& title, ImVec2 pos) {
    const std::string text = Upper(title);
    const ImVec2 size = TextSize(fonts.heavy, kHeading, text);
    const ImVec2 min(pos.x + PS4_UI_SPACE_M, pos.y), max(min.x + size.x + 2.f * PS4_UI_SPACE_L, pos.y + size.y + 2.f * PS4_UI_SPACE_S);
    const int first = over->VtxBuffer.Size;
    if (look == Look::P3) NameTag(over, min, max, Col(PS4_UI_ROW), Col(PS4_UI_WHITE));
    else Box(over, look, min, max, Col(PS4_UI_P5_RED), Col(PS4_UI_WHITE), 2.f);
    over->AddText(fonts.heavy, kHeading, ImVec2(min.x + PS4_UI_SPACE_L, min.y + PS4_UI_SPACE_S), Col(PS4_UI_WHITE), text.c_str());
    if (look == Look::P5) Turn(over, first, ImVec2((min.x + max.x) / 2.f, (min.y + max.y) / 2.f), -2.f);
}
constexpr float kTagOverlap = 26.f; // of the tag above the panel's edge

// MARK: - Controls

enum class Kind { Big, Main, Plain }; // a game's main action, a box's, any other one

inline ImVec2 ButtonSize(const std::string& label, Kind kind = Kind::Plain) {
    if (kind == Kind::Big) {
        const float width = TextSize(fonts.heavy, kBig, Upper(label)).x + 64.f;
        return ImVec2(width < 200.f ? 200.f : width, 54.f);
    }
    return ImVec2(TextSize(fonts.bold, kBody, label).x + 2.f * PS4_UI_SPACE_L, 34.f);
}

inline bool Button(const std::string& label, Look look, Kind kind = Kind::Plain, bool enabled = true) {
    const ImVec2 size = ButtonSize(label, kind);
    const bool big = kind == Kind::Big, p3 = look == Look::P3;
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(label.c_str(), size, ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    // The pointer and a press move the button, so it is not colour alone.
    const float lift = big ? 4.f : 2.f, move = held ? lift : hovered && enabled ? -1.f : 0.f;
    ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const int first = draw->VtxBuffer.Size;
    const float corner = big ? size.y / 2.f : static_cast<float>(PS4_UI_CORNER);
    if (enabled) Box(draw, look, ImVec2(min.x + lift, min.y + lift), ImVec2(max.x + lift, max.y + lift),
                     Col(big && !p3 ? PS4_UI_P5_DEEP : Shadow(look)), 0, 0.f, corner);
    min = ImVec2(min.x + move, min.y + move);
    max = ImVec2(max.x + move, max.y + move);
    const unsigned fill = kind == Kind::Plain ? PS4_UI_WHITE : p3 ? PS4_UI_ORANGE : big ? Plate(look) : Accent(look);
    const unsigned text = kind == Kind::Plain ? p3 ? PS4_UI_ROW : PS4_UI_P5_BLACK : p3 ? PS4_UI_INK : PS4_UI_WHITE;
    Box(draw, look, min, max, Col(fill), Col(big ? PS4_UI_WHITE : Plate(look)), big ? 3.f : 1.5f, corner);
    const std::string shown = big ? Upper(label) : label;
    ImFont* font = big ? fonts.heavy : fonts.bold;
    const float font_size = big ? kBig : kBody;
    const ImVec2 t = TextSize(font, font_size, shown);
    draw->AddText(font, font_size, ImVec2((min.x + max.x - t.x) / 2.f, (min.y + max.y - t.y) / 2.f), Col(text), shown.c_str());
    if (big && !p3) Turn(draw, first, ImVec2((min.x + max.x) / 2.f, (min.y + max.y) / 2.f), -3.f);
    ImGui::EndDisabled();
    return pressed && enabled;
}

// The games' two-part ON | OFF switch.
inline bool Switch(const char* id, bool on, bool enabled = true) {
    const ImVec2 half(42.f, 24.f);
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(2.f * half.x, half.y), ImGuiButtonFlags_EnableNav);
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (const bool part : {true, false}) {
        const float x = part ? min.x : min.x + half.x;
        const bool active = part == on;
        draw->AddRectFilled(ImVec2(x, min.y), ImVec2(x + half.x, max.y), Col(!active ? PS4_UI_P5_SMOKE : part ? PS4_UI_ORANGE : PS4_UI_P5_RED));
        const char* text = part ? "ON" : "OFF";
        const ImVec2 size = TextSize(fonts.heavy, kCaption, text);
        draw->AddText(fonts.heavy, kCaption, ImVec2(x + (half.x - size.x) / 2.f, min.y + (half.y - size.y) / 2.f),
                      Col(!active ? PS4_UI_P5_MUTED : part ? PS4_UI_INK : PS4_UI_WHITE), text);
    }
    draw->AddRect(min, max, Col(PS4_UI_WHITE), 0.f, 2.f);
    ImGui::EndDisabled();
    return pressed && enabled;
}

// A build's progress; below 0: working, without a measure.
inline void ProgressBar(Look look, float fraction, float width) {
    const ImVec2 min = ImGui::GetCursorScreenPos(), max(min.x + width, min.y + 18.f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    Box(draw, look, min, max, Col(Shadow(look), 0.55f), 0, 0.f, 9.f);
    if (fraction >= 0.f) {
        const float filled = width * (fraction > 1.f ? 1.f : fraction);
        Box(draw, look, min, ImVec2(min.x + (filled < 18.f ? 18.f : filled), max.y), Col(look == Look::P3 ? PS4_UI_ORANGE : PS4_UI_WHITE), 0, 0.f, 9.f);
    }
    Box(draw, look, min, max, 0, Col(PS4_UI_WHITE), 2.f, 9.f);
    ImGui::Dummy(ImVec2(width, 18.f));
}

// Status marks beside a message: the shape tells them apart, not only the colour.
enum class Mark { Ok, Warning, Error, Info };

inline void MarkIcon(ImDrawList* draw, ImVec2 c, float r, Mark mark, unsigned rgb) {
    const ImU32 colour = Col(rgb), white = Col(PS4_UI_WHITE);
    switch (mark) {
    case Mark::Ok: {
        draw->AddCircleFilled(c, r, colour, 24);
        const ImVec2 tick[3] = {ImVec2(c.x - r * 0.45f, c.y), ImVec2(c.x - r * 0.1f, c.y + r * 0.38f),
                                ImVec2(c.x + r * 0.5f, c.y - r * 0.35f)};
        draw->AddPolyline(tick, 3, white, r * 0.25f);
        return;
    }
    case Mark::Warning:
        draw->AddTriangleFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r * 1.05f, c.y + r * 0.85f),
                                ImVec2(c.x - r * 1.05f, c.y + r * 0.85f), colour);
        draw->AddLine(ImVec2(c.x, c.y - r * 0.35f), ImVec2(c.x, c.y + r * 0.25f), white, r * 0.22f);
        draw->AddCircleFilled(ImVec2(c.x, c.y + r * 0.55f), r * 0.12f, white);
        return;
    case Mark::Error:
        draw->AddNgonFilled(c, r, colour, 8);
        draw->AddLine(ImVec2(c.x, c.y - r * 0.5f), ImVec2(c.x, c.y + r * 0.15f), white, r * 0.22f);
        draw->AddCircleFilled(ImVec2(c.x, c.y + r * 0.45f), r * 0.12f, white);
        return;
    case Mark::Info:
        draw->AddCircle(c, r - 0.75f, colour, 24, 1.5f);
        draw->AddLine(ImVec2(c.x, c.y - r * 0.1f), ImVec2(c.x, c.y + r * 0.5f), colour, r * 0.2f);
        draw->AddCircleFilled(ImVec2(c.x, c.y - r * 0.42f), r * 0.12f, colour);
        return;
    }
}

// A mark and wrapped text in one colour.
inline void MarkedText(Mark mark, unsigned rgb, const std::string& text, float size = kBody) {
    const float r = size * 0.45f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::PushFont(fonts.bold, size);
    MarkIcon(ImGui::GetWindowDrawList(), ImVec2(pos.x + r, pos.y + ImGui::GetTextLineHeight() / 2.f), r, mark, rgb);
    ImGui::SetCursorScreenPos(ImVec2(pos.x + 2.f * r + PS4_UI_SPACE_S, pos.y));
    ImGui::PushStyleColor(ImGuiCol_Text, Color(rgb));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

} // namespace launcher_theme
