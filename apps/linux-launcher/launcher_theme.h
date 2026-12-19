// SPDX-License-Identifier: GPL-2.0-only
//
// The project's look for the Linux launcher (docs/dev/ui-design.md), drawn with Dear ImGui: the blue
// backdrop, the dialogue box with its name tag, buttons, the progress bar and status marks. Colours and
// sizes come from runtime/gpu/ps4gpu/ui_theme.h; the shapes follow apps/macos-launcher/LauncherTheme.swift.
// Every shape is drawn in code; no images or other game files. Sizes are points.
#pragma once

#include <imgui.h>

#include <cfloat>
#include <cmath>
#include <string>

#include "menu_theme.h"

namespace launcher_theme {

constexpr float kPi = 3.14159265f;

using ps4gpu_theme::Color;

// The four type roles of ui-design.md plus the log's monospace face.
struct Fonts {
    ImFont* display = nullptr; // 28 pt black: screen titles
    ImFont* heading = nullptr; // 18 pt heavy: sections and buttons
    ImFont* body = nullptr;    // 17 pt medium; 13 pt for captions
    ImFont* mono = nullptr;
};
inline Fonts fonts;
constexpr float kDisplay = 28.f, kHeading = 18.f, kBody = 17.f, kCaption = 13.f;

// A colour of ui_theme.h with the current style alpha (disabled controls are faded).
inline ImU32 Col(unsigned rgb, float alpha = 1.f) { return ImGui::GetColorU32(Color(rgb, alpha)); }

inline std::string Upper(std::string text) {
    for (char& c : text) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return text;
}

// White capitals with the hard ink drop shadow (2 pt right and down) of titles and name tags.
inline void ShadowText(ImDrawList* draw, ImFont* font, float size, ImVec2 pos, const std::string& text) {
    draw->AddText(font, size, ImVec2(pos.x + 2.f, pos.y + 2.f), Col(PS4_UI_INK), text.c_str());
    draw->AddText(font, size, pos, Col(PS4_UI_WHITE), text.c_str());
}

inline ImVec2 TextSize(ImFont* font, float size, const std::string& text) {
    return font->CalcTextSizeA(size, FLT_MAX, 0.f, text.c_str());
}

// A four-pointed sparkle in box (min, max), as in LauncherTheme.swift.
inline void Sparkle(ImDrawList* draw, ImVec2 min, ImVec2 max, ImU32 colour) {
    const ImVec2 c((min.x + max.x) / 2.f, (min.y + max.y) / 2.f);
    draw->PathLineTo(ImVec2(c.x, min.y));
    draw->PathBezierQuadraticCurveTo(c, ImVec2(max.x, c.y), 6);
    draw->PathBezierQuadraticCurveTo(c, ImVec2(c.x, max.y), 6);
    draw->PathBezierQuadraticCurveTo(c, ImVec2(min.x, c.y), 6);
    draw->PathBezierQuadraticCurveTo(c, ImVec2(c.x, min.y), 6);
    draw->PathFillConcave(colour);
}

// The still backdrop: gradient, ringed disc off the trailing edge, one column of triangles down the
// leading edge and a few sparkles.
inline void Backdrop(ImDrawList* draw, ImVec2 size) {
    draw->AddRectFilledMultiColor(ImVec2(0, 0), size, Col(PS4_UI_DEEP), Col(PS4_UI_DEEP), Col(PS4_UI_SKY),
                                  Col(PS4_UI_SKY));
    const float radius = size.y * 0.72f > 160.f ? size.y * 0.72f : 160.f;
    const ImVec2 center(size.x + radius * 0.18f, size.y * 0.55f);
    draw->AddCircleFilled(center, radius, Col(PS4_UI_DISC), 160);
    draw->AddCircle(center, radius, Col(PS4_UI_WHITE, 0.3f), 160, 3.f);
    // The dotted inner ring: round dots 5 pt wide every 13 pt.
    const float inner = radius - 14.f;
    const int dots = static_cast<int>(2.f * kPi * inner / 13.f);
    for (int i = 0; i < dots; ++i) {
        const float angle = 2.f * kPi * i / dots;
        draw->AddCircleFilled(ImVec2(center.x + inner * cosf(angle), center.y + inner * sinf(angle)), 2.5f,
                              Col(PS4_UI_CYAN, 0.35f), 8);
    }

    const unsigned tints[] = {PS4_UI_CYAN, PS4_UI_PURPLE, PS4_UI_CYAN, PS4_UI_PINK,
                              PS4_UI_SKY,  PS4_UI_LIME,   PS4_UI_DISC, PS4_UI_WHITE};
    const float side = 18.f;
    unsigned seed = 7;
    int row = 0;
    for (float y = -side; y < size.y; y += side / 2.f, ++row) {
        seed = seed * 1103515245u + 12345u;
        const float left = (row & 1) == 0 ? 0.f : side * 0.86f;
        const float right = side * 0.86f - left;
        draw->AddTriangleFilled(ImVec2(left, y), ImVec2(right, y + side / 2.f), ImVec2(left, y + side),
                                Col(tints[(seed >> 16) % 8], 0.95f));
    }

    const struct { float x, y, size; } sparkles[] = {
        {0.62f, 0.05f, 9}, {0.90f, 0.04f, 16}, {0.08f, 0.93f, 11}, {0.55f, 0.95f, 13}, {0.95f, 0.82f, 8}};
    for (const auto& s : sparkles) {
        const ImVec2 min(size.x * s.x, size.y * s.y);
        Sparkle(draw, min, ImVec2(min.x + s.size, min.y + s.size), Col(PS4_UI_WHITE, 0.55f));
    }
}

// The current step has an amber bar and a white label. This is a status display.
inline void SetupProgress(int current, float width) {
    constexpr const char* steps[] = {"01  GAME", "02  EXTRAS", "03  BUILD", "04  PLAY"};
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float segment = (width - 3 * PS4_UI_SPACE_S) / 4.f;
    for (int i = 0; i < 4; ++i) {
        const float x = pos.x + i * (segment + PS4_UI_SPACE_S);
        const float y = pos.y + kBody + PS4_UI_SPACE_S;
        draw->AddText(fonts.heading, kBody, ImVec2(x, pos.y), Col(i == current ? PS4_UI_WHITE : PS4_UI_MUTED), steps[i]);
        draw->AddRectFilled(ImVec2(x, y - (i == current ? 4.f : 1.f)), ImVec2(x + segment, y),
                            Col(i == current ? PS4_UI_ORANGE : PS4_UI_CYAN));
    }
    ImGui::Dummy(ImVec2(width, kBody + PS4_UI_SPACE_S));
}

// A light dialogue box with a slanted blue name tag holding the title. Begin/End around the content;
// the content is laid out inside a group whose wrap width is the box's inner width.
struct DialogueBox {
    ImVec2 boxMin;
    float width = 0.f;
    float tagBottom = 0.f;

