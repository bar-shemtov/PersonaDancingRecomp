// SPDX-License-Identifier: GPL-2.0-or-later
// Draws the settings menu (runtime/gpu/ps4gpu/menu.cpp, unchanged) without a game or a GPU: its host functions are
// placeholders and its triangles are filled here. Built and run by tools/dev/settings_menu_preview.py.
//
//   settings_menu_preview OUT.ppm WIDTH HEIGHT PIXELS_PER_POINT p3d|p5d LOOK GAMES PAGE [KEY..]
//
// LOOK: 0 the game's own menus, 1 Persona 3's, 2 Persona 5's. GAMES: digits of the games that are there (345), or
// "none" for a host that knows no games. KEY: up, down, left, right, enter, wheelN (lines).
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>

#include "imgui/renderer/imgui_impl_vulkan.h"
#include "menu.h"
#include "ps4gpu.h"

// ---- what the menu needs of the renderer and the presenter ----

void assert_fail_debug_msg(const char* text) {
    std::fprintf(stderr, "assertion failed: %s\n", text);
    std::abort();
}
namespace ImGui::Vulkan {
bool Init(InitInfo) {
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    return true;
}
void Shutdown() {}
void OnSurfaceFormatChange(vk::Format) {}
void UpdateTextures(ImDrawData&, vk::CommandBuffer) {}
void RenderDrawData(ImDrawData&, vk::CommandBuffer, vk::Pipeline) {}
} // namespace ImGui::Vulkan
namespace Ps4Gpu {
vk::Rect2D ImageArea(vk::Extent2D extent) { return {{0, 0}, extent}; }
} // namespace Ps4Gpu
extern "C" {
void ps4gpu_set_perf_overlay(int) {}
int ps4gpu_set_frame_cap(uint32_t) { return 0; }
int ps4gpu_set_scaling(int, int) { return 0; }
int ps4gpu_set_anisotropy(int) { return 0; }
int ps4gpu_set_post_aa(int) { return 0; }
}

// ---- a placeholder host ----

static std::string g_there;
static bool g_p5d;

