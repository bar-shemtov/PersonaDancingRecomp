// SPDX-License-Identifier: GPL-2.0-or-later
// The project's look (ui_theme.h, docs/dev/ui-design.md) for the Dear ImGui settings menu, the quit prompt
// and the marks drawn over the game. Original shapes drawn with ImGui's draw lists; no images.
#pragma once

#include <imgui.h>

#include "ui_theme.h"

namespace ps4gpu_theme {

inline ImVec4 Color(unsigned rgb, float alpha = 1.f) {
    return ImVec4(((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, alpha);
}

inline ImU32 Color32(unsigned rgb, int alpha = 255) {
    return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, alpha);
}

// Colours and shapes of the whole menu; sizes are set before the caller's ScaleAllSizes.
inline void ApplyStyle(ImGuiStyle& style) {
    ImGui::StyleColorsDark(&style);
    style.WindowRounding = 10.f;
    style.FrameRounding = static_cast<float>(PS4_UI_CORNER) * 0.75f;
    style.GrabRounding = style.FrameRounding;
    style.TabRounding = style.FrameRounding;
    style.PopupRounding = style.FrameRounding;
    style.WindowBorderSize = 2.f;
    style.FrameBorderSize = 1.f;
    style.TabBarOverlineSize = 3.f;
    style.WindowPadding = ImVec2(18.f, 10.f); // the leading edge holds the mosaic
    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = Color(PS4_UI_WHITE);
    c[ImGuiCol_TextDisabled] = Color(PS4_UI_MUTED);
    c[ImGuiCol_WindowBg] = Color(PS4_UI_DEEP, 0.97f);
    c[ImGuiCol_ChildBg] = Color(PS4_UI_DEEP, 0.f);
    c[ImGuiCol_PopupBg] = Color(PS4_UI_DEEP);
    c[ImGuiCol_Border] = Color(PS4_UI_WHITE, 0.4f);
    c[ImGuiCol_BorderShadow] = Color(PS4_UI_INK, 0.f);
    for (ImGuiCol slot : {ImGuiCol_FrameBg, ImGuiCol_Button, ImGuiCol_TitleBg, ImGuiCol_TitleBgActive,
                          ImGuiCol_TitleBgCollapsed, ImGuiCol_Tab, ImGuiCol_TabDimmed, ImGuiCol_TableHeaderBg}) {
        c[slot] = Color(PS4_UI_ROW);
    }
    for (ImGuiCol slot : {ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_ButtonHovered,
                          ImGuiCol_ButtonActive, ImGuiCol_Header, ImGuiCol_HeaderHovered, ImGuiCol_HeaderActive,
                          ImGuiCol_TabHovered, ImGuiCol_TabSelected, ImGuiCol_TabDimmedSelected}) {
        c[slot] = Color(PS4_UI_SKY);
    }
    for (ImGuiCol slot : {ImGuiCol_CheckMark, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive,
                          ImGuiCol_TabSelectedOverline, ImGuiCol_NavCursor, ImGuiCol_NavWindowingHighlight,
                          ImGuiCol_PlotHistogram}) {
        c[slot] = Color(PS4_UI_ORANGE);
    }
    c[ImGuiCol_TabDimmedSelectedOverline] = Color(PS4_UI_ORANGE, 0.5f);
    c[ImGuiCol_Separator] = Color(PS4_UI_CYAN, 0.4f);
    c[ImGuiCol_ScrollbarBg] = Color(PS4_UI_INK, 0.25f);
    c[ImGuiCol_ScrollbarGrab] = Color(PS4_UI_CYAN, 0.55f);
    c[ImGuiCol_ScrollbarGrabHovered] = Color(PS4_UI_CYAN, 0.75f);
    c[ImGuiCol_ScrollbarGrabActive] = Color(PS4_UI_CYAN);
    c[ImGuiCol_TableBorderStrong] = Color(PS4_UI_CYAN, 0.35f);
    c[ImGuiCol_TableBorderLight] = Color(PS4_UI_CYAN, 0.2f);
    c[ImGuiCol_TableRowBgAlt] = Color(PS4_UI_WHITE, 0.05f);
    c[ImGuiCol_TextSelectedBg] = Color(PS4_UI_ORANGE, 0.35f);
    c[ImGuiCol_ModalWindowDimBg] = Color(PS4_UI_INK, 0.5f);
}

// The ornaments inside the current window, behind its content: a ringed disc off the trailing edge and a
// column of triangles down the leading padding. Call right after Begin.
inline void DrawBackdrop() {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    const float top = pos.y + ImGui::GetFrameHeight(); // below the title bar
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    draw->PushClipRect(ImVec2(pos.x, top), end, true);
    const float radius = size.y * 0.72f;
    const ImVec2 center(end.x + radius * 0.18f, pos.y + size.y * 0.55f);
    draw->AddCircleFilled(center, radius, Color32(PS4_UI_DISC, 150), 96);
    draw->AddCircle(center, radius, Color32(PS4_UI_WHITE, 60), 96, 3.f);
    draw->AddCircle(center, radius - 14.f, Color32(PS4_UI_CYAN, 60), 96, 2.f);
    const unsigned tints[] = {PS4_UI_CYAN, PS4_UI_PURPLE, PS4_UI_CYAN, PS4_UI_PINK,
                              PS4_UI_SKY,  PS4_UI_LIME,   PS4_UI_DISC, PS4_UI_WHITE};
    const float side = ImGui::GetStyle().WindowPadding.x * 0.9f;
    if (side >= 4.f) {
        unsigned seed = 7;
        int row = 0;
        for (float y = top - side; y < end.y; y += side / 2.f, ++row) {
            seed = seed * 1103515245u + 12345u;
            const bool right = (row & 1) == 0;
            const float x0 = pos.x + 1.f, x1 = x0 + side * 0.8f;
            draw->AddTriangleFilled(ImVec2(right ? x0 : x1, y), ImVec2(right ? x1 : x0, y + side / 2.f),
                                    ImVec2(right ? x0 : x1, y + side), Color32(tints[(seed >> 16) % 8], 235));
        }
    }
    draw->PopClipRect();
}

} // namespace ps4gpu_theme