    float Begin(const std::string& title, float width_) {
        width = width_;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const std::string text = Upper(title);
        const ImVec2 text_size = TextSize(fonts.heading, kHeading, text);
        const float pad_x = PS4_UI_SPACE_L, pad_y = PS4_UI_SPACE_S;
        const ImVec2 tag_min(origin.x + PS4_UI_SPACE_M, origin.y);
        const ImVec2 tag_max(tag_min.x + text_size.x + 2.f * pad_x, tag_min.y + text_size.y + 2.f * pad_y);
        tagBottom = tag_max.y;
        boxMin = ImVec2(origin.x, tag_max.y - PS4_UI_SPACE_S);
        draw->ChannelsSplit(2);
        draw->ChannelsSetCurrent(1);
        // The name tag leans 0.2 pt sideways per pt of height.
        const float lean = (tag_max.y - tag_min.y) * static_cast<float>(PS4_UI_SLANT);
        const ImVec2 quad[4] = {ImVec2(tag_min.x + lean, tag_min.y), ImVec2(tag_max.x, tag_min.y),
                                ImVec2(tag_max.x - lean, tag_max.y), ImVec2(tag_min.x, tag_max.y)};
        draw->AddConvexPolyFilled(quad, 4, Col(PS4_UI_ROW));
        draw->AddPolyline(quad, 4, Col(PS4_UI_WHITE), 2.f, ImDrawFlags_Closed);
        ShadowText(draw, fonts.heading, kHeading, ImVec2(tag_min.x + pad_x, tag_min.y + pad_y), text);
        const float inner = width - 2.f * PS4_UI_SPACE_L;
        ImGui::SetCursorScreenPos(ImVec2(origin.x + PS4_UI_SPACE_L, tagBottom + PS4_UI_SPACE_L));
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + inner);
        ImGui::PushStyleColor(ImGuiCol_Text, Color(PS4_UI_INK));
        return inner;
    }