static void AddOns(Ps4GpuDlcView* v, int count, const char* prefix) {
    v->folder_exists = 1;
    v->entry_count = v->shown = count;
    for (int i = 0; i < count; ++i) {
        std::snprintf(v->entries[i].title, sizeof v->entries[i].title, i % 3 ? "%s: \"Sample Song %d\"" : "%s: Sample Outfit Set %d", prefix, i + 1);
        std::snprintf(v->entries[i].content_id, sizeof v->entries[i].content_id, "XX0000-SAMPLE000_00-SAMPLE%010d", i);
    }
}
static void Games(Ps4GpuGamesView* view) {
    static constexpr char numbers[] = {'3', '5', '4'};
    static constexpr const char* prefix[] = {"P3D", "P5D", "P4D"};
    static constexpr int add_ons[] = {53, 59, 30};
    for (int i = 0; i < PS4GPU_GAMES; ++i) {
        auto& g = view->games[i];
        if (g_there.find(numbers[i]) == std::string::npos) {
            g.state = i == PS4GPU_GAME_PERSONA4 && g_p5d ? PS4GPU_GAME_UNSUPPORTED : PS4GPU_GAME_NOT_CHOSEN;
            continue;
        }
        g.state = i == (g_p5d ? PS4GPU_GAME_PERSONA5 : PS4GPU_GAME_PERSONA3) ? PS4GPU_GAME_RUNNING : PS4GPU_GAME_ADDED;
        g.songs = 25;
        if (i == PS4GPU_GAME_PERSONA4) {
            std::snprintf(g.note, sizeof g.note, "Japanese voices");
        }
        AddOns(&g.dlc, add_ons[i], prefix[i]);
    }
}
static void Dlc(Ps4GpuDlcView* v, void*) {
    std::snprintf(v->folder, sizeof v->folder, "/Users/player/Library/Application Support/PS4Recomp/addcont");
    std::snprintf(v->source, sizeof v->source, "the default folder next to config.toml");
    AddOns(v, 5, "P3D");
}
static void Saves(Ps4GpuSaveView* v, void*) {
    std::snprintf(v->folder, sizeof v->folder, "/Users/player/Library/Application Support/PS4Recomp/saves");
    std::snprintf(v->source, sizeof v->source, "the default save folder");
}
static void Controls(Ps4GpuControlsView* v, void*) {
    static const char* const labels[] = {"Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2", "Options", "D-pad up", "D-pad down"};
    static const char* const keys[] = {"Space, Return", "Backspace", "J", "K", "Q", "E", "1", "3", "Tab", "Up", "Down"};
    *v = Ps4GpuControlsView{};
    v->row_count = 11;
    for (int i = 0; i < v->row_count; ++i) {
        std::snprintf(v->rows[i].label, sizeof v->rows[i].label, "%s", labels[i]);
        std::snprintf(v->rows[i].binding[0], sizeof v->rows[i].binding[0], "%s", keys[i]);
        std::snprintf(v->rows[i].binding[1], sizeof v->rows[i].binding[1], "%s", labels[i]);
    }
    v->rows[5].conflict[1] = 1;
    v->choice_count = 2;
    std::snprintf(v->choices[0], sizeof v->choices[0], "Automatic");
    std::snprintf(v->choices[1], sizeof v->choices[1], "Keyboard only");
    std::snprintf(v->active, sizeof v->active, "The keyboard");
    std::snprintf(v->pad_column, sizeof v->pad_column, "Controller (DualSense labels)");
    v->capture_row = -1;
    v->playstation_labels = 1;
}
static void Progress(Ps4GpuProgressView* v) {
    static constexpr struct { const char *section, *label, *value; int on; } rows[] = {
        {"Songs", "Open all songs", "", 1}, {"Songs", "ALL NIGHT difficulty", "", 0}, {"Songs", "Unlock all partners", "12 / 64", -1},
        {"Outfits", "Unlock all outfits", "120 / 318", -1}, {"SOCIAL", "Unlock all events", "30 / 72", -1}};
    v->ready = 1;
    v->count = 5;
    for (int i = 0; i < v->count; ++i) {
        v->items[i].section = rows[i].section;
        v->items[i].label = rows[i].label;
        v->items[i].note = "Cannot be undone in this save.";
        v->items[i].on = rows[i].on;
        std::snprintf(v->items[i].value, sizeof v->items[i].value, "%s", rows[i].value);
    }
}

static bool g_linked;
static void CrossSave(Ps4GpuCrossSaveView* v) {
    v->linked = g_linked;
    std::snprintf(v->server, sizeof v->server, "https://saves.example.com");
    std::snprintf(v->code, sizeof v->code, "%s", g_linked ? "ABCD-EFGH-JKMN-PQRS" : "");
    std::snprintf(v->note, sizeof v->note, "%s", g_linked ? "Linked." : "The server does not answer.");
    v->error = !g_linked;
}

// ---- filling triangles ----

struct Image {
    int w, h;
    std::vector<float> rgb;
};

static float Alpha(const ImTextureData* t, float u, float v, float* rgb) {
    const float x = std::clamp(u * static_cast<float>(t->Width) - 0.5f, 0.f, static_cast<float>(t->Width - 1)),
                y = std::clamp(v * static_cast<float>(t->Height) - 0.5f, 0.f, static_cast<float>(t->Height - 1));
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y), x1 = std::min(x0 + 1, t->Width - 1), y1 = std::min(y0 + 1, t->Height - 1);
    const float fx = x - static_cast<float>(x0), fy = y - static_cast<float>(y0);
    float out[4];
    for (int c = 0; c < 4; ++c) {
        const auto at = [&](int px, int py) {
            const unsigned char* p = t->Pixels + (static_cast<size_t>(py) * static_cast<size_t>(t->Width) + static_cast<size_t>(px)) * static_cast<size_t>(t->BytesPerPixel);
            return static_cast<float>(t->BytesPerPixel == 4 ? p[c] : c == 3 ? p[0] : 255) / 255.f;
        };
        out[c] = (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
    }
    rgb[0] = out[0], rgb[1] = out[1], rgb[2] = out[2];
    return out[3];
}

static void Fill(Image& image, const ImDrawVert& a, const ImDrawVert& b, const ImDrawVert& c, ImVec4 clip, const ImTextureData* t) {
    const float area = (b.pos.x - a.pos.x) * (c.pos.y - a.pos.y) - (b.pos.y - a.pos.y) * (c.pos.x - a.pos.x);
    if (area == 0.f) {
        return;
    }
    const int x0 = std::max(static_cast<int>(clip.x), static_cast<int>(std::floor(std::min({a.pos.x, b.pos.x, c.pos.x})))),
              y0 = std::max(static_cast<int>(clip.y), static_cast<int>(std::floor(std::min({a.pos.y, b.pos.y, c.pos.y})))),
              x1 = std::min({image.w, static_cast<int>(clip.z), static_cast<int>(std::ceil(std::max({a.pos.x, b.pos.x, c.pos.x})))}),
              y1 = std::min({image.h, static_cast<int>(clip.w), static_cast<int>(std::ceil(std::max({a.pos.y, b.pos.y, c.pos.y})))});
    // An edge's own pixels belong to one of the two triangles that share it, as on a GPU.
    const auto edge = [area](ImVec2 p, ImVec2 q, float x, float y) {
        const float e = ((q.x - p.x) * (y - p.y) - (q.y - p.y) * (x - p.x)) / area;
        const float dx = area > 0 ? q.x - p.x : p.x - q.x, dy = area > 0 ? q.y - p.y : p.y - q.y;
        return e > 0.f || (e == 0.f && (dy < 0.f || (dy == 0.f && dx > 0.f))) ? e : -1.f;
    };
    for (int y = std::max(y0, 0); y < y1; ++y) {
        for (int x = std::max(x0, 0); x < x1; ++x) {
            const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
            const float wa = edge(b.pos, c.pos, px, py), wb = edge(c.pos, a.pos, px, py), wc = edge(a.pos, b.pos, px, py);
            if (wa < 0.f || wb < 0.f || wc < 0.f) {
                continue;
            }
            float texel[3];
            const float cover = Alpha(t, wa * a.uv.x + wb * b.uv.x + wc * c.uv.x, wa * a.uv.y + wb * b.uv.y + wc * c.uv.y, texel);
            const auto channel = [&](int shift) {
                return (wa * static_cast<float>(a.col >> shift & 255) + wb * static_cast<float>(b.col >> shift & 255) + wc * static_cast<float>(c.col >> shift & 255)) / 255.f;
            };
            const float alpha = channel(24) * cover;
            float* out = &image.rgb[(static_cast<size_t>(y) * static_cast<size_t>(image.w) + static_cast<size_t>(x)) * 3];
            for (int i = 0; i < 3; ++i) {
                out[i] += (channel(8 * i) * texel[i] - out[i]) * alpha;
            }
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 9) {
        std::fprintf(stderr, "see the top of settings_menu_preview.cpp\n");
        return 2;
    }
    const vk::Extent2D extent{static_cast<uint32_t>(std::atoi(argv[2])), static_cast<uint32_t>(std::atoi(argv[3]))};
    const float ppp = std::strtof(argv[4], nullptr);
    g_p5d = !std::strcmp(argv[5], "p5d");
    g_there = argv[7];
    Ps4GpuMenuHost host{};
    host.settings.frame_rate_cap = 60;
    host.settings.game_mouse = 1;
    host.settings.sharpness = 8;
    host.settings.game_anti_aliasing = host.settings.depth_of_field = host.settings.full_shadows = host.full_shadows_at_launch = 1;
    host.settings.menu_look = std::atoi(argv[6]);
    host.render_size_known = 1;
    host.render_width = host.game_render_width = 1920;
    host.render_height = host.game_render_height = 1080;
    host.metal_hud_live = 1;
    host.title = g_p5d ? "Persona 5: Dancing in Starlight (CUSA12380)" : "Persona 3: Dancing in Moonlight (CUSA12636)";
    host.config_path = "/Users/player/Library/Application Support/PS4Recomp/config.toml";
    host.on_change = [](const Ps4GpuMenuSettings*, char*, size_t, void*) { return 0; };
    host.controls_view = Controls;
    host.controls_command = [](int, int, int, int, void*) {};
    host.dlc_view = Dlc;
    host.dlc_set_folder = [](const char*, char*, size_t, void*) { return 0; };
    host.save_view = Saves;
    host.save_set_folder = [](const char*, char*, size_t, void*) { return 0; };
    host.no_typed_folders = ppp > 0.f;
    ps4gpu_menu_configure(&host);
    ps4gpu_menu_set_restart_handler([] {});
    ps4gpu_menu_set_progress(Progress, [](int) {});
    g_linked = std::strchr(argv[7], 'L') != nullptr; // beside the games: this device is linked
    ps4gpu_menu_set_cross_save(CrossSave, [](int command, const char* text) { std::printf("cross-save %d '%s'\n", command, text); });
    if (g_there != "none") {
        ps4gpu_menu_set_games(Games);
    }
    ps4gpu_menu_set_pixels_per_point(ppp);
    if (ppp > 0.f && extent.width > extent.height * 17 / 10) {
        ps4gpu_menu_set_side_insets(59.f, 59.f); // a phone's camera side
    }

    alignas(64) static unsigned char instance[1 << 16]; // only its handles are read, and passed to the placeholder Init
    const auto frames = [&](int count) {
        bool shown = false;
        for (int i = 0; i < count; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(12));
            shown = Ps4Gpu::Menu::BeginFrame(reinterpret_cast<const Vulkan::Instance&>(instance), vk::Format::eB8G8R8A8Unorm, 2, extent);
        }
        return shown;
    };
    ps4gpu_menu_open_page(std::atoi(argv[8]));
    if (ppp > 0.f) {
        ps4gpu_menu_mouse(0.5f, 0.999f, 4);
    }
    frames(30);
    for (int i = 9; i < argc; ++i) {
        static constexpr struct { const char* name; int key; } keys[] = {
            {"up", PS4GPU_KEY_UP}, {"down", PS4GPU_KEY_DOWN}, {"left", PS4GPU_KEY_LEFT}, {"right", PS4GPU_KEY_RIGHT}, {"enter", PS4GPU_KEY_ENTER}};
        if (!std::strncmp(argv[i], "text:", 5)) {
            for (const char* c = argv[i] + 5; *c; ++c) {
                ps4gpu_menu_text(static_cast<unsigned char>(*c));
            }
        }
        if (!std::strncmp(argv[i], "wheel", 5)) {
            ps4gpu_menu_wheel(std::strtof(argv[i] + 5, nullptr));
        }
        for (const auto& k : keys) {
            if (!std::strcmp(argv[i], k.name)) {
                ps4gpu_menu_key(k.key, 1);
                frames(2);
                ps4gpu_menu_key(k.key, 0);
            }
        }
        frames(3);
    }
    if (!frames(30)) {
        std::fprintf(stderr, "the menu drew nothing\n");
        return 1;
    }
    Image image{static_cast<int>(extent.width), static_cast<int>(extent.height), {}};
    image.rgb.assign(static_cast<size_t>(image.w) * static_cast<size_t>(image.h) * 3, 0.35f);
    const ImDrawData* data = ImGui::GetDrawData();
    for (const ImDrawList* list : data->CmdLists) {
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            const ImTextureData* texture = cmd.TexRef._TexData;
            const ImDrawVert* v = list->VtxBuffer.Data + cmd.VtxOffset;
            const ImDrawIdx* index = list->IdxBuffer.Data + cmd.IdxOffset;
            for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
                Fill(image, v[index[i]], v[index[i + 1]], v[index[i + 2]], cmd.ClipRect, texture);
            }
        }
    }
    FILE* out = std::fopen(argv[1], "wb");
    if (!out) {
        std::perror(argv[1]);
        return 1;
    }
    std::fprintf(out, "P6\n%d %d\n255\n", image.w, image.h);
    for (float c : image.rgb) {
        std::fputc(static_cast<int>(std::clamp(c, 0.f, 1.f) * 255.f + 0.5f), out);
    }
    return std::fclose(out) ? 1 : 0;
}