    void End() {
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const float bottom = ImGui::GetItemRectMax().y + PS4_UI_SPACE_L;
        draw->ChannelsSetCurrent(0);
        draw->AddRectFilled(boxMin, ImVec2(boxMin.x + width, bottom), Col(PS4_UI_PAPER),
                            static_cast<float>(PS4_UI_CORNER));
        draw->ChannelsMerge();
        ImGui::SetCursorScreenPos(ImVec2(boxMin.x, bottom));
        ImGui::Dummy(ImVec2(width, 0.f));
    }
};

// Primary: amber with ink text, one per screen. Otherwise white with blue text. The pointer and a press
// change the outline's width, not only a colour; keyboard and controller focus is the amber nav cursor.
inline ImVec2 ButtonSize(const std::string& label) {
    const ImVec2 text = TextSize(fonts.heading, kHeading, label);
    return ImVec2(text.x + 2.f * PS4_UI_SPACE_L, static_cast<float>(PS4_UI_TOUCH_MIN));
}

inline bool Button(const std::string& label, bool primary = false, bool enabled = true, float min_width = 0.f) {
    ImVec2 size = ButtonSize(label);
    if (size.x < min_width) size.x = min_width;
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(label.c_str(), size, ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float corner = static_cast<float>(PS4_UI_CORNER);
    draw->AddRectFilled(min, max, Col(primary ? PS4_UI_ORANGE : PS4_UI_WHITE), corner);
    const float line = held ? 3.f : (hovered && enabled ? 2.f : 1.f);
    draw->AddRect(ImVec2(min.x + line / 2.f, min.y + line / 2.f), ImVec2(max.x - line / 2.f, max.y - line / 2.f),
                  Col(primary ? PS4_UI_INK : PS4_UI_ROW), corner, line);
    const ImVec2 text = TextSize(fonts.heading, kHeading, label);
    draw->AddText(fonts.heading, kHeading, ImVec2(min.x + (size.x - text.x) / 2.f, min.y + (size.y - text.y) / 2.f),
                  Col(primary ? PS4_UI_INK : PS4_UI_ROW), label.c_str());
    ImGui::EndDisabled();
    return pressed && enabled;
}

// A determinate bar: blue fill on a white track with the pill edge colour.
inline void ProgressBar(float fraction, float width) {
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + 8.f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, Col(PS4_UI_WHITE), 4.f);
    if (fraction > 0.f) {
        draw->AddRectFilled(min, ImVec2(min.x + width * (fraction > 1.f ? 1.f : fraction), max.y), Col(PS4_UI_ROW), 4.f);
    }
    draw->AddRect(min, max, Col(PS4_UI_PAPER_LINE), 4.f);
    ImGui::Dummy(ImVec2(width, 8.f));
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
    ImGui::PushFont(fonts.body, size);
    MarkIcon(ImGui::GetWindowDrawList(), ImVec2(pos.x + r, pos.y + ImGui::GetTextLineHeight() / 2.f), r, mark, rgb);
    ImGui::SetCursorScreenPos(ImVec2(pos.x + 2.f * r + PS4_UI_SPACE_S, pos.y));
    ImGui::PushStyleColor(ImGuiCol_Text, Color(rgb));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

} // namespace launcher_theme
