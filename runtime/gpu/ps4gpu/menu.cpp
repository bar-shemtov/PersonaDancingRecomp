// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: in-game settings menu (see menu.h and ps4gpu.h), one menu for macOS, Linux, iPhone and iPad in
// the game's own style (docs/dev/ui-design.md, "In-game settings menu"). Dear ImGui provides the font, the
// input state and the renderer; rows, values, focus, dialogs and the prompt bar are drawn with its draw
// lists (menu_draw.h) instead of ImGui widgets, so every platform gets the same look and rules. The data
// (settings, bindings, DLC and save folders) stays with the host callbacks.
#include "menu.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <imgui.h>

#include "imgui/renderer/imgui_impl_vulkan.h"
#include "ps4gpu.h"
#include "menu_draw.h"
#include "menu_gesture.h"
#include "menu_theme.h"
#include "video_core/renderer_vulkan/vk_instance.h"

// The fonts (menu_font.cpp): headings, text, and NotoSans for the characters the text font lacks.
extern const unsigned int ps4gpu_menu_heading_compressed_size;
extern const unsigned char ps4gpu_menu_heading_compressed_data[];
extern const unsigned int ps4gpu_menu_text_compressed_size;
extern const unsigned char ps4gpu_menu_text_compressed_data[];
extern const unsigned int ps4gpu_menu_font_compressed_size;
extern const unsigned char ps4gpu_menu_font_compressed_data[];

namespace {

// ORBIS_PAD_BUTTON_* (runtime libScePad/ps4_pad.h; PS4 SDK values).
constexpr uint32_t PadL3 = 0x0002, PadR3 = 0x0004, PadUp = 0x0010, PadRight = 0x0020,
                   PadDown = 0x0040, PadLeft = 0x0080, PadL1 = 0x0400, PadR1 = 0x0800,
                   PadTriangle = 0x1000, PadCircle = 0x2000, PadCross = 0x4000,
                   PadSquare = 0x8000;
constexpr uint32_t Chord = PadL3 | PadR3;

struct InputEvent {
    enum Type { Key, MousePos, MouseButton, Wheel, PadKey, PadAnalog, Char } type;
    int key;      // ImGuiKey for Key/PadKey/PadAnalog, button index for MouseButton, codepoint for Char
    bool down;
    float x, y;   // MousePos (normalized); Wheel uses y; PadAnalog uses x
};

struct HostCopy {
    bool attached = false;
    Ps4GpuMenuSettings settings{0, 1, 60, 0, 0, 0, 0};
    int window_max_height = 0;
    int ps4_pro_at_launch = 0;
    int full_shadows_at_launch = 1;
    int metal_hud_live = 0;
    unsigned env_mask = 0;
    std::array<std::string, PS4GPU_MENU_ENV_COUNT> env_names;
    int render_size_known = 0;
    int game_render_width = 0, game_render_height = 0, render_width = 0, render_height = 0;
    std::string title, config_path, config_error;
    int (*on_change)(const Ps4GpuMenuSettings*, char*, size_t, void*) = nullptr;
    void* user = nullptr;
    void (*controls_view)(Ps4GpuControlsView*, void*) = nullptr;
    void (*controls_command)(int, int, int, int, void*) = nullptr;
    void* controls_user = nullptr;
    void (*dlc_view)(Ps4GpuDlcView*, void*) = nullptr;
    int (*dlc_set_folder)(const char*, char*, size_t, void*) = nullptr;
    void* dlc_user = nullptr;
    void (*save_view)(Ps4GpuSaveView*, void*) = nullptr;
    int (*save_set_folder)(const char*, char*, size_t, void*) = nullptr;
    void* save_user = nullptr;
    void (*actions_view)(Ps4GpuMenuActions*, void*) = nullptr;
    void (*action)(int, void*) = nullptr;
    void* actions_user = nullptr;
    int no_typed_folders = 0;
    void (*ask_text)(const char*, const char*, void (*)(const char*)) = nullptr;
    void (*input_changed)(int, void*) = nullptr;
};

// The last kind of input that reached the menu: the prompt bar draws its glyphs (controller buttons, key
// caps, or plain labels for touch).
enum class Source { Pad, Keyboard, Mouse, Touch };

std::mutex g_mutex; // guards everything below except g_open
std::atomic<bool> g_open{false};
std::atomic<bool> g_quit_prompt{false}; // "Quit the game?" is up (set under g_mutex)
std::atomic<bool> g_dlc_stale{true};   // the DLC snapshot is taken again before the page is drawn
std::atomic<bool> g_games_stale{true}; // the same for the games' view
std::atomic<bool> g_save_stale{true};  // the save folder snapshot is taken again before the System page is drawn
// The settings menu shows a question of its own or a folder is being typed: Escape answers that first.
std::atomic<bool> g_inner_modal{false};
std::atomic<int> g_source{static_cast<int>(Source::Keyboard)};
void (*g_quit_handler)() = nullptr;     // host: the player confirmed Quit (set under g_mutex)
void (*g_restart_handler)() = nullptr;  // host: restart the game to apply launch-only settings (g_mutex)
std::vector<InputEvent> g_events;
HostCopy g_host;
uint32_t g_pad_last = 0;
bool g_pad_suppress = false; // closed by the chord: game input stays neutral until release
int g_requested_page = -1; // CONFIG -> present thread, protected by g_mutex
bool g_clear_input = false;  // the menu (re)opened: drop stale ImGui key state

// Present thread only.
struct RenderState {
    bool initialized = false;
    vk::Format format = vk::Format::eUndefined;
    std::array<vk::Format, 1> formats{};
    std::chrono::steady_clock::time_point last;
    ImDrawData* draw_data = nullptr;
    ImFont* heading = nullptr;
    bool opened = false;          // the menu (re)opened this frame: reset focus and play the opening
    bool quit_shown = false;      // the quit prompt was drawn last frame
    bool touch_source = false;    // the latest pointer event came from a finger (iOS host, button bit 2)
} g_render;

// Drawable pixels per point, set by the iOS host (0 on macOS and Linux, where the layout follows the drawable).
std::atomic<float> g_pixels_per_point{0.f};
// Screen corners the system may cover in points (the notch or Dynamic Island side), set by the iOS host.
std::atomic<float> g_inset_left{0.f};
std::atomic<float> g_inset_right{0.f};

// The song screen's pause button and the progress of a hold that opens the menu (menu_gesture.h), set
// by the runtime and the hosts from any thread, drawn by the present thread while the menu is closed.
uint64_t NowUs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}
constexpr uint64_t kOverlayStaleUs = 500000; // a state not refreshed for this long is hidden
std::atomic<bool> g_pause_visible{false};
std::atomic<float> g_pause_shift{0.f}; // ps4gpu_set_pause_button_shift
std::atomic<bool> g_pause_pressed{false};
std::atomic<float> g_pause_hold{-1.f};
std::atomic<uint64_t> g_pause_stamp_us{0};
std::atomic<float> g_hold_progress{-1.f}; // two fingers (iOS host)
std::atomic<uint64_t> g_hold_stamp_us{0};
std::atomic<float> g_chord_progress{-1.f}; // L3+R3 (ps4gpu_menu_pad)
std::atomic<uint64_t> g_chord_stamp_us{0};
// Development only: PS4_MENU_FAKE_DEVICE=phone|tablet lays the menu out as on a touch screen of that
// class (a 390 or 820 point tall screen filling the drawable) with touch prompts; portrait is a phone held
// upright (467 x 680 points) in the left part of the drawable, 787x1092 one of that size. Unset, nothing changes.
enum class FakeDevice { None, Phone, Tablet, Portrait };
uint32_t g_fake_width = 467, g_fake_height = 680; // points, of Portrait
FakeDevice FakeDeviceClass() {
    static const FakeDevice device = [] {
        const char* v = std::getenv("PS4_MENU_FAKE_DEVICE");
        if (v && std::strcmp(v, "phone") == 0) {
            return FakeDevice::Phone;
        }
        if (v && std::strcmp(v, "tablet") == 0) {
            return FakeDevice::Tablet;
        }
        unsigned width = 0, height = 0;
        if (v && std::sscanf(v, "%ux%u", &width, &height) == 2 && width >= 300 && width <= 4096 && height >= 300 && height <= 4096) {
            g_fake_width = width, g_fake_height = height;
            return FakeDevice::Portrait;
        }
        if (v && std::strcmp(v, "portrait") == 0) {
            return FakeDevice::Portrait;
        }
        return FakeDevice::None;
    }();
    return device;
}
// Drawable pixels per point of a touch screen, 0 for a desktop window.
float PixelsPerPoint(float drawable_height) {
    switch (FakeDeviceClass()) {
    case FakeDevice::Phone:
        return drawable_height / 390.f;
    case FakeDevice::Tablet:
        return drawable_height / 820.f;
    case FakeDevice::Portrait:
        return drawable_height / static_cast<float>(g_fake_height);
    default:
        return g_pixels_per_point.load();
    }
}
// Font size in pixels the atlas starts with (ImGui rasterizes other sizes when they are drawn).
constexpr float kBaseFontPx = 26.f;

void CheckVk(vk::Result result) {
    std::fprintf(stderr, "[ps4gpu] FATAL menu Vulkan error %s\n", vk::to_string(result).c_str());
    std::abort();
}

bool InputActive();

// The host learns when the game loses or gets back the input (ps4gpu.h, input_changed).
void NotifyInputLocked(bool was_active) {
    const bool active = InputActive();
    if (active != was_active && g_host.input_changed) {
        g_host.input_changed(active ? 1 : 0, g_host.user);
    }
}

void SetOpenLocked(bool open) {
    if (g_open.load() == open) {
        return;
    }
    const bool was_active = InputActive();
    g_open = open;
    NotifyInputLocked(was_active);
    if (!open) {
        g_requested_page = -1;
        g_inner_modal = false;
    }
    g_events.clear();
    if (open) {
        g_clear_input = true;
        g_dlc_stale = true;
        g_games_stale = true;
        g_save_stale = true;
    }
    std::fprintf(stderr, "[ps4gpu] settings menu %s\n", open ? "opened" : "closed");
}

// The settings menu or the quit prompt owns the input: the game gets neutral pad input.
bool InputActive() {
    return g_open.load() || g_quit_prompt.load();
}

void SetQuitPromptLocked(bool open) {
    if (g_quit_prompt.load() == open) {
        return;
    }
    const bool was_active = InputActive();
    g_quit_prompt = open;
    NotifyInputLocked(was_active);
    g_events.clear();
    if (open) {
        g_clear_input = true;
    }
    std::fprintf(stderr, "[ps4gpu] quit prompt %s\n", open ? "opened" : "closed");
}

void QueueLocked(const InputEvent& event) {
    if (InputActive() && g_events.size() < 4096) {
        g_events.push_back(event);
    }
}

void InitImGui(const Vulkan::Instance& instance, vk::Format format, u32 frames_in_flight) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    // The menu navigates itself; ImGui only reports keys (with its repeat: 0.4 s, then every 0.1 s).
    io.ConfigFlags &= ~(ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad);
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.BackendPlatformName = "ps4gpu_menu";
    io.KeyRepeatDelay = 0.4f;
    io.KeyRepeatRate = 0.1f;

    const auto add_font = [&io](const unsigned char* data, unsigned size, bool merge) {
        ImFontConfig config;
        config.FontDataOwnedByAtlas = true;
        config.MergeMode = merge;
        ImFont* font = io.Fonts->AddFontFromMemoryCompressedTTF(data, static_cast<int>(size), kBaseFontPx, &config);
        if (!font) {
            std::fprintf(stderr, "[ps4gpu] FATAL menu font could not be loaded\n");
            std::abort();
        }
        return font;
    };
    io.FontDefault = add_font(ps4gpu_menu_text_compressed_data, ps4gpu_menu_text_compressed_size, false);
    add_font(ps4gpu_menu_font_compressed_data, ps4gpu_menu_font_compressed_size, true);
    g_render.heading = add_font(ps4gpu_menu_heading_compressed_data, ps4gpu_menu_heading_compressed_size, false);

    ImGuiStyle& style = ImGui::GetStyle();
    ps4gpu_theme::ApplyStyle(style);
    style.FontSizeBase = kBaseFontPx;

    g_render.format = format;
    g_render.formats[0] = format;
    ImGui::Vulkan::InitInfo info{
        .instance = instance.GetInstance(),
        .physical_device = instance.GetPhysicalDevice(),
        .device = instance.GetDevice(),
        .queue_family = instance.GetPresentQueueFamilyIndex(),
        .queue = instance.GetPresentQueue(),
        .image_count = std::max<u32>(frames_in_flight, 2),
        .min_allocation_size = 1024 * 1024,
        .pipeline_cache = {},
        .subpass = 0,
        .pipeline_rendering_create_info =
            vk::PipelineRenderingCreateInfoKHR{
                .colorAttachmentCount = 1,
                .pColorAttachmentFormats = g_render.formats.data(),
            },
        .allocator = nullptr,
        .check_vk_result_fn = CheckVk,
    };
    if (!ImGui::Vulkan::Init(info)) {
        std::fprintf(stderr, "[ps4gpu] FATAL menu renderer initialization failed\n");
        std::abort();
    }
    g_render.last = std::chrono::steady_clock::now();
    g_render.initialized = true;
    std::fprintf(stderr, "[ps4gpu] settings menu renderer ready (Dear ImGui %s, %s)\n",
                 IMGUI_VERSION, vk::to_string(format).c_str());
}

void DrainInput(ImGuiIO& io) {
    std::vector<InputEvent> events;
    bool clear;
    {
        std::scoped_lock lk{g_mutex};
        events.swap(g_events);
        clear = g_clear_input;
        g_clear_input = false;
    }
    if (clear) {
        io.ClearInputKeys();
        io.ClearInputMouse();
        g_render.opened = true;
    }
    for (const auto& e : events) {
        switch (e.type) {
        case InputEvent::Key:
            io.AddKeyEvent(static_cast<ImGuiKey>(e.key), e.down);
            if (e.down && e.key != ImGuiKey_Escape) {
                g_source = static_cast<int>(Source::Keyboard);
            }
            break;
        case InputEvent::PadKey:
            io.AddKeyEvent(static_cast<ImGuiKey>(e.key), e.down);
            if (e.down) {
                g_source = static_cast<int>(Source::Pad);
            }
            break;
        case InputEvent::Char:
            io.AddInputCharacter(static_cast<unsigned int>(e.key));
            g_source = static_cast<int>(Source::Keyboard);
            break;
        case InputEvent::PadAnalog:
            io.AddKeyAnalogEvent(static_cast<ImGuiKey>(e.key), e.down, e.x);
            if (e.down) {
                g_source = static_cast<int>(Source::Pad);
            }
            break;
        case InputEvent::MousePos: {
            g_render.touch_source = e.key != 0;
            if (e.x < 0.f || e.y < 0.f) {
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
                break;
            }
            const ImVec2 p(e.x * io.DisplaySize.x, e.y * io.DisplaySize.y);
            const ImVec2 was = io.MousePos;
            io.AddMousePosEvent(p.x, p.y);
            // A pointer that rests does not take the prompts from the keyboard or a controller.
            if (g_render.touch_source || !ImGui::IsMousePosValid(&was) || std::fabs(was.x - p.x) + std::fabs(was.y - p.y) > 2.f) {
                g_source = static_cast<int>(g_render.touch_source ? Source::Touch : Source::Mouse);
            }
            break;
        }
        case InputEvent::MouseButton:
            io.AddMouseButtonEvent(e.key, e.down);
            if (e.down) {
                g_source = static_cast<int>(g_render.touch_source ? Source::Touch : Source::Mouse);
            }
            break;
        case InputEvent::Wheel:
            io.AddMouseWheelEvent(0.f, e.y);
            g_source = static_cast<int>(Source::Mouse);
            break;
        }
    }
}

// Present thread: the result of the last change, shown on the help line (errors stay until the next change).
struct Status {
    std::string text;
    bool error = false;
    double at = -1.0; // seconds (UI clock) when it was set
};
Status g_status;
double g_ui_time = 0.0; // seconds since the renderer started (UI clock)

void SetStatus(std::string text, bool error) {
    g_status.text = std::move(text);
    g_status.error = error;
    g_status.at = g_ui_time;
}

// Applies a changed setting: overlay and cap here, the rest (HUD, saving) by the host.
void Commit(HostCopy& host, const Ps4GpuMenuSettings& next) {
    ps4gpu_set_perf_overlay(next.show_fps_counter);
    ps4gpu_set_frame_cap(static_cast<uint32_t>(next.frame_rate_cap));
    ps4gpu_set_scaling(next.scaling_filter, next.sharpness);
    ps4gpu_set_anisotropy(next.anisotropy);
    ps4gpu_set_post_aa(next.anti_aliasing);
    host.settings = next;
    {
        std::scoped_lock lk{g_mutex};
        g_host.settings = next;
    }
    char error[512] = "";
    if (!host.on_change) {
        SetStatus("Applied for this run only: no settings file is attached.", true);
    } else if (host.on_change(&next, error, sizeof(error), host.user) != 0) {
        SetStatus(host.config_error.empty() ? std::string("Not saved: ") + error
                                            : std::string("Applied for this run only: the settings file has an error."),
                  true);
    } else {
        SetStatus("Saved", false);
    }
    std::fprintf(stderr,
                 "[ps4gpu] menu settings: showFpsCounter=%d metalHud=%d frameRateCap=%d isPS4Pro=%d "
                 "renderHeight=%d mouse=%d (%s)\n",
                 next.show_fps_counter, next.metal_hud, next.frame_rate_cap, next.is_ps4_pro,
                 next.render_height, next.game_mouse,
                 g_status.error ? g_status.text.c_str() : ("saved to " + host.config_path).c_str());
    std::fprintf(stderr,
                 "[ps4gpu] menu graphics: scalingFilter=%d sharpness=%d anisotropicFiltering=%d "
                 "antiAliasing=%d pauseButton=%d touchControls=%d buttonIcons=%d menuLook=%d skipIntro=%d fullscreen=%d "
                 "windowHeight=%d\n",
                 next.scaling_filter, next.sharpness, next.anisotropy, next.anti_aliasing,
                 next.pause_button, next.touch_controls, next.button_icons, next.menu_look, next.skip_intro, next.fullscreen,
                 next.window_height);
}

// Present thread only: the folder snapshots (taken when the menu opens and after a save) and the text that
// the folder fields edit.
Ps4GpuSaveView g_save_view;
char g_save_edit[1024] = "";
Ps4GpuDlcView g_dlc_view;
char g_dlc_edit[1024] = "";
// The Controls page snapshot (large; taken every frame the menu is open: the prompts follow its labels).
Ps4GpuControlsView g_controls_view;
bool g_controls_valid = false;
Ps4GpuMenuActions g_actions;
void (*g_games_view)(Ps4GpuGamesView*) = nullptr; // the game's (set under g_mutex)
Ps4GpuGamesView g_games;
bool g_games_known = false;
void (*g_progress_view)(Ps4GpuProgressView*) = nullptr; // the game's (set under g_mutex)
void (*g_progress_run)(int) = nullptr;
Ps4GpuProgressView g_progress;
int g_progress_armed = -1;       // the action that waits for its second press
double g_progress_armed_at = 0.0;
void (*g_cross_view)(Ps4GpuCrossSaveView*) = nullptr; // the game's (set under g_mutex)
void (*g_cross_run)(int, const char*) = nullptr;
char g_server_edit[256] = "";
char g_code_edit[32] = "";
double g_unlink_armed_at = -100.0;
bool g_code_shown = false; // the link code is hidden again with the page
constexpr double kProgressConfirm = 4.0; // s

// ---- Over the game image while the menu is closed: the pause button and hold progress ----

// The game image in the drawable: the largest centred 16:9 rectangle of the image area (the presenter's
// FitImage into Ps4Gpu::ImageArea), and drawable pixels per layout unit (the game lays out in 960x540).
struct ImageRect {
    float x, y, scale;
};
ImageRect GameImageRect(vk::Extent2D extent) {
    const vk::Rect2D area = Ps4Gpu::ImageArea(extent);
    const float w = static_cast<float>(area.extent.width), h = static_cast<float>(area.extent.height);
    float iw = w, ih = w * 9.f / 16.f;
    if (ih > h) {
        ih = h;
        iw = h * 16.f / 9.f;
    }
    return {static_cast<float>(area.offset.x) + (w - iw) * 0.5f,
            static_cast<float>(area.offset.y) + (h - ih) * 0.5f, iw / 960.f};
}

float FreshValue(const std::atomic<float>& value, const std::atomic<uint64_t>& stamp, uint64_t now) {
    const uint64_t at = stamp.load();
    return at != 0 && now - at < kOverlayStaleUs ? value.load() : -1.f;
}

bool PauseButtonShown(uint64_t now) {
    const uint64_t at = g_pause_stamp_us.load();
    return g_pause_visible.load() && at != 0 && now - at < kOverlayStaleUs;
}

// Something to draw over the game image this frame (the menu and the quit prompt are closed).
bool GestureOverlayWanted() {
    const uint64_t now = NowUs();
    return PauseButtonShown(now) || FreshValue(g_hold_progress, g_hold_stamp_us, now) >= 0.f ||
           FreshValue(g_chord_progress, g_chord_stamp_us, now) >= 0.f;
}

// The pause button: a replica of the OPTIONS icon of the game's own button legend (keyHelp; drawn,
// not loaded: see runtime/gpu/README.md): a black rounded label with "OPTIONS" in white, a small
// white upright button below its centre with a black outline, a light outer edge. Semi-transparent
// until a finger or the mouse is on it; a long press fills the label with the game's target cyan.
void DrawPauseButton(ImDrawList* dl, const ImageRect& r, bool pressed, float hold) {
    const float u = r.scale;
    auto at = [&r](float lx, float ly) { return ImVec2(r.x + lx * r.scale, r.y + ly * r.scale); };
    const float a = pressed ? 0.95f : 0.55f;
    auto col = [a](int red, int green, int blue) {
        return IM_COL32(red, green, blue, static_cast<int>(255.f * a));
    };
    const float cx = PS4GPU_PAUSE_BUTTON_X + g_pause_shift.load();
    const float top = PS4GPU_PAUSE_BUTTON_Y - PS4GPU_PAUSE_BUTTON_H * 0.5f;
    const float bottom = top + PS4GPU_PAUSE_BUTTON_H;
    const float lw = PS4GPU_PAUSE_BUTTON_W, lh = 16.f; // label
    const float bw = 11.f, bh = 15.f;                  // button below it
    const ImVec2 l0 = at(cx - lw * 0.5f, top), l1 = at(cx + lw * 0.5f, top + lh);
    const ImVec2 b0 = at(cx - bw * 0.5f, bottom - bh), b1 = at(cx + bw * 0.5f, bottom);
    const float lr = lh * 0.5f * u, br = bw * 0.45f * u;
    const float edge = 1.6f * u, line = 1.1f * u;
    auto grow = [](ImVec2 p, float d) { return ImVec2(p.x + d, p.y + d); };
    auto themed = [&col](unsigned rgb) {
        return col(static_cast<int>(rgb >> 16 & 255), static_cast<int>(rgb >> 8 & 255), static_cast<int>(rgb & 255));
    };
    const ImU32 light = themed(PS4_UI_WHITE), black = themed(PS4_UI_INK), white = themed(PS4_UI_WHITE);
    // Light edge around both shapes, then the button (behind the label), then the label.
    dl->AddRectFilled(grow(b0, -edge - line), grow(b1, edge + line), light, br + edge + line);
    dl->AddRectFilled(grow(l0, -edge), grow(l1, edge), light, lr + edge);
    dl->AddRectFilled(grow(b0, -line), grow(b1, line), black, br + line);
    dl->AddRectFilled(b0, b1, pressed && hold < 0.f ? themed(PS4_UI_ORANGE) : white, br);
    dl->AddRectFilled(l0, l1, black, lr);
    if (hold >= 0.f) {
        // Long press: the label fills from the left; the menu opens when it is full.
        const float fx = l0.x + (l1.x - l0.x) * std::min(hold, 1.f);
        dl->PushClipRect(l0, ImVec2(fx, l1.y), true);
        dl->AddRectFilled(l0, l1, themed(PS4_UI_SKY), lr);
        dl->PopClipRect();
    }
    ImFont* font = ImGui::GetFont();
    const char* text = "OPTIONS";
    float size = lh * 0.72f * u;
    ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.f, text);
    const float room = (lw - lh * 0.6f) * u;
    if (ts.x > room) {
        size *= room / ts.x;
        ts = font->CalcTextSizeA(size, FLT_MAX, 0.f, text);
    }
    const ImVec2 tp(std::floor((l0.x + l1.x - ts.x) * 0.5f), std::floor((l0.y + l1.y - ts.y) * 0.5f));
    dl->AddText(font, size, tp, white, text);
    dl->AddText(font, size, ImVec2(tp.x + std::max(0.6f, 0.04f * size), tp.y), white, text); // bold
}

// Progress of a hold that opens this menu (two fingers, L3+R3): a small bar at the top centre.
void DrawHoldProgress(ImDrawList* dl, const ImageRect& r, float progress) {
    const float u = r.scale;
    const ImVec2 p0(r.x + 400.f * u, r.y + 8.f * u), p1(r.x + 560.f * u, r.y + 32.f * u);
    const float round = 12.f * u;
    dl->AddRectFilled(p0, p1, ps4gpu_theme::Color32(PS4_UI_INK, 0xd0), round);
    dl->PushClipRect(p0, ImVec2(p0.x + (p1.x - p0.x) * std::min(progress, 1.f), p1.y), true);
    dl->AddRectFilled(p0, p1, ps4gpu_theme::Color32(PS4_UI_SKY, 0xe8), round);
    // The amber edge shows the progress by shape as well as by the fill.
    dl->AddRectFilled(ImVec2(p0.x, p1.y - 3.f * u), p1, ps4gpu_theme::Color32(PS4_UI_ORANGE));
    dl->PopClipRect();
    ImFont* font = ImGui::GetFont();
    const char* text = "Settings";
    const float size = 15.f * u;
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.f, text);
    dl->AddText(font, size, ImVec2(std::floor((p0.x + p1.x - ts.x) * 0.5f), std::floor((p0.y + p1.y - ts.y) * 0.5f)),
                IM_COL32(0xff, 0xff, 0xff, 0xff), text);
}

void DrawGestureOverlay(vk::Extent2D extent) {
    const uint64_t now = NowUs();
    const ImageRect r = GameImageRect(extent);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (PauseButtonShown(now)) {
        DrawPauseButton(dl, r, g_pause_pressed.load(), g_pause_hold.load());
    }
    const float hold = std::max(FreshValue(g_hold_progress, g_hold_stamp_us, now),
                                FreshValue(g_chord_progress, g_chord_stamp_us, now));
    if (hold >= 0.f) {
        DrawHoldProgress(dl, r, hold);
    }
}

// ---- The settings menu ----

#if defined(__APPLE__) && TARGET_OS_IPHONE
constexpr bool kIos = true;
#else
constexpr bool kIos = false;
#endif
#if defined(__APPLE__) && !TARGET_OS_IPHONE
constexpr bool kMac = true;
#else
constexpr bool kMac = false;
#endif

namespace ui {
using namespace ps4gpu_draw;

constexpr int PageCount = PS4GPU_MENU_PAGE_COUNT;
constexpr const char* PageNames[PageCount] = {"GAMES", "DISPLAY", "SYSTEM", "PROGRESS", "CROSS-SAVE", "CONTROLS", "DLC"};

// Layout units (docs/dev/ui-design.md): the drawable is a canvas at least 1280 units wide or 720 high.
constexpr float kHeaderH = 76.f, kBarH = 56.f, kRowH = 54.f, kSectionH = 44.f, kBindHeaderH = 40.f, kNavW = 208.f;
// A narrow canvas (a screen held upright) has the pages in a line below the header and the list in its whole width.
constexpr float kNarrow = 1100.f, kTabsH = 58.f, kStacked = 38.f; // a row whose value is below its label is this much higher

enum class RowKind { Section, Toggle, Choice, Slider, Action, Field, Info, BindHeader, Binding };

struct Row {
    RowKind kind = RowKind::Info;
    std::string label;
    std::string value;          // Info and Action: the text at the row's end; Field: the placeholder
    std::string note;           // help line while the row has the focus (consequences only)
    bool warning = false;       // the note is a warning (yellow)
    bool locked = false;        // fixed by an environment variable for this run
    bool dim = false;           // has no effect now (sharpness without FSR)
    bool primary = false;       // Action: the amber button of the page
    bool path = false;          // Info: a path, shortened at its start
    bool on = false;            // Toggle
    std::vector<std::string> options; // Choice
    std::vector<bool> allowed;  // Choice: selectable options (empty: all)
    int index = 0;              // Choice: the option; Slider: the value
    int min = 0, max = 0;       // Slider
    int default_value = -1;     // Toggle, Choice, Slider: Square restores it (-1: none)
    std::function<void(int)> set;       // Toggle (0/1), Choice (option), Slider (value)
    std::function<void()> activate;     // Action
    int field = -1;             // Field: 0 save folder, 1 DLC folder, 2 cross-save server, 3 link code
    int bind = -1;              // Binding: the Controls view row
    int game = -1;              // Action: a button of this game on the Games page, or its add-ons on the DLC page
    int open = -1;              // Action: its rows are listed below it (1) or not (0)
    bool stacked = false;       // narrow canvas: the value has no room beside the label and is below it
};

bool Focusable(const Row& r) {
    return r.kind != RowKind::Section && r.kind != RowKind::BindHeader;
}

enum class HitKind { Row, ArrowLeft, ArrowRight, SwitchOn, SwitchOff, Track, Tab, PagePrev, PageNext, Prompt, DialogButton, Cell };
struct Hit {
    ImVec2 a, b; // pixels
    HitKind kind;
    int i = 0, j = 0;
    bool Contains(ImVec2 p) const { return p.x >= a.x && p.x < b.x && p.y >= a.y && p.y < b.y; }
};

enum PromptAct { PChange, PConfirm, PSquare, PTriangle, PPages, PBack };
struct Prompt {
    PromptAct act;
    std::string label;
};

// Semantic input of one frame.
struct Input {
    bool up = false, down = false, left = false, right = false;
    bool confirm = false, back = false, square = false, triangle = false;
    bool prev = false, next = false, backspace = false, enter = false;
    int dialog_click = -1; // a dialog button was clicked or tapped
};

enum class Dialog { None, Restart };

struct State {
    int page = 0;
    std::array<int, PageCount> focus{};
    int bind_col = 0;               // Controls table: 0 keyboard, 1 controller
    float scroll = 0.f, scroll_target = 0.f, velocity = 0.f; // units
    float band = -1.f;              // focus band, list units (animated)
    double open_t = -10.0, page_t = -10.0, dialog_t = -10.0;
    int page_dir = 0;
    Dialog dialog = Dialog::None;
    int dialog_focus = 0;
    int editing = -1;               // the field being typed (Row::field), -1 none
    std::string edit_backup;
    bool question_up = false;       // the Controls conflict question was shown last frame
    bool capture_up = false;
    // Pointer: a press, a possible drag (scroll, or a slider track), the release that clicks.
    bool down = false, dragging = false, on_track = false;
    ImVec2 press{};
    Hit pressed{};
    bool has_pressed = false;
    float drag_scroll = 0.f, drag_last = 0.f;
    std::vector<Hit> hits;          // this frame's targets, topmost last (used by the next frame)
    float list_top = 0.f, list_bottom = 0.f;
    bool close = false, close_by_pad = false;
    int dlc_from = -1;              // the Games page asked for this game's add-ons: put the focus there
    unsigned dlc_open = 0;          // DLC page: bit of each game whose add-ons are listed
    std::vector<ImVec4> cards;      // Games page: where each row's button was drawn (units)
    bool keep_visible = false;      // a key or button moved the focus: scroll it into view
};
State g_ui;

// Per-frame drawing context: units to pixels.
struct Frame {
    ImDrawList* dl = nullptr;
    ImFont* font = nullptr;
    ImFont* heading = nullptr;
    float s = 1.f;              // pixels per unit
    float cw = 1280.f, ch = 720.f; // canvas, units
    float x0 = 24.f, x1 = 1256.f;  // content edges inside the safe insets, units
    bool touch = false;
    bool narrow = false;        // higher than wide, without room for the pages beside the list
    float bar = kBarH;          // height of the bottom bar
    Source source = Source::Keyboard;
    GlyphStyle style = GlyphStyle::PlayStation;
    ImVec2 P(float x, float y) const { return ImVec2(x * s, y * s); }
    float U(float v) const { return v * s; }
    float TextW(float size, const char* t) const { return TextSize(font, size * s, t).x / s; }
    void Label(float size, float x, float y, ImU32 col, const char* t, bool bold = false, float outline = 0.f,
               float alpha = 1.f) const {
        Text(dl, font, size * s, P(x, y), col, t, outline * s, Col(PS4_UI_INK, alpha), bold);
    }
    float HeadW(float size, const char* t) const { return TextSize(heading, size * s, t).x / s; }
    // A heading; y is the middle of its capitals.
    void Head(float size, float x, float y, ImU32 col, const char* t, float outline = 0.f, float alpha = 1.f) const {
        Text(dl, heading, size * s, P(x, y - size * 0.54f), col, t, outline * s, Raw(PS4_UI_INK, alpha));
    }
};

// The settings menu looks like the chosen menus ([display] menuLook).
bool LookIsP5(const HostCopy& host) {
    return host.settings.menu_look ? host.settings.menu_look == 2 : host.title.find("Persona 5") != std::string::npos;
}

Frame MakeFrame(vk::Extent2D extent) {
    Frame f;
    const float w = static_cast<float>(extent.width), h = static_cast<float>(extent.height);
    const float ppp = PixelsPerPoint(h);
    f.s = std::max(0.25f, std::min(w / 1280.f, h / 720.f));
    float inset_l = 0.f, inset_r = 0.f;
    if (ppp > 0.f) {
        f.touch = true;
        f.s = std::max(f.s, 0.85f * ppp); // a 54 unit row is at least 46 points
        inset_l = g_inset_left.load() * ppp / f.s;
        inset_r = g_inset_right.load() * ppp / f.s;
    }
    f.cw = w / f.s;
    f.ch = h / f.s;
    f.narrow = f.ch > f.cw && f.cw < kNarrow;
    f.x0 = std::max(28.f, inset_l + 14.f);
    f.x1 = f.cw - std::max(28.f, inset_r + 14.f);
    f.dl = ImGui::GetForegroundDrawList();
    f.font = ImGui::GetFont();
    f.heading = g_render.heading;
    f.source = static_cast<Source>(g_source.load());
    if (f.touch && f.source == Source::Mouse) {
        f.source = Source::Touch; // a pointer on a touch screen is a finger
    }
    if (f.narrow && f.source != Source::Touch) {
        f.bar = kBarH + 34.f; // the help text above the prompts
    }
    return f;
}

GlyphStyle PadStyle(const HostCopy& host) {
    if (host.settings.button_icons == 1) {
        return GlyphStyle::PlayStation;
    }
    if (host.settings.button_icons == 2) {
        return GlyphStyle::Xbox;
    }
    return g_controls_valid && !g_controls_view.playstation_labels ? GlyphStyle::Xbox : GlyphStyle::PlayStation;
}

// ---- Rows of the pages ----

std::string LockNote(const HostCopy& host, unsigned bit) {
    if (!(host.env_mask & bit)) {
        return {};
    }
    for (int i = 0; i < PS4GPU_MENU_ENV_COUNT; ++i) {
        if (bit == (1u << i)) {
            return "Set by " + (host.env_names[i].empty() ? std::string("an environment variable") : host.env_names[i]) +
                   " for this run.";
        }
    }
    return "Set by an environment variable for this run.";
}

Row Section(std::string label) {
    Row r;
    r.kind = RowKind::Section;
    r.label = std::move(label);
    return r;
}

Row Toggle(std::string label, bool on, std::function<void(int)> set, int default_value) {
    Row r;
    r.kind = RowKind::Toggle;
    r.label = std::move(label);
    r.on = on;
    r.set = std::move(set);
    r.default_value = default_value;
    return r;
}

Row Choice(std::string label, std::vector<std::string> options, int index, std::function<void(int)> set,
           int default_value) {
    Row r;
    r.kind = RowKind::Choice;
    r.label = std::move(label);
    r.options = std::move(options);
    r.index = std::clamp(index, 0, static_cast<int>(r.options.size()) - 1);
    r.set = std::move(set);
    r.default_value = default_value;
    return r;
}

Row Info(std::string label, std::string value, std::string note = {}) {
    Row r;
    r.kind = RowKind::Info;
    r.label = std::move(label);
    r.value = std::move(value);
    r.note = std::move(note);
    return r;
}

Row Action(std::string label, std::function<void()> activate, bool primary = false) {
    Row r;
    r.kind = RowKind::Action;
    r.label = std::move(label);
    r.activate = std::move(activate);
    r.primary = primary;
    return r;
}

template <size_t N>
int IndexOf(const int (&values)[N], int value, int fallback) {
    for (size_t i = 0; i < N; ++i) {
        if (values[i] == value) {
            return static_cast<int>(i);
        }
    }
    return fallback;
}

void (*RestartHandler())() {
    std::scoped_lock lk{g_mutex};
    return g_restart_handler;
}

// Launch-only settings that differ from this run (render resolution, PS4 Pro mode).
bool LaunchPending(const HostCopy& host, const Ps4GpuMenuSettings& next) {
    const int next_height = next.render_height ? next.render_height : (next.is_ps4_pro ? 2160 : 1080);
    const bool size_pending = host.render_size_known && next_height != host.render_height;
    const bool pro_pending = (next.is_ps4_pro != 0) != (host.ps4_pro_at_launch != 0);
    const bool shadows_pending = (next.full_shadows != 0) != (host.full_shadows_at_launch != 0);
    return size_pending || pro_pending || shadows_pending;
}

void AskRestart() {
    g_ui.dialog = Dialog::Restart;
    g_ui.dialog_focus = 0;
    g_ui.dialog_t = g_ui_time;
}

void AddRestart(const HostCopy& host, const Ps4GpuMenuSettings& next, std::vector<Row>& rows) {
    if (!LaunchPending(host, next) || !RestartHandler()) {
        return;
    }
    Row r = Action("Restart now to apply", [] {
        AskRestart();
    }, true);
    r.note = "The game boots again with the new settings.";
    rows.push_back(std::move(r));
}

const char* RestartNote(const HostCopy& host, const Ps4GpuMenuSettings& next) {
    return LaunchPending(host, next) && !RestartHandler() ? " Close and reopen the app to apply." : "";
}

// Settings that go together, from weak to strong hardware. High is the game as on the PS4.
struct Quality {
    const char* name;
    int render_height, game_anti_aliasing, anti_aliasing, depth_of_field, full_shadows, anisotropy;
};
constexpr Quality kQualities[] = {
    {"Low", 720, 0, 1, 0, 0, 0},
    {"Medium", 900, 0, 1, 1, 0, 0},
    {"High", 1080, 1, 0, 1, 1, 0},
    {"Ultra", 2160, 1, 0, 1, 1, 16},
};

int RenderHeight(const Ps4GpuMenuSettings& s) {
    return s.render_height ? s.render_height : (s.is_ps4_pro ? 2160 : 1080);
}

int QualityOf(const Ps4GpuMenuSettings& s) { // std::size(kQualities): none of them
    int i = 0;
    for (const auto& q : kQualities) {
        if (RenderHeight(s) == q.render_height && s.game_anti_aliasing == q.game_anti_aliasing &&
            s.anti_aliasing == q.anti_aliasing && s.depth_of_field == q.depth_of_field &&
            s.full_shadows == q.full_shadows && s.anisotropy == q.anisotropy) {
            break;
        }
        ++i;
    }
    return i;
}

void SetQuality(Ps4GpuMenuSettings& s, const Quality& q) {
    if (RenderHeight(s) != q.render_height) {
        s.render_height = q.render_height;
    }
    s.game_anti_aliasing = q.game_anti_aliasing;
    s.anti_aliasing = q.anti_aliasing;
    s.depth_of_field = q.depth_of_field;
    s.full_shadows = q.full_shadows;
    s.anisotropy = q.anisotropy;
}

void BuildDisplay(HostCopy& host, Ps4GpuMenuSettings& next, std::vector<Row>& rows) {
    rows.push_back(Section("Screen"));
    if (!kIos) {
        Row full = Toggle("Fullscreen", next.fullscreen != 0, [&next](int v) { next.fullscreen = v; }, 0);
        full.note = LockNote(host, PS4GPU_MENU_ENV_FULLSCREEN);
        full.locked = !full.note.empty();
        rows.push_back(std::move(full));
        static constexpr int heights[] = {0, 540, 720, 900, 1080, 1440};
        std::vector<std::string> names;
        std::vector<bool> allowed;
        for (int h : heights) {
            names.push_back(h ? std::to_string(h * 16 / 9) + "x" + std::to_string(h) : "Default");
            allowed.push_back(h == 0 || host.window_max_height <= 0 || h <= host.window_max_height);
        }
        Row size = Choice("Window size", names, IndexOf(heights, next.window_height, 0),
                          [&next](int v) { next.window_height = heights[v]; }, 0);
        size.allowed = allowed;
        size.note = LockNote(host, PS4GPU_MENU_ENV_WINDOW_HEIGHT);
        size.locked = !size.note.empty();
        rows.push_back(std::move(size));
    }
    static constexpr int caps[] = {30, 60, 120, 240};
    Row cap = Choice("Frame rate", {"30", "60", "120", "240"}, IndexOf(caps, next.frame_rate_cap, 1),
                     [&next](int v) { next.frame_rate_cap = caps[v]; }, 1);
    cap.note = LockNote(host, PS4GPU_MENU_ENV_FRAME_RATE_CAP);
    cap.locked = !cap.note.empty();
    if (!cap.locked) {
        cap.note = "120 and 240 apply during songs, menus run at 60. 30 saves battery.";
    }
    rows.push_back(std::move(cap));
    Row fps = Toggle("FPS counter", next.show_fps_counter != 0, [&next](int v) { next.show_fps_counter = v; }, 0);
    fps.note = LockNote(host, PS4GPU_MENU_ENV_SHOW_FPS_COUNTER);
    fps.locked = !fps.note.empty();
    rows.push_back(std::move(fps));
    if (kMac) {
        // iOS never enables Apple's Metal HUD (decision 0009); Linux has none.
        Row hud = Toggle("Metal HUD", next.metal_hud != 0, [&next](int v) { next.metal_hud = v; }, 0);
        hud.note = LockNote(host, PS4GPU_MENU_ENV_METAL_HUD);
        hud.locked = !hud.note.empty();
        if (!hud.locked && !host.metal_hud_live) {
            hud.note = "Turning it on takes effect after a restart.";
        }
        rows.push_back(std::move(hud));
    }
    rows.push_back(Choice("Pause button", {"Automatic", "On", "Off"}, next.pause_button,
                          [&next](int v) { next.pause_button = v; }, 0));
    if (kIos) {
        rows.push_back(Choice("Touch controls", {"Automatic", "Always", "Off"}, next.touch_controls,
                              [&next](int v) { next.touch_controls = v; }, 0));
    }
    rows.push_back(Choice("Button icons", {"Automatic", "PlayStation", "Xbox"}, next.button_icons,
                          [&next](int v) { next.button_icons = v; }, 0));

    rows.push_back(Section("Graphics"));
    {
        std::vector<std::string> names;
        for (const auto& q : kQualities) {
            names.emplace_back(q.name);
        }
        names.emplace_back("Custom");
        std::vector<bool> allowed(names.size(), true);
        allowed.back() = false; // follows from the rows below
        Row quality = Choice("Quality", names, QualityOf(next),
                             [&next](int v) {
                                 if (v < static_cast<int>(std::size(kQualities))) {
                                     SetQuality(next, kQualities[v]);
                                 }
                             },
                             2);
        quality.allowed = allowed;
        quality.note = LockNote(host, PS4GPU_MENU_ENV_RENDER_HEIGHT);
        quality.locked = !quality.note.empty();
        if (!quality.locked) {
            quality.note = std::string("Sets the rows below. High is the game as on the PS4.") + RestartNote(host, next);
        }
        rows.push_back(std::move(quality));
    }
    std::vector<std::string> sizes{next.is_ps4_pro ? "Game default (3840x2160)" : "Game default (1920x1080)"};
    int size_index = 0;
    for (int h = 540, i = 1; h <= 2160; h += 180, ++i) {
        sizes.push_back(std::to_string(h * 16 / 9) + "x" + std::to_string(h));
        if (h == next.render_height) {
            size_index = i;
        }
    }
    Row res = Choice("Render resolution", sizes, size_index,
                     [&next](int v) { next.render_height = v == 0 ? 0 : 540 + (v - 1) * 180; }, 0);
    res.note = LockNote(host, PS4GPU_MENU_ENV_RENDER_HEIGHT);
    res.locked = !res.note.empty();
    if (!res.locked) {
        char note[160];
        if (!host.render_size_known) {
            std::snprintf(note, sizeof(note), "This build cannot change the render size.");
        } else {
            std::snprintf(note, sizeof(note), "Applies when the game restarts. This run: %dx%d.%s", host.render_width,
                          host.render_height, RestartNote(host, next));
        }
        res.note = note;
    }
    rows.push_back(std::move(res));
    rows.push_back(Choice("Scaling filter", {"Linear", "FSR 1"}, next.scaling_filter,
                          [&next](int v) { next.scaling_filter = v; }, 0));
    Row sharp;
    sharp.kind = RowKind::Slider;
    sharp.label = "Sharpness";
    sharp.min = 0;
    sharp.max = 10;
    sharp.index = std::clamp(next.sharpness, 0, 10);
    sharp.set = [&next](int v) { next.sharpness = v; };
    sharp.default_value = 8;
    sharp.dim = next.scaling_filter != 1;
    if (sharp.dim) {
        sharp.note = "Sharpness applies with FSR 1.";
    }
    rows.push_back(std::move(sharp));
    static constexpr int aniso[] = {0, 2, 4, 8, 16};
    rows.push_back(Choice("Anisotropic filtering", {"Game", "2\xc3\x97", "4\xc3\x97", "8\xc3\x97", "16\xc3\x97"},
                          IndexOf(aniso, next.anisotropy, 0), [&next](int v) { next.anisotropy = aniso[v]; }, 0));
    // Two settings in one row: the game's own is the better one, FXAA costs a fraction of it.
    Row aa = Choice("Anti-aliasing", {"Off", "FXAA", "Game", "Game + FXAA"}, next.game_anti_aliasing * 2 + next.anti_aliasing,
                    [&next](int v) {
                        next.game_anti_aliasing = v / 2;
                        next.anti_aliasing = v % 2;
                    },
                    2);
    aa.note = "Smooth edges. FXAA is the lighter one, for weaker hardware.";
    rows.push_back(std::move(aa));
    Row blur = Toggle("Depth of field", next.depth_of_field != 0, [&next](int v) { next.depth_of_field = v; }, 1);
    blur.note = "Blurs what the camera does not look at.";
    rows.push_back(std::move(blur));
    Row shadows = Choice("Shadows", {"Half size", "Full size"}, next.full_shadows,
                         [&next](int v) { next.full_shadows = v; }, 1);
    shadows.note = std::string("Applies when the game restarts.") + RestartNote(host, next);
    rows.push_back(std::move(shadows));
    AddRestart(host, next, rows);
}

// Host action rows of a page, each under its section (an existing section of the page, or a new one at the end).
void AddHostActions(const HostCopy& host, int page, std::vector<Row>& rows) {
    if (!host.actions_view || !host.action) {
        return;
    }
    for (int i = 0; i < g_actions.count && i < PS4GPU_MENU_MAX_ACTIONS; ++i) {
        const auto& item = g_actions.items[i];
        if (item.page != page) {
            continue;
        }
        Row r = Action(item.label, [&host, i] {
            std::fprintf(stderr, "[ps4gpu] settings action %d\n", i);
            host.action(i, host.actions_user);
        });
        r.value = item.value;
        r.path = std::strchr(item.value, '/') != nullptr;
        r.dim = item.disabled != 0;
        size_t at = rows.size();
        if (item.section[0]) {
            const auto section = std::find_if(rows.begin(), rows.end(), [&item](const Row& row) {
                return row.kind == RowKind::Section && row.label == item.section;
            });
            if (section == rows.end()) {
                rows.push_back(Section(item.section));
                at = rows.size();
            } else {
                at = static_cast<size_t>(section - rows.begin()) + 1;
                while (at < rows.size() && rows[at].kind != RowKind::Section) {
                    ++at;
                }
            }
        }
        rows.insert(rows.begin() + static_cast<long>(at), std::move(r));
    }
}

void BuildSystem(HostCopy& host, Ps4GpuMenuSettings& next, std::vector<Row>& rows) {
    rows.push_back(Section("Game"));
    Row look = Choice("Menus", {"This game's", "Persona 3", "Persona 5"}, next.menu_look,
                      [&next](int v) { next.menu_look = v; }, 0);
    look.note = "The main menu, song list and other menus. The other game's need its files. The main menu changes to them.";
    rows.push_back(std::move(look));
    Row skip = Toggle("Skip intro", next.skip_intro != 0, [&next](int v) { next.skip_intro = v; }, 0);
    skip.note = "Applies on next launch.";
    rows.push_back(std::move(skip));
    Row pro = Toggle("PS4 Pro mode", next.is_ps4_pro != 0, [&next](int v) { next.is_ps4_pro = v; }, 0);
    pro.note = LockNote(host, PS4GPU_MENU_ENV_IS_PS4_PRO);
    pro.locked = !pro.note.empty();
    if (!pro.locked) {
        pro.note = std::string("Applies when the game restarts. This run: ") +
                   (host.ps4_pro_at_launch ? "PS4 Pro." : "base PS4.") + RestartNote(host, next);
    }
    rows.push_back(std::move(pro));
    AddRestart(host, next, rows);

    rows.push_back(Section("Saves"));
    if (host.save_view && host.save_set_folder) {
        if (g_save_stale.exchange(false)) {
            std::memset(&g_save_view, 0, sizeof(g_save_view));
            host.save_view(&g_save_view, host.save_user);
            if (g_ui.editing != 0) {
                std::snprintf(g_save_edit, sizeof(g_save_edit), "%s", g_save_view.folder_value);
            }
        }
        if (!host.no_typed_folders) {
            Row field;
            field.kind = RowKind::Field;
            field.label = "Save folder";
            field.value = "Default";
            field.field = 0;
            field.note = LockNote(host, PS4GPU_MENU_ENV_SAVE_FOLDER);
            if (field.note.empty() && g_save_view.env_fixed) {
                field.note = "Set by PS4_SAVEDATA_DIR for this run.";
            }
            field.locked = !field.note.empty();
            if (!field.locked) {
                field.note = "Applies on next launch. Saves are not moved. Relative paths start beside config.toml.";
            }
            rows.push_back(std::move(field));
        }
        Row now = Info("This run saves to", g_save_view.folder, std::string("From ") + g_save_view.source + ".");
        now.path = true;
        rows.push_back(std::move(now));
    } else {
        rows.push_back(Info("Save folder", "Not available"));
    }
    AddHostActions(host, PS4GPU_MENU_PAGE_SYSTEM, rows);
    rows.push_back(Section("About"));
    if (!g_games_known) {
        rows.push_back(Info("Game", host.title.empty() ? "Unknown" : host.title));
    }
    Row file = Info("Settings file", host.config_path.empty() ? "None" : host.config_path);
    file.path = true;
    rows.push_back(std::move(file));
}

void BuildControls(HostCopy& host, Ps4GpuMenuSettings& next, std::vector<Row>& rows) {
    rows.push_back(Section("Input"));
    rows.push_back(Toggle("Mouse and touch in game menus", next.game_mouse != 0, [&next](int v) { next.game_mouse = v; }, 1));
    if (!host.controls_view || !host.controls_command || !g_controls_valid) {
        rows.push_back(Info("Controls", "Not available"));
        return;
    }
    Ps4GpuControlsView& view = g_controls_view;
    auto command = [&host](int cmd, int row, int device, int arg) {
        host.controls_command(cmd, row, device, arg, host.controls_user);
    };
    std::vector<std::string> choices;
    for (int i = 0; i < view.choice_count && i < PS4GPU_CONTROLS_MAX_CHOICES; ++i) {
        choices.emplace_back(view.choices[i]);
    }
    if (!choices.empty()) {
        Row choice = Choice("Controller", choices, view.choice, [command](int v) { command(PS4GPU_CONTROLS_CHOOSE, 0, 0, v); }, 0);
        choice.note = std::string("Now: ") + view.active;
        rows.push_back(std::move(choice));
    }
    Row header;
    header.kind = RowKind::BindHeader;
    header.label = "Button";
    rows.push_back(std::move(header));
    for (int i = 0; i < view.row_count && i < PS4GPU_CONTROLS_MAX_ROWS; ++i) {
        Row r;
        r.kind = RowKind::Binding;
        r.label = view.rows[i].label;
        r.bind = i;
        if (view.rows[i].conflict[0] || view.rows[i].conflict[1]) {
            r.note = "An input marked here also drives another button.";
            r.warning = true;
        }
        rows.push_back(std::move(r));
    }
    rows.push_back(Section("Reset"));
    rows.push_back(Action("Reset keyboard", [command] { command(PS4GPU_CONTROLS_RESET, 0, PS4GPU_CONTROLS_KEYBOARD, 0); }));
    rows.push_back(Action("Reset controller", [command] { command(PS4GPU_CONTROLS_RESET, 0, PS4GPU_CONTROLS_PAD, 0); }));
    rows.push_back(Action("Reset all", [command] { command(PS4GPU_CONTROLS_RESET, 0, -1, 0); }));
}

// ---- The games of this run ----

constexpr int kNumbers[PS4GPU_GAMES] = {3, 5, 4};
constexpr const char* kNames[PS4GPU_GAMES] = {"PERSONA 3", "PERSONA 5", "PERSONA 4"};
constexpr const char* kSubtitles[PS4GPU_GAMES] = {"DANCING IN MOONLIGHT", "DANCING IN STARLIGHT", "DANCING ALL NIGHT"};

bool Mounted(int game) { return g_games_known && g_games.games[game].state >= PS4GPU_GAME_ADDED; }

int RunningGame() {
    return g_games_known && g_games.games[PS4GPU_GAME_PERSONA5].state == PS4GPU_GAME_RUNNING ? PS4GPU_GAME_PERSONA5 : PS4GPU_GAME_PERSONA3;
}

void ReadGames(const HostCopy& host) {
    if (!g_games_stale.exchange(false)) {
        return;
    }
    void (*view)(Ps4GpuGamesView*);
    {
        std::scoped_lock lk{g_mutex};
        view = g_games_view;
    }
    std::memset(&g_games, 0, sizeof(g_games));
    g_games_known = view != nullptr;
    if (view) {
        view(&g_games);
    }
}

// Why a game is not there, and what to do.
const char* AbsentNote(int game) {
    switch (g_games.games[game].state) {
    case PS4GPU_GAME_UNSUPPORTED:
        return "Can be added to Persona 3 only.";
    case PS4GPU_GAME_NOT_USABLE:
        return kIos ? "Its files could not be used." : "Its folder could not be used. Check it in the launcher.";
    default:
        return kIos ? "Not set up in this app." : "Choose its folder in the launcher.";
    }
}

void SwitchPage(int page, int dir);

// The buttons of the Games page: each game's add-ons, and its menus if they are not in use.
void BuildGames(HostCopy& host, Ps4GpuMenuSettings& next, std::vector<Row>& rows) {
    if (!g_games_known) {
        rows.push_back(Info("Game", host.title.empty() ? "Unknown" : host.title));
        return;
    }
    const int running = RunningGame();
    const int look = next.menu_look ? next.menu_look - 1 : running; // whose menus are used
    for (int game = 0; game < PS4GPU_GAMES; ++game) {
        if (!Mounted(game)) {
            continue;
        }
        if (game != PS4GPU_GAME_PERSONA4 && look != game) {
            Row menus = Action("USE ITS MENUS", [&next, game, running] { next.menu_look = game == running ? 0 : game + 1; });
            menus.note = "The main menu, song list and other menus. The main menu changes to them.";
            menus.game = game;
            rows.push_back(std::move(menus));
        }
        if (game != running && g_games.games[game].dlc.entry_count == 0) {
            continue;
        }
        Row dlc = Action("SEE ITS DLC", [game] {
            g_ui.dlc_open = 1u << game;
            g_ui.dlc_from = game;
            SwitchPage(PS4GPU_MENU_PAGE_DLC, 1);
        });
        dlc.game = game;
        rows.push_back(std::move(dlc));
    }
}

// The add-ons' titles start with the games they are for, which the list says already.
std::string AddonTitle(const char* title) {
    for (const char* prefix : {"P3D/P5D: ", "P3D: ", "P5D: ", "P4D: "}) {
        if (std::strncmp(title, prefix, std::strlen(prefix)) == 0) {
            return title + std::strlen(prefix);
        }
    }
    return title[0] ? title : "(no title)";
}

void AddGamesDlc(std::vector<Row>& rows) {
    rows.push_back(Section("Add-ons"));
    for (int game = 0; game < PS4GPU_GAMES; ++game) {
        const Ps4GpuDlcView& dlc = g_games.games[game].dlc;
        const bool open = g_ui.dlc_open >> game & 1;
        Row head = Action(std::string("Persona ") + std::to_string(kNumbers[game]), [game] { g_ui.dlc_open ^= 1u << game; });
        head.game = game;
        head.open = open;
        head.value = !Mounted(game) ? "Not added" : std::to_string(dlc.entry_count);
        head.dim = !Mounted(game) || dlc.entry_count == 0;
        head.note = !Mounted(game)          ? AbsentNote(game)
                    : dlc.entry_count == 0 ? "No add-ons found. Each is a folder with sce_sys/param.sfo."
                                           : "";
        const bool list = open && !head.dim;
        rows.push_back(std::move(head));
        if (!list) {
            continue;
        }
        for (int i = 0; i < dlc.shown && i < PS4GPU_DLC_MAX_ENTRIES; ++i) {
            const auto& e = dlc.entries[i];
            Row r = Info(AddonTitle(e.title), std::strchr(e.title, '"') ? "Song" : "", e.content_id);
            rows.push_back(std::move(r));
        }
        if (dlc.entry_count > dlc.shown) {
            rows.push_back(Info("More add-ons", std::to_string(dlc.entry_count - dlc.shown), "All of them are listed to the game."));
        }
        if (dlc.skipped_count > 0) {
            rows.push_back(Info("Skipped folder entries", std::to_string(dlc.skipped_count),
                                "Each one is named in a WARNING line of the log at launch."));
        }
    }
}

void BuildDlc(HostCopy& host, std::vector<Row>& rows) {
    if (!host.dlc_view || !host.dlc_set_folder) {
        rows.push_back(Info("DLC", "Not available"));
        return;
    }
    if (g_dlc_stale.exchange(false)) {
        std::memset(&g_dlc_view, 0, sizeof(g_dlc_view));
        host.dlc_view(&g_dlc_view, host.dlc_user);
        if (g_ui.editing != 1) {
            std::snprintf(g_dlc_edit, sizeof(g_dlc_edit), "%s", g_dlc_view.folder_value);
        }
    }
    rows.push_back(Section("Folder"));
    if (!host.no_typed_folders) {
        Row field;
        field.kind = RowKind::Field;
        field.label = "DLC folder";
        field.value = "Default (addcont beside config.toml)";
        field.field = 1;
        field.note = LockNote(host, PS4GPU_MENU_ENV_DLC_FOLDER);
        if (field.note.empty() && g_dlc_view.env_fixed) {
            field.note = "Set by PS4_ADDCONT_DIR for this run.";
        }
        field.locked = !field.note.empty();
        if (!field.locked) {
            field.note = "Applies on next launch. Relative paths start beside config.toml.";
        }
        rows.push_back(std::move(field));
    }
    Row now = Info("This run reads", g_dlc_view.folder);
    now.path = true;
    if (g_dlc_view.error[0]) {
        now.note = g_dlc_view.error;
        now.warning = true;
    } else {
        now.note = std::string("From ") + g_dlc_view.source + (g_dlc_view.folder_exists ? "." : " (missing).");
    }
    rows.push_back(std::move(now));
    AddHostActions(host, PS4GPU_MENU_PAGE_DLC, rows);
    if (g_games_known) {
        AddGamesDlc(rows);
        return;
    }
    rows.push_back(Section("Add-ons (" + std::to_string(g_dlc_view.entry_count) + ")"));
    if (g_dlc_view.shown == 0) {
        rows.push_back(Info("No add-ons found", "", "Copy add-on folders, each with sce_sys/param.sfo, into the DLC folder."));
    }
    for (int i = 0; i < g_dlc_view.shown && i < PS4GPU_DLC_MAX_ENTRIES; ++i) {
        const auto& e = g_dlc_view.entries[i];
        rows.push_back(Info(e.title[0] ? e.title : "(no title)", e.content_id));
    }
    if (g_dlc_view.entry_count > g_dlc_view.shown) {
        rows.push_back(Info("More add-ons", std::to_string(g_dlc_view.entry_count - g_dlc_view.shown),
                            "All of them are listed to the game."));
    }
    if (g_dlc_view.skipped_count > 0) {
        rows.push_back(Info("Skipped folder entries", std::to_string(g_dlc_view.skipped_count),
                            "Each one is named in a WARNING line of the log at launch."));
    }
}

void BuildProgress(std::vector<Row>& rows) {
    void (*view)(Ps4GpuProgressView*);
    void (*run)(int);
    {
        std::scoped_lock lk{g_mutex};
        view = g_progress_view;
        run = g_progress_run;
    }
    g_progress = Ps4GpuProgressView{};
    if (view && run) {
        view(&g_progress);
    }
    if (!g_progress.ready) {
        rows.push_back(Section("Save"));
        rows.push_back(Info("No save is loaded", "", "Go to the game's main menu first."));
        return;
    }
    if (g_progress_armed >= 0 && g_ui_time - g_progress_armed_at > kProgressConfirm) {
        g_progress_armed = -1;
    }
    const char* section = "";
    for (int i = 0; i < g_progress.count && i < PS4GPU_MENU_MAX_PROGRESS; ++i) {
        const auto& item = g_progress.items[i];
        if (std::strcmp(section, item.section) != 0) {
            section = item.section;
            rows.push_back(Section(section));
        }
        const auto apply = [run, i] {
            std::fprintf(stderr, "[ps4gpu] progress item %d\n", i);
            run(i);
        };
        if (item.on >= 0) {
            Row r = Toggle(item.label, item.on != 0, [apply](int) { apply(); }, 0);
            r.note = item.note;
            rows.push_back(std::move(r));
            continue;
        }
        const bool armed = g_progress_armed == i;
        Row r = Action(item.label, [apply, armed, i] {
            g_progress_armed = armed ? -1 : i;
            g_progress_armed_at = g_ui_time;
            if (armed) {
                apply();
            }
        });
        r.value = armed ? "Press again" : item.value;
        r.note = item.note;
        r.warning = armed;
        rows.push_back(std::move(r));
    }
    rows.push_back(Section("Saving"));
    rows.push_back(Info("Changes are kept when the game saves", "", "SYSTEM, then Save in the game, or the next autosave."));
}

void CrossSaveCommand(int command, const char* text) {
    void (*run)(int, const char*);
    {
        std::scoped_lock lk{g_mutex};
        run = g_cross_run;
    }
    if (run) {
        run(command, text);
    }
}

void BuildCrossSave(const HostCopy& host, std::vector<Row>& rows) {
    void (*view)(Ps4GpuCrossSaveView*);
    {
        std::scoped_lock lk{g_mutex};
        view = g_cross_view;
    }
    Ps4GpuCrossSaveView now{};
    if (!view) {
        rows.push_back(Info("Cross-save", "Not available"));
        return;
    }
    view(&now);
    if (g_ui.editing != 2) {
        std::snprintf(g_server_edit, sizeof(g_server_edit), "%s", now.server);
    }
    const auto text_row = [&host, &now](const char* label, int field, const char* none, const char* value, const char* note) {
        Row r;
        if (host.ask_text) {
            r = Action(label, [&host, label, field, text = std::string(value)] {
                host.ask_text(label, text.c_str(), field == 2 ? +[](const char* t) { CrossSaveCommand(PS4GPU_CROSS_SAVE_SERVER, t); }
                                                              : +[](const char* t) { CrossSaveCommand(PS4GPU_CROSS_SAVE_ENTER, t); });
            });
            r.value = value[0] ? value : none;
        } else {
            r.kind = RowKind::Field;
            r.label = label;
            r.value = none;
            r.field = field;
        }
        r.note = note;
        r.dim = r.locked = now.busy != 0;
        return r;
    };
    rows.push_back(Section("Your server"));
    if (now.linked) {
        Row server = Info("Server", now.server);
        server.path = true;
        server.note = "Unlink this device to change it.";
        rows.push_back(std::move(server));
    } else {
        rows.push_back(text_row("Server", 2, "e.g. saves.example.com", now.server,
                                "The address of your cross-save server. The project's server folder has one to run at home."));
    }
    if (now.linked) {
        rows.push_back(Section("This device"));
        Row code = Action("Link code", [] { g_code_shown = !g_code_shown; });
        code.value = g_code_shown ? now.code : "Hidden";
        code.note = g_code_shown ? "Enter it on your other devices. Whoever has it has your saves. Choose it again to hide it."
                                 : "Choose it to show the code. Whoever has it has your saves.";
        rows.push_back(std::move(code));
        const bool armed = g_ui_time - g_unlink_armed_at < kProgressConfirm;
        Row unlink = Action("Unlink this device", [armed] {
            g_unlink_armed_at = armed ? -100.0 : g_ui_time;
            if (armed) {
                CrossSaveCommand(PS4GPU_CROSS_SAVE_UNLINK, "");
            }
        });
        unlink.value = armed ? "Press again" : "";
        unlink.warning = armed;
        unlink.dim = now.busy != 0;
        unlink.note = "Your save here and those on the server stay. Without another linked device, write the code down first.";
        rows.push_back(std::move(unlink));
        rows.push_back(Section("Saving"));
        rows.push_back(Info("Save and load in the game", "SYSTEM, CROSS-SAVE", "It shows both saves and asks before one replaces the other."));
    } else if (now.server[0]) {
        rows.push_back(Section("This device"));
        Row create = Action("Create a link code", [] { CrossSaveCommand(PS4GPU_CROSS_SAVE_CREATE, ""); });
        create.note = "For your first device.";
        create.dim = now.busy != 0;
        rows.push_back(std::move(create));
        rows.push_back(text_row("Enter a link code", 3, "From your other device", "", "Your other device shows it on this page."));
    }
    if (now.busy) {
        rows.push_back(Info("Asking the server...", ""));
    } else if (now.note[0]) {
        Row note = Info(now.note, "", now.note);
        note.warning = now.error != 0;
        rows.push_back(std::move(note));
    }
}

void BuildRows(HostCopy& host, Ps4GpuMenuSettings& next, int page, std::vector<Row>& rows) {
    switch (page) {
    case PS4GPU_MENU_PAGE_GAMES:
        BuildGames(host, next, rows);
        break;
    case PS4GPU_MENU_PAGE_DISPLAY:
        BuildDisplay(host, next, rows);
        break;
    case PS4GPU_MENU_PAGE_SYSTEM:
        BuildSystem(host, next, rows);
        break;
    case PS4GPU_MENU_PAGE_CONTROLS:
        BuildControls(host, next, rows);
        break;
    case PS4GPU_MENU_PAGE_PROGRESS:
        BuildProgress(rows);
        break;
    case PS4GPU_MENU_PAGE_CROSS_SAVE:
        BuildCrossSave(host, rows);
        break;
    default:
        BuildDlc(host, rows);
        break;
    }
}

float RowHeight(const Row& r) {
    switch (r.kind) {
    case RowKind::Section:
        return kSectionH;
    case RowKind::BindHeader:
        return kBindHeaderH;
    default:
        return kRowH + (r.stacked ? kStacked : 0.f);
    }
}

int FirstFocusable(const std::vector<Row>& rows) {
    for (size_t i = 0; i < rows.size(); ++i) {
        if (Focusable(rows[i])) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int StepFocus(const std::vector<Row>& rows, int from, int dir) {
    for (int i = from + dir; i >= 0 && i < static_cast<int>(rows.size()); i += dir) {
        if (Focusable(rows[i])) {
            return i;
        }
    }
    return from;
}

// ---- Acting on rows ----

void StepChoice(Row& r, int dir, bool wrap) {
    const int n = static_cast<int>(r.options.size());
    if (n <= 0 || r.locked || r.dim || !r.set) {
        return;
    }
    int i = r.index;
    for (int k = 0; k < n; ++k) {
        i += dir;
        if (i < 0 || i >= n) {
            if (!wrap) {
                return;
            }
            i = (i + n) % n;
        }
        if (r.allowed.empty() || r.allowed[static_cast<size_t>(i)]) {
            break;
        }
    }
    if (i != r.index && (r.allowed.empty() || r.allowed[static_cast<size_t>(i)])) {
        r.set(i);
        r.index = i;
    }
}

void SetToggle(Row& r, bool on) {
    if (r.locked || r.dim || !r.set || r.on == on) {
        return;
    }
    r.set(on ? 1 : 0);
    r.on = on;
}

void SetSlider(Row& r, int value) {
    value = std::clamp(value, r.min, r.max);
    if (r.locked || r.dim || !r.set || value == r.index) {
        return;
    }
    r.set(value);
    r.index = value;
}

std::pair<char*, size_t> EditBuffer(int field) {
    switch (field) {
    case 0:
        return {g_save_edit, sizeof(g_save_edit)};
    case 1:
        return {g_dlc_edit, sizeof(g_dlc_edit)};
    case 2:
        return {g_server_edit, sizeof(g_server_edit)};
    default:
        return {g_code_edit, sizeof(g_code_edit)};
    }
}

void BeginEdit(const Row& r) {
    if (r.locked || r.field < 0) {
        return;
    }
    g_ui.editing = r.field;
    if (r.field == 3) {
        g_code_edit[0] = '\0';
    }
    g_ui.edit_backup = EditBuffer(r.field).first;
    std::fprintf(stderr, "[ps4gpu] settings: editing %s\n", r.label.c_str());
}

void EndEdit(HostCopy& host, bool save) {
    const int field = g_ui.editing;
    g_ui.editing = -1;
    const auto [buffer, size] = EditBuffer(field);
    if (!save) {
        std::snprintf(buffer, size, "%s", g_ui.edit_backup.c_str());
        return;
    }
    if (field >= 2) {
        CrossSaveCommand(field == 2 ? PS4GPU_CROSS_SAVE_SERVER : PS4GPU_CROSS_SAVE_ENTER, buffer);
        g_code_edit[0] = '\0';
        return;
    }
    char error[256] = "";
    const int rc = field == 0 ? host.save_set_folder(buffer, error, sizeof(error), host.save_user)
                              : host.dlc_set_folder(buffer, error, sizeof(error), host.dlc_user);
    if (rc != 0) {
        SetStatus(host.config_error.empty() ? std::string("Not saved: ") + error
                                            : std::string("Not saved: the settings file has an error."),
                  true);
        std::snprintf(buffer, size, "%s", g_ui.edit_backup.c_str());
    } else {
        SetStatus("Saved. The folder applies on next launch.", false);
        (field == 0 ? g_save_stale : g_dlc_stale) = true;
    }
}

void Capture(const HostCopy& host, int bind, int device, bool add) {
    if (host.controls_command && bind >= 0) {
        host.controls_command(PS4GPU_CONTROLS_CAPTURE, bind, device, add ? 1 : 0, host.controls_user);
    }
}

// Cross, Return or a click on the row.
void Activate(HostCopy& host, Row& r) {
    switch (r.kind) {
    case RowKind::Toggle:
        SetToggle(r, !r.on);
        break;
    case RowKind::Choice:
        StepChoice(r, 1, true);
        break;
    case RowKind::Action:
        if (!r.dim && r.activate) {
            r.activate();
        }
        break;
    case RowKind::Field:
        BeginEdit(r);
        break;
    case RowKind::Binding:
        Capture(host, r.bind, g_ui.bind_col, false);
        break;
    default:
        break;
    }
}

void SwitchPage(int page, int dir) {
    page = (page % PageCount + PageCount) % PageCount;
    if (page == g_ui.page) {
        return;
    }
    g_ui.page = page;
    g_code_shown = false;
    g_ui.page_dir = dir;
    g_ui.page_t = g_ui_time;
    g_ui.scroll = g_ui.scroll_target = 0.f;
    g_ui.velocity = 0.f;
    g_ui.band = -1.f;
    g_ui.keep_visible = true;
    g_status = Status{};
    std::fprintf(stderr, "[ps4gpu] settings page %s\n", PageNames[page]);
}

// ---- Reading input ----

bool Pressed(ImGuiKey key, bool repeat = false) {
    return ImGui::IsKeyPressed(key, repeat);
}

Input ReadInput(bool typing) {
    Input in;
    in.up = Pressed(ImGuiKey_GamepadDpadUp, true) || Pressed(ImGuiKey_GamepadLStickUp, true) ||
            (!typing && Pressed(ImGuiKey_UpArrow, true));
    in.down = Pressed(ImGuiKey_GamepadDpadDown, true) || Pressed(ImGuiKey_GamepadLStickDown, true) ||
              (!typing && Pressed(ImGuiKey_DownArrow, true));
    in.left = Pressed(ImGuiKey_GamepadDpadLeft, true) || Pressed(ImGuiKey_GamepadLStickLeft, true) ||
              (!typing && Pressed(ImGuiKey_LeftArrow, true));
    in.right = Pressed(ImGuiKey_GamepadDpadRight, true) || Pressed(ImGuiKey_GamepadLStickRight, true) ||
               (!typing && Pressed(ImGuiKey_RightArrow, true));
    in.enter = Pressed(ImGuiKey_Enter);
    in.confirm = Pressed(ImGuiKey_GamepadFaceDown) || (!typing && (in.enter || Pressed(ImGuiKey_Space)));
    in.back = Pressed(ImGuiKey_GamepadFaceRight) || Pressed(ImGuiKey_Escape);
    in.square = Pressed(ImGuiKey_GamepadFaceLeft);
    in.triangle = Pressed(ImGuiKey_GamepadFaceUp);
    in.backspace = Pressed(ImGuiKey_Backspace, true);
    in.prev = Pressed(ImGuiKey_GamepadL1) || (!typing && Pressed(ImGuiKey_PageUp));
    in.next = Pressed(ImGuiKey_GamepadR1) || (!typing && Pressed(ImGuiKey_PageDown));
    return in;
}

void ApplyPrompt(Input& in, int act) {
    switch (act) {
    case PChange:
        in.right = true;
        break;
    case PConfirm:
        in.confirm = true;
        break;
    case PSquare:
        in.square = true;
        break;
    case PTriangle:
        in.triangle = true;
        break;
    case PPages:
        in.next = true;
        break;
    default:
        in.back = true;
        break;
    }
}

const Hit* HitAt(ImVec2 p) {
    for (auto it = g_ui.hits.rbegin(); it != g_ui.hits.rend(); ++it) {
        if (it->Contains(p)) {
            return &*it;
        }
    }
    return nullptr;
}

bool Modal() {
    return g_ui.dialog != Dialog::None || g_ui.capture_up || g_ui.question_up;
}

// Slider value under the pointer on its track.
int TrackValue(const Hit& h, const Row& r, float x) {
    const float t = std::clamp((x - h.a.x) / std::max(1.f, h.b.x - h.a.x), 0.f, 1.f);
    return r.min + static_cast<int>(std::lround(t * static_cast<float>(r.max - r.min)));
}

void Click(HostCopy& host, std::vector<Row>& rows, const Hit& h, Input& in) {
    const bool modal = Modal();
    if (h.kind == HitKind::Prompt) {
        ApplyPrompt(in, h.i);
        return;
    }
    if (h.kind == HitKind::DialogButton) {
        in.dialog_click = h.i;
        return;
    }
    if (modal || g_ui.editing >= 0) {
        if (g_ui.editing >= 0 && !(h.kind == HitKind::Row && h.i < static_cast<int>(rows.size()) &&
                                   rows[h.i].field == g_ui.editing)) {
            EndEdit(host, false); // a click elsewhere leaves the field unchanged
        }
        return;
    }
    switch (h.kind) {
    case HitKind::Tab:
        SwitchPage(h.i, h.i > g_ui.page ? 1 : -1);
        return;
    case HitKind::PagePrev:
        SwitchPage(g_ui.page - 1, -1);
        return;
    case HitKind::PageNext:
        SwitchPage(g_ui.page + 1, 1);
        return;
    default:
        break;
    }
    if (h.i < 0 || h.i >= static_cast<int>(rows.size())) {
        return;
    }
    Row& r = rows[h.i];
    g_ui.focus[g_ui.page] = h.i;
    switch (h.kind) {
    case HitKind::Row:
        Activate(host, r);
        break;
    case HitKind::ArrowLeft:
        StepChoice(r, -1, false);
        break;
    case HitKind::ArrowRight:
        StepChoice(r, 1, false);
        break;
    case HitKind::SwitchOn:
        SetToggle(r, true);
        break;
    case HitKind::SwitchOff:
        SetToggle(r, false);
        break;
    case HitKind::Cell:
        g_ui.bind_col = h.j;
        Capture(host, r.bind, h.j, false);
        break;
    default:
        break;
    }
}

void PointerInput(HostCopy& host, const Frame& f, std::vector<Row>& rows, Input& in) {
    ImGuiIO& io = ImGui::GetIO();
    const bool valid = ImGui::IsMousePosValid();
    const ImVec2 p = io.MousePos;
    const bool modal = Modal();
    // Hover (a mouse that moved) puts the focus on the row under it.
    if (valid && f.source == Source::Mouse && !g_ui.down && !modal && g_ui.editing < 0 &&
        (io.MouseDelta.x != 0.f || io.MouseDelta.y != 0.f)) {
        if (const Hit* h = HitAt(p)) {
            if (h->kind == HitKind::Row || h->kind == HitKind::Cell || h->kind == HitKind::ArrowLeft ||
                h->kind == HitKind::ArrowRight || h->kind == HitKind::SwitchOn || h->kind == HitKind::SwitchOff ||
                h->kind == HitKind::Track) {
                if (h->i >= 0 && h->i < static_cast<int>(rows.size()) && Focusable(rows[h->i])) {
                    g_ui.focus[g_ui.page] = h->i;
                    if (h->kind == HitKind::Cell) {
                        g_ui.bind_col = h->j;
                    }
                }
            } else if (h->kind == HitKind::DialogButton) {
                g_ui.dialog_focus = h->i;
            }
        }
    }
    if (io.MouseClicked[0] && valid) {
        g_ui.down = true;
        g_ui.dragging = false;
        g_ui.press = p;
        g_ui.drag_scroll = g_ui.scroll;
        g_ui.drag_last = p.y;
        g_ui.velocity = 0.f;
        const Hit* h = HitAt(p);
        g_ui.has_pressed = h != nullptr;
        if (h) {
            g_ui.pressed = *h;
        }
        g_ui.on_track = h && h->kind == HitKind::Track && !modal;
        if (g_ui.on_track && h->i < static_cast<int>(rows.size())) {
            g_ui.focus[g_ui.page] = h->i;
            SetSlider(rows[h->i], TrackValue(*h, rows[h->i], p.x));
        }
    }
    if (g_ui.down && io.MouseDown[0] && valid) {
        if (g_ui.on_track) {
            if (g_ui.pressed.i < static_cast<int>(rows.size())) {
                SetSlider(rows[g_ui.pressed.i], TrackValue(g_ui.pressed, rows[g_ui.pressed.i], p.x));
            }
        } else if (!modal) {
            const float dy = p.y - g_ui.press.y;
            if (!g_ui.dragging && std::fabs(dy) > f.U(12.f) && p.y > f.U(g_ui.list_top) &&
                g_ui.press.y < f.U(g_ui.list_bottom)) {
                g_ui.dragging = true;
            }
            if (g_ui.dragging) {
                g_ui.scroll = g_ui.scroll_target = g_ui.drag_scroll - dy / f.s;
                if (io.DeltaTime > 0.f) {
                    g_ui.velocity = 0.6f * g_ui.velocity + 0.4f * (-(p.y - g_ui.drag_last) / f.s / io.DeltaTime);
                }
                g_ui.drag_last = p.y;
            }
        }
    }
    if (io.MouseReleased[0] && g_ui.down) {
        g_ui.down = false;
        if (!g_ui.dragging && !g_ui.on_track && g_ui.has_pressed && valid && g_ui.pressed.Contains(p)) {
            const Hit h = g_ui.pressed;
            Click(host, rows, h, in);
        }
        if (!g_ui.dragging) {
            g_ui.velocity = 0.f;
        }
        g_ui.dragging = false;
        g_ui.on_track = false;
    }
    if (io.MouseClicked[1] && valid && !modal && g_ui.editing < 0) {
        if (const Hit* h = HitAt(p); h && h->kind == HitKind::Cell && h->i < static_cast<int>(rows.size())) {
            g_ui.focus[g_ui.page] = h->i;
            g_ui.bind_col = h->j;
            Capture(host, rows[h->i].bind, h->j, true); // right click adds instead of replacing
        }
    }
    if (io.MouseWheel != 0.f && !modal) {
        g_ui.scroll_target -= io.MouseWheel * kRowH * 1.5f;
        g_ui.velocity = 0.f;
    }
}

// Typing into a folder field (desktop hosts): characters, Backspace, Return saves, Escape or Circle cancels.
void TypeInput(HostCopy& host, Input& in) {
    const auto [buffer, size] = EditBuffer(g_ui.editing);
    ImGuiIO& io = ImGui::GetIO();
    for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
        const unsigned c = io.InputQueueCharacters[i];
        char utf8[5] = {};
        if (c < 0x80) {
            utf8[0] = static_cast<char>(c);
        } else if (c < 0x800) {
            utf8[0] = static_cast<char>(0xC0 | (c >> 6));
            utf8[1] = static_cast<char>(0x80 | (c & 0x3F));
        } else {
            utf8[0] = static_cast<char>(0xE0 | (c >> 12));
            utf8[1] = static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            utf8[2] = static_cast<char>(0x80 | (c & 0x3F));
        }
        if (c >= 0x20 && std::strlen(buffer) + std::strlen(utf8) < size) {
            std::strcat(buffer, utf8);
        }
    }
    if (in.backspace) {
        size_t n = std::strlen(buffer);
        while (n > 0) {
            --n;
            const bool continuation = (static_cast<unsigned char>(buffer[n]) & 0xC0) == 0x80;
            buffer[n] = '\0';
            if (!continuation) {
                break;
            }
        }
    }
    if (in.enter || Pressed(ImGuiKey_GamepadFaceDown)) {
        EndEdit(host, true);
    } else if (in.back) {
        EndEdit(host, false);
    }
}

void ListInput(HostCopy& host, std::vector<Row>& rows, Input& in) {
    int& focus = g_ui.focus[g_ui.page];
    if (focus < 0 || focus >= static_cast<int>(rows.size()) || !Focusable(rows[focus])) {
        focus = FirstFocusable(rows);
    }
    if (focus < 0) {
        if (in.back) {
            g_ui.close = true;
        }
        return;
    }
    if (in.up) {
        focus = StepFocus(rows, focus, -1);
        g_ui.keep_visible = true;
    }
    if (in.down) {
        focus = StepFocus(rows, focus, 1);
        g_ui.keep_visible = true;
    }
    Row& r = rows[focus];
    if (in.left || in.right) {
        const int dir = in.right ? 1 : -1;
        switch (r.kind) {
        case RowKind::Toggle:
            SetToggle(r, !r.on);
            break;
        case RowKind::Choice:
            StepChoice(r, dir, false);
            break;
        case RowKind::Slider:
            SetSlider(r, r.index + dir);
            break;
        case RowKind::Binding:
            g_ui.bind_col = in.right ? 1 : 0;
            break;
        default:
            break;
        }
    }
    if (in.confirm) {
        Activate(host, r);
    }
    if (r.kind == RowKind::Binding) {
        if (in.square) {
            Capture(host, r.bind, g_ui.bind_col, true);
        } else if ((in.triangle || in.backspace) && host.controls_command) {
            host.controls_command(PS4GPU_CONTROLS_CLEAR, r.bind, g_ui.bind_col, 0, host.controls_user);
        }
    } else if ((in.square || in.backspace) && r.default_value >= 0 && !r.locked && !r.dim && r.set) {
        if (r.kind == RowKind::Toggle) {
            SetToggle(r, r.default_value != 0);
        } else if (r.kind == RowKind::Slider) {
            SetSlider(r, r.default_value);
        } else if (r.index != r.default_value) {
            r.set(r.default_value);
            r.index = r.default_value;
        }
    }
    if (in.back) {
        g_ui.close = true;
    }
}

bool AtDefault(const Row& r) {
    if (r.default_value < 0) {
        return true;
    }
    return r.kind == RowKind::Toggle ? (r.on ? 1 : 0) == r.default_value : r.index == r.default_value;
}

// The Games page's buttons stand in two columns and a strip: the arrows go to the nearest one that way.
void CardInput(Input& in, size_t count) {
    int& focus = g_ui.focus[g_ui.page];
    const auto& cards = g_ui.cards;
    if (cards.size() != count || focus < 0 || focus >= static_cast<int>(count)) {
        return;
    }
    const float dx = in.right ? 1.f : in.left ? -1.f : 0.f, dy = in.down ? 1.f : in.up ? -1.f : 0.f;
    in.left = in.right = in.up = in.down = false;
    if (dx == 0.f && dy == 0.f) {
        return;
    }
    const auto middle = [&cards](int i) { return ImVec2((cards[i].x + cards[i].z) * 0.5f, (cards[i].y + cards[i].w) * 0.5f); };
    const ImVec2 at = middle(focus);
    float best = 1e30f;
    int to = focus;
    for (int i = 0; i < static_cast<int>(count); ++i) {
        const ImVec2 p = middle(i);
        const float x = p.x - at.x, y = p.y - at.y;
        const float ahead = dx != 0.f ? x * dx : y * dy, aside = std::fabs(dx != 0.f ? y : x);
        if (ahead > 8.f && ahead + 2.f * aside < best) {
            best = ahead + 2.f * aside;
            to = i;
        }
    }
    focus = to;
}

// ---- Drawing ----

// Text on the focus band, and what is filled on it: Persona 3's band is white, Persona 5's red.
unsigned OnBand() { return g_p5 ? PS4_UI_WHITE : PS4_UI_ROW; }
unsigned BandFill() { return g_p5 ? PS4_UI_INK : PS4_UI_ROW; }

// Persona 5's backdrop: red with shards, black cracks and stars inside each other.
void DrawBackdropP5(const Frame& f, float k) {
    ImDrawList* dl = f.dl;
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    const auto p = [&size](float x, float y) { return ImVec2(x * size.x, y * size.y); };
    dl->AddRectFilled(ImVec2(0, 0), size, Col(PS4_UI_P5_RED, 0.97f * k));
    const struct { unsigned tint; ImVec2 a, b, c; } shards[] = {
        {PS4_UI_P5_DEEP, p(0.f, 0.30f), p(0.20f, 0.52f), p(0.f, 0.72f)},
        {PS4_UI_P5_BLACK, p(0.f, 1.f), p(0.f, 0.80f), p(0.24f, 1.f)},
        {PS4_UI_P5_DEEP, p(0.52f, 0.f), p(0.70f, 0.f), p(0.60f, 0.22f)},
        {PS4_UI_P5_BLACK, p(0.86f, 0.f), p(1.f, 0.f), p(1.f, 0.24f)},
        {PS4_UI_P5_CYAN, p(0.965f, 0.f), p(1.f, 0.f), p(1.f, 0.07f)},
    };
    for (const auto& s : shards) {
        dl->AddTriangleFilled(s.a, s.b, s.c, Col(s.tint, k));
    }
    for (int i = 0; i < 5; ++i) {
        Star(dl, f.P(f.cw * 0.13f, f.ch * 0.52f), f.U(60.f + 46.f * static_cast<float>(i)), -0.12f,
             Col(PS4_UI_P5_BLACK, (0.6f - 0.09f * static_cast<float>(i)) * k), f.U(6.f));
    }
    const ImVec2 cracks[][3] = {{p(0.f, 0.30f), p(0.20f, 0.52f), p(0.12f, 1.f)}, {p(0.42f, 0.f), p(0.20f, 0.52f), p(0.34f, 0.70f)}};
    for (const auto& line : cracks) {
        dl->AddPolyline(line, 3, Col(PS4_UI_P5_BLACK, 0.85f * k), ImDrawFlags_None, f.U(6.f));
    }
}

// Persona 3's backdrop: NIGHT to DEEP, still sparkles, confetti along the leading edge.
void DrawBackdrop(const Frame& f, float k) {
    if (g_p5) {
        DrawBackdropP5(f, k);
        return;
    }
    ImDrawList* dl = f.dl;
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    dl->AddRectFilledMultiColor(ImVec2(0, 0), size, Col(PS4_UI_NIGHT, 0.97f * k), Col(PS4_UI_NIGHT, 0.97f * k),
                                Col(PS4_UI_DEEP, 0.97f * k), Col(PS4_UI_DEEP, 0.97f * k));
    unsigned seed = 0x5eed;
    auto rnd = [&seed] {
        seed = seed * 1103515245u + 12345u;
        return static_cast<float>((seed >> 8) & 0xFFFF) / 65535.f;
    };
    static constexpr unsigned sparkle_tints[] = {PS4_UI_WHITE, PS4_UI_LIME, PS4_UI_PURPLE, PS4_UI_CYAN};
    for (int i = 0; i < 18; ++i) {
        const float x = rnd() * f.cw, y = kHeaderH * 0.5f + rnd() * (f.ch - kHeaderH);
        const float r = 5.f + rnd() * 9.f;
        Sparkle(dl, f.P(x, y), f.U(r), Col(sparkle_tints[i % 4], (0.45f + 0.4f * rnd()) * k));
    }
    static constexpr unsigned confetti[] = {PS4_UI_CYAN, PS4_UI_PINK, PS4_UI_YELLOW, PS4_UI_LIME, PS4_UI_CYAN, PS4_UI_PURPLE};
    for (int i = 0; i < (f.narrow ? 0 : 12); ++i) { // between the page list and the disc
        const float x = f.x0 + kNavW - 50.f + rnd() * 44.f, y = kHeaderH + rnd() * (f.ch - kHeaderH - kBarH);
        const float r = 6.f + rnd() * 9.f, a = rnd() * 6.2831853f;
        ImVec2 pts[3];
        for (int v = 0; v < 3; ++v) {
            const float ang = a + 2.0943951f * static_cast<float>(v);
            pts[v] = f.P(x + std::cos(ang) * r, y + std::sin(ang) * r);
        }
        dl->AddTriangleFilled(pts[0], pts[1], pts[2], Col(confetti[i % 6], 0.9f * k));
    }
}

// A path shortened at its start so that it fits max_w units.
std::string FitPath(const Frame& f, float size, const std::string& text, float max_w) {
    if (f.TextW(size, text.c_str()) <= max_w) {
        return text;
    }
    size_t start = 0;
    std::string out;
    do {
        ++start;
        while (start < text.size() && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) {
            ++start;
        }
        out = "..." + text.substr(start);
    } while (start < text.size() && f.TextW(size, out.c_str()) > max_w);
    return out;
}

struct ListGeometry {
    ImVec2 c;       // disc centre, units
    float r = 0.f;  // disc radius, units
    float top = 0.f, bottom = 0.f; // visible list, units
    float value_r = 0.f;            // trailing edge of the values, units
    bool narrow = false;            // the list has the whole width; the disc or the panel rises from below
};

// The leading edge of the list at a height, units: the disc's arc, or the slanted edge of Persona 5's panel.
float ListEdge(const ListGeometry& g, float y) {
    if (g.narrow) {
        return 0.f;
    }
    return g_p5 ? g.c.x - g.r + 34.f - (y - g.c.y) * 0.10f : CircleLeftX(g.c, g.r, y);
}

void DrawToggle(const Frame& f, float xr, float cy, const Row& r, int index, float alpha) {
    const float w = 150.f, h = 36.f, x = xr - w;
    const ImVec2 a = f.P(x, cy - h * 0.5f), b = f.P(xr, cy + h * 0.5f), m = f.P(x + w * 0.5f, cy + h * 0.5f);
    ImDrawList* dl = f.dl;
    const float round = f.U(h * 0.5f);
    dl->AddRectFilled(ImVec2(a.x - f.U(2.f), a.y - f.U(2.f)), ImVec2(b.x + f.U(2.f), b.y + f.U(2.f)),
                      Col(PS4_UI_WHITE, alpha), round + f.U(2.f));
    dl->AddRectFilled(a, ImVec2(m.x, b.y), Col(r.on ? PS4_UI_ORANGE : PS4_UI_INK, (r.on ? 1.f : 0.35f) * alpha), round,
                      ImDrawFlags_RoundCornersLeft);
    dl->AddRectFilled(ImVec2(m.x, a.y), b, Col(PS4_UI_INK, (r.on ? 0.35f : 1.f) * alpha), round,
                      ImDrawFlags_RoundCornersRight);
    const float size = 18.f;
    const float on_w = f.TextW(size, "ON"), off_w = f.TextW(size, "OFF");
    f.Label(size, x + w * 0.25f - on_w * 0.5f, cy - size * 0.54f, Col(r.on ? PS4_UI_INK : PS4_UI_WHITE, (r.on ? 1.f : 0.55f) * alpha),
            "ON", true);
    f.Label(size, x + w * 0.75f - off_w * 0.5f, cy - size * 0.54f, Col(PS4_UI_WHITE, (r.on ? 0.55f : 1.f) * alpha), "OFF", true);
    g_ui.hits.push_back({a, ImVec2(m.x, b.y), HitKind::SwitchOn, index});
    g_ui.hits.push_back({ImVec2(m.x, a.y), b, HitKind::SwitchOff, index});
}

float ChoiceW(const Frame& f, const Row& r) {
    float widest = 0.f;
    for (const auto& o : r.options) {
        widest = std::max(widest, f.TextW(20.f, o.c_str()));
    }
    return std::max(200.f, widest + 96.f);
}

// Narrow canvas: whether the value has to go below the label. room is the width of the row's content.
bool Stacked(const Frame& f, const Row& r, float room) {
    float value = 0.f;
    switch (r.kind) {
    case RowKind::Toggle:
        value = 150.f;
        break;
    case RowKind::Choice:
        value = ChoiceW(f, r);
        break;
    case RowKind::Slider:
        value = 280.f;
        break;
    case RowKind::Field:
        value = 280.f;
        break;
    case RowKind::Info:
    case RowKind::Action:
        if (r.value.empty()) {
            return false;
        }
        value = (r.path ? 280.f : f.TextW(20.f, r.value.c_str())) + (r.kind == RowKind::Action ? 26.f : 0.f);
        break;
    default:
        return false;
    }
    return f.TextW(23.f, r.label.c_str()) + (r.game >= 0 ? 60.f : 0.f) + (r.locked ? 36.f : 0.f) + 26.f + value > room;
}

void DrawChoice(const Frame& f, float xr, float cy, const Row& r, int index, bool focused, float alpha) {
    const float size = 20.f, rad = 16.f;
    const float w = ChoiceW(f, r);
    const float x = xr - w;
    const int n = static_cast<int>(r.options.size());
    auto can = [&](int dir) {
        for (int i = r.index + dir; i >= 0 && i < n; i += dir) {
            if (r.allowed.empty() || r.allowed[static_cast<size_t>(i)]) {
                return true;
            }
        }
        return false;
    };
    const bool active = !r.locked && !r.dim;
    ArrowButton(f.dl, f.P(x + rad, cy), f.U(rad), false, active && can(-1), focused);
    ArrowButton(f.dl, f.P(xr - rad, cy), f.U(rad), true, active && can(1), focused);
    const char* value = r.options[static_cast<size_t>(r.index)].c_str();
    const float vw = f.TextW(size, value);
    f.Label(size, x + (w - vw) * 0.5f, cy - size * 0.54f, Col(focused ? OnBand() : PS4_UI_WHITE, alpha), value, true);
    g_ui.hits.push_back({f.P(x - 6.f, cy - 26.f), f.P(x + 2.f * rad + 8.f, cy + 26.f), HitKind::ArrowLeft, index});
    g_ui.hits.push_back({f.P(xr - 2.f * rad - 8.f, cy - 26.f), f.P(xr + 6.f, cy + 26.f), HitKind::ArrowRight, index});
}

void DrawSlider(const Frame& f, float xr, float cy, const Row& r, int index, bool focused, float alpha) {
    const float num_w = 44.f, track_w = 220.f;
    const float x0 = xr - num_w - 16.f - track_w, x1 = x0 + track_w;
    const float t = r.max > r.min ? static_cast<float>(r.index - r.min) / static_cast<float>(r.max - r.min) : 0.f;
    const float kx = x0 + (x1 - x0) * t;
    ImDrawList* dl = f.dl;
    dl->AddRectFilled(f.P(x0, cy - 4.f), f.P(x1, cy + 4.f), Col(PS4_UI_INK, 0.45f * alpha), f.U(4.f));
    dl->AddRectFilled(f.P(x0, cy - 4.f), f.P(kx, cy + 4.f), Col(PS4_UI_ORANGE, alpha), f.U(4.f));
    dl->AddCircleFilled(f.P(kx, cy), f.U(12.f), Col(PS4_UI_ORANGE, alpha), 20);
    dl->AddCircleFilled(f.P(kx, cy), f.U(8.f), Col(PS4_UI_WHITE, alpha), 20);
    const std::string num = std::to_string(r.index);
    const float size = 20.f, w = f.TextW(size, num.c_str());
    f.Label(size, xr - w, cy - size * 0.54f, Col(focused ? OnBand() : PS4_UI_WHITE, alpha), num.c_str(), true);
    g_ui.hits.push_back({f.P(x0 - 12.f, cy - 24.f), f.P(x1 + 12.f, cy + 24.f), HitKind::Track, index});
}

void DrawList(const Frame& f, HostCopy& host, std::vector<Row>& rows, const std::vector<float>& ys, const ListGeometry& g,
              float k_open, float k_page) {
    ImDrawList* dl = f.dl;
    const ImVec2 cpx = f.P(g.c.x, g.c.y);
    const float rpx = f.U(g.r);
    if (g_p5 && g.narrow) {
        // The black panel and its paper rise from below, higher at one side.
        const float y0 = g.top, y1 = f.ch - f.bar;
        dl->AddQuadFilled(f.P(-4.f, y0 + 2.f), f.P(f.cw + 4.f, y0 - 9.f), f.P(f.cw + 4.f, y1), f.P(-4.f, y1), Col(PS4_UI_WHITE, k_open));
        dl->AddQuadFilled(f.P(-4.f, y0 + 9.f), f.P(f.cw + 4.f, y0 + 1.f), f.P(f.cw + 4.f, y1), f.P(-4.f, y1), Col(PS4_UI_P5_BLACK, k_open));
    } else if (g_p5) {
        // A black panel on torn white paper.
        const float y0 = kHeaderH + 4.f, y1 = f.ch - f.bar;
        const struct { float out, step; unsigned tint; } sheets[] = {{16.f, 7.f, PS4_UI_WHITE}, {0.f, 0.f, PS4_UI_P5_BLACK}};
        for (const auto& s : sheets) {
            const float ym = y0 + (y1 - y0) * 0.55f;
            dl->AddQuadFilled(f.P(ListEdge(g, y0) - s.out, y0), f.P(f.cw + 4.f, y0 - (s.out > 0.f ? 10.f : 0.f)), f.P(f.cw + 4.f, ym),
                              f.P(ListEdge(g, ym) - s.out + s.step, ym), Col(s.tint, k_open));
            dl->AddQuadFilled(f.P(ListEdge(g, ym) - s.out - s.step, ym - 2.f), f.P(f.cw + 4.f, ym - 2.f), f.P(f.cw + 4.f, y1),
                              f.P(ListEdge(g, y1) - s.out, y1), Col(s.tint, k_open));
        }
    } else if (g.narrow) {
        // The top of a disc so large that ImGui's own circles would show corners.
        std::vector<ImVec2> pts;
        for (int i = 0; i <= 48; ++i) {
            const float x = -6.f + (f.cw + 12.f) * static_cast<float>(i) / 48.f;
            pts.push_back(f.P(x, g.c.y - std::sqrt(g.r * g.r - (x - g.c.x) * (x - g.c.x))));
        }
        const size_t rim = pts.size();
        pts.push_back(f.P(f.cw + 6.f, f.ch - f.bar));
        pts.push_back(f.P(-6.f, f.ch - f.bar));
        dl->AddConvexPolyFilled(pts.data(), static_cast<int>(pts.size()), Col(PS4_UI_PANEL, k_open));
        dl->AddPolyline(pts.data(), static_cast<int>(rim), Col(PS4_UI_WHITE, k_open), ImDrawFlags_None, f.U(6.f));
    } else {
        // The disc: PANEL, a white rim and a dotted ring outside it.
        dl->AddCircleFilled(cpx, rpx, Col(PS4_UI_PANEL, k_open), 0);
        dl->AddCircle(cpx, rpx, Col(PS4_UI_WHITE, k_open), 0, f.U(6.f));
        DottedRing(dl, cpx, rpx + f.U(26.f), f.U(10.f), f.U(14.f), f.U(5.f), Col(PS4_UI_WHITE, 0.9f * k_open), 2.2f, 4.1f);
    }

    const float slide = (1.f - k_page) * 48.f * static_cast<float>(g_ui.page_dir);
    const float alpha = k_open * (0.25f + 0.75f * k_page);
    const int focus = g_ui.focus[g_ui.page];
    dl->PushClipRect(f.P(0.f, g.top), f.P(f.cw, g.bottom), true);
    const float base = g.top + (g.narrow ? 14.f : 10.f) - g_ui.scroll;
    // The focus band, gliding between rows.
    if (focus >= 0 && focus < static_cast<int>(rows.size())) {
        const float y0 = base + g_ui.band, y1 = y0 + RowHeight(rows[focus]);
        if (g_p5) {
            const float edge = ListEdge(g, (y0 + y1) * 0.5f);
            dl->AddQuadFilled(f.P(edge - 6.f, y0 + 6.f), f.P(f.cw + 2.f, y0 - 1.f), f.P(f.cw + 2.f, y1 - 1.f), f.P(edge + 4.f, y1 + 1.f),
                              Col(PS4_UI_P5_RED, alpha));
        } else if (g.narrow) {
            dl->AddRectFilled(f.P(0.f, y0 + 2.f), f.P(f.cw + 2.f, y1 - 2.f), Col(PS4_UI_WHITE, alpha));
        } else {
            ArcBand(dl, cpx, rpx, f.U(y0 + 2.f), f.U(y1 - 2.f), f.U(f.cw) + 2.f, Col(PS4_UI_WHITE, alpha), f.U(8.f));
        }
        const float bx = ListEdge(g, (y0 + y1) * 0.5f) + 22.f + slide;
        dl->AddRectFilled(f.P(bx, y0 + 12.f), f.P(bx + 6.f, y1 - 12.f), Col(PS4_UI_INK, alpha), f.U(3.f));
    }
    const ImU32 white = Col(PS4_UI_WHITE, alpha);
    for (size_t i = 0; i < rows.size(); ++i) {
        Row& r = rows[i];
        const float y0 = base + ys[i], h = RowHeight(r), y1 = y0 + h, cy = r.stacked ? y0 + 28.f : (y0 + y1) * 0.5f;
        const float vy = r.stacked ? y1 - 28.f : cy; // the middle of the value
        if (y1 < g.top - 2.f || y0 > g.bottom + 2.f) {
            continue;
        }
        const float arc = ListEdge(g, cy);
        if (arc > 1e29f) {
            continue;
        }
        const bool focused = static_cast<int>(i) == focus && g_ui.band >= 0.f && std::fabs(g_ui.band - ys[i]) < h * 0.5f;
        const float lx = arc + 44.f + slide, xr = g.value_r + slide;
        const float fade = (r.dim || r.locked) ? 0.5f : 1.f;
        const ImU32 text = Col(focused ? OnBand() : PS4_UI_WHITE, alpha * fade);
        const int index = static_cast<int>(i);
        if (Focusable(r) && !Modal() && y0 >= g.top - 4.f && y1 <= g.bottom + 4.f) {
            g_ui.hits.push_back({f.P(arc, y0), f.P(xr, y1), HitKind::Row, index});
        }
        if (r.kind == RowKind::Section) {
            std::string label = r.label;
            std::transform(label.begin(), label.end(), label.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            const float lw = f.HeadW(23.f, label.c_str()), my = y1 - 17.f;
            if (g_p5) {
                CrookedBox(dl, f.P(lx - 16.f, my - 13.f), f.P(lx + lw + 12.f, my + 13.f), f.U(5.f), Col(PS4_UI_WHITE, alpha));
                f.Head(23.f, lx - 2.f, my, Col(PS4_UI_P5_BLACK, alpha), label.c_str());
            } else {
                Sparkle(dl, f.P(lx - 10.f, my), f.U(8.f), Col(PS4_UI_YELLOW, alpha));
                f.Head(23.f, lx + 4.f, my, white, label.c_str());
            }
            dl->AddLine(f.P(lx + lw + 20.f, my), f.P(xr, my), Col(PS4_UI_WHITE, 0.35f * alpha), f.U(2.f));
            continue;
        }
        if (!focused && i + 1 < rows.size() && rows[i + 1].kind != RowKind::Section) {
            dl->AddLine(f.P(arc + 16.f, y1), f.P(xr, y1), Col(PS4_UI_WHITE, 0.14f * alpha), f.U(1.f));
        }
        const float size = 23.f;
        const float ty = cy - size * 0.54f;
        if (r.kind == RowKind::BindHeader) {
            f.Label(19.f, lx, cy - 10.f, white, "Button", false);
            continue;
        }
        if (r.kind == RowKind::Action && r.primary) {
            const float w = f.TextW(size, r.label.c_str()) + 36.f;
            dl->AddRectFilled(f.P(lx - 14.f, cy - 19.f), f.P(lx - 14.f + w, cy + 19.f), Col(PS4_UI_ORANGE, alpha), f.U(6.f));
            if (focused) {
                dl->AddRect(f.P(lx - 17.f, cy - 22.f), f.P(lx - 11.f + w, cy + 22.f), Col(OnBand(), alpha), f.U(8.f), 0,
                            f.U(3.f));
            }
            f.Label(size, lx + 4.f, ty, Col(PS4_UI_INK, alpha), r.label.c_str(), true);
        } else if (r.game >= 0) {
            GameMark(dl, f.heading, f.P(lx + 16.f, cy), f.U(18.f), kNumbers[r.game], Mounted(r.game), alpha);
            f.Head(27.f, lx + 46.f, cy, text, r.label.c_str());
        } else {
            f.Label(size, lx, ty, text, r.label.c_str());
        }
        // The value at the trailing end.
        float value_left = xr;
        switch (r.kind) {
        case RowKind::Toggle:
            DrawToggle(f, xr, vy, r, index, alpha * fade);
            value_left = xr - 150.f;
            break;
        case RowKind::Choice:
            DrawChoice(f, xr, vy, r, index, focused, alpha * fade);
            value_left = xr - 260.f;
            break;
        case RowKind::Slider:
            DrawSlider(f, xr, vy, r, index, focused, alpha * fade);
            value_left = xr - 300.f;
            break;
        case RowKind::Info:
        case RowKind::Action: {
            if (r.kind == RowKind::Action && !r.primary) {
                const float k = 8.f;
                if (r.open > 0) {
                    dl->AddTriangleFilled(f.P(xr - k * 1.8f, vy - k * 0.6f), f.P(xr + k * 0.2f, vy - k * 0.6f), f.P(xr - k * 0.8f, vy + k * 0.6f), text);
                } else {
                    dl->AddTriangleFilled(f.P(xr - k * 0.2f, vy), f.P(xr - k * 1.4f, vy - k), f.P(xr - k * 1.4f, vy + k), text);
                }
            }
            if (!r.value.empty()) {
                const float vs = 20.f;
                const float room = xr - (r.kind == RowKind::Action ? 26.f : 0.f) - (lx + (r.stacked ? 0.f : f.TextW(size, r.label.c_str()) + 30.f));
                const std::string v = r.path ? FitPath(f, vs, r.value, room) : r.value;
                const float right = xr - (r.kind == RowKind::Action ? 26.f : 0.f);
                const float vw = std::min(f.TextW(vs, v.c_str()), std::max(0.f, room));
                TextFit(dl, f.font, f.U(vs), f.P(right - vw, vy - vs * 0.54f),
                        Col(focused ? OnBand() : PS4_UI_WHITE, (focused ? 1.f : 0.9f) * alpha * (r.dim ? 0.5f : 1.f)),
                        v.c_str(), f.U(std::max(0.f, room)));
                value_left = right - vw;
            }
            break;
        }
        case RowKind::Field: {
            const bool editing = g_ui.editing == r.field;
            const char* buffer = EditBuffer(r.field).first;
            const float x0 = r.stacked ? lx : std::max(lx + f.TextW(size, r.label.c_str()) + (r.locked ? 58.f : 30.f), xr - 600.f);
            const ImVec2 a = f.P(x0, vy - 19.f), b = f.P(xr, vy + 19.f);
            dl->AddRectFilled(a, b, editing ? Col(PS4_UI_WHITE, alpha) : Col(focused ? BandFill() : g_p5 ? PS4_UI_P5_SMOKE : PS4_UI_INK, (focused ? 0.12f : g_p5 ? 1.f : 0.35f) * alpha),
                              f.U(6.f));
            if (editing) {
                dl->AddRect(f.P(x0 - 3.f, vy - 22.f), f.P(xr + 3.f, vy + 22.f), Col(PS4_UI_ORANGE, alpha), f.U(8.f), 0, f.U(3.f));
            }
            const float vs = 20.f, room = xr - x0 - 24.f;
            const bool empty = buffer[0] == '\0';
            std::string shown = empty && !editing ? r.value : FitPath(f, vs, buffer, room - 6.f);
            const ImU32 col = editing ? Col(PS4_UI_INK, alpha)
                                      : Col(focused ? OnBand() : PS4_UI_WHITE, (empty ? 0.7f : 1.f) * alpha * fade);
            TextFit(dl, f.font, f.U(vs), f.P(x0 + 12.f, vy - vs * 0.54f), col, shown.c_str(), f.U(room));
            if (editing) {
                const float cx = x0 + 12.f + std::min(room, f.TextW(vs, shown.c_str())) + 2.f;
                dl->AddRectFilled(f.P(cx, vy - 12.f), f.P(cx + 2.f, vy + 12.f), Col(PS4_UI_ROW, alpha));
            }
            value_left = x0;
            break;
        }
        case RowKind::Binding: {
            const auto& v = g_controls_view.rows[r.bind];
            const float cell_w = std::min(320.f, (xr - (lx + 170.f)) * 0.5f - 8.f);
            for (int d = 0; d < 2; ++d) {
                const float cx0 = xr - (2 - d) * cell_w - (1 - d) * 12.f, cx1 = cx0 + cell_w;
                const bool cell_focus = focused && g_ui.bind_col == d;
                const ImVec2 a = f.P(cx0, cy - 19.f), b = f.P(cx1, cy + 19.f);
                dl->AddRectFilled(a, b, cell_focus ? Col(BandFill(), alpha) : Col(focused ? BandFill() : g_p5 ? PS4_UI_P5_SMOKE : PS4_UI_INK, (focused ? 0.1f : g_p5 ? 1.f : 0.3f) * alpha),
                                  f.U(6.f));
                if (cell_focus) {
                    dl->AddRect(f.P(cx0 - 3.f, cy - 22.f), f.P(cx1 + 3.f, cy + 22.f), Col(PS4_UI_ORANGE, alpha), f.U(8.f), 0, f.U(3.f));
                }
                float tx = cx0 + 12.f;
                if (v.conflict[d]) {
                    Warning(dl, f.P(tx + 9.f, cy), f.U(18.f));
                    tx += 26.f;
                }
                const ImU32 col = cell_focus ? Col(PS4_UI_WHITE, alpha) : Col(focused ? OnBand() : PS4_UI_WHITE, alpha);
                TextFit(dl, f.font, f.U(20.f), f.P(tx, cy - 20.f * 0.54f), col, v.binding[d], f.U(cx1 - tx - 8.f));
                g_ui.hits.push_back({a, b, HitKind::Cell, index, d});
            }
            break;
        }
        default:
            break;
        }
        if (r.locked) {
            Lock(dl, f.P((r.stacked ? xr : value_left) - 22.f, cy - 2.f), f.U(20.f), text);
        }
    }
    // Column titles of the binding table, over its cells.
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].kind != RowKind::BindHeader) {
            continue;
        }
        const float y0 = base + ys[i], cy = y0 + kBindHeaderH * 0.5f;
        const float arc = ListEdge(g, cy);
        if (arc > 1e29f) {
            break;
        }
        const float lx = arc + 44.f + slide, xr = g.value_r + slide;
        const float cell_w = std::min(320.f, (xr - (lx + 170.f)) * 0.5f - 8.f);
        const char* titles[2] = {"Keyboard", g_controls_view.pad_column};
        for (int d = 0; d < 2; ++d) {
            const float cx0 = xr - (2 - d) * cell_w - (1 - d) * 12.f;
            TextFit(dl, f.font, f.U(19.f), f.P(cx0 + 12.f, cy - 10.f), white, titles[d], f.U(cell_w - 16.f));
        }
    }
    dl->PopClipRect();
    // Scroll position, when the list is longer than the disc.
    const float content = ys.empty() ? 0.f : ys.back() + RowHeight(rows.back()) + 20.f;
    const float view = g.bottom - g.top;
    if (content > view + 1.f) {
        const float x = std::min(g.value_r + 16.f, f.cw - 10.f);
        const float t0 = g.top + 12.f, t1 = g.bottom - 12.f;
        const float len = std::max(30.f, (t1 - t0) * view / content);
        const float pos = t0 + (t1 - t0 - len) * std::clamp(g_ui.scroll / (content - view), 0.f, 1.f);
        dl->AddRectFilled(f.P(x, t0), f.P(x + 5.f, t1), Col(PS4_UI_INK, 0.3f * alpha), f.U(3.f));
        dl->AddRectFilled(f.P(x, pos), f.P(x + 5.f, pos + len), Col(PS4_UI_WHITE, alpha), f.U(3.f));
    }
}

// Width of one prompt (glyphs, gap, label), units.
struct PromptGlyphs {
    Button buttons[2];
    int count = 0;
    const char* keys[2] = {nullptr, nullptr};
    int key_count = 0;
};

PromptGlyphs GlyphsFor(const Frame& f, PromptAct act, bool binding) {
    PromptGlyphs g;
    if (f.source == Source::Pad) {
        switch (act) {
        case PChange:
            g.buttons[g.count++] = Button::DpadLR;
            break;
        case PConfirm:
            g.buttons[g.count++] = Button::Cross;
            break;
        case PSquare:
            g.buttons[g.count++] = Button::Square;
            break;
        case PTriangle:
            g.buttons[g.count++] = Button::Triangle;
            break;
        case PPages:
            g.buttons[g.count++] = Button::L1;
            g.buttons[g.count++] = Button::R1;
            break;
        case PBack:
            g.buttons[g.count++] = Button::Circle;
            break;
        }
    } else if (f.source != Source::Touch) {
        switch (act) {
        case PChange:
            g.keys[g.key_count++] = "<";
            g.keys[g.key_count++] = ">";
            break;
        case PConfirm:
            g.keys[g.key_count++] = "Enter";
            break;
        case PSquare:
            if (!binding) {
                g.keys[g.key_count++] = "Backspace";
            }
            break;
        case PTriangle:
            g.keys[g.key_count++] = "Backspace";
            break;
        case PPages:
            g.keys[g.key_count++] = "Q";
            g.keys[g.key_count++] = "E";
            break;
        case PBack:
            g.keys[g.key_count++] = "Esc";
            break;
        }
    }
    return g;
}

// Draws the prompts right-aligned at xr, vertically centred at cy; on_paper draws INK labels for a dialogue box.
// Returns the leading x (units).
float DrawPrompts(const Frame& f, const std::vector<Prompt>& prompts, float xr, float cy, bool on_paper, bool binding) {
    ImDrawList* dl = f.dl;
    const float gh = 30.f, size = 19.f;
    float x = xr;
    for (auto it = prompts.rbegin(); it != prompts.rend(); ++it) {
        const PromptGlyphs g = GlyphsFor(f, it->act, binding);
        if (f.source == Source::Touch) {
            if (it->act == PChange || it->act == PConfirm || it->act == PPages) {
                continue; // a finger taps the row, its arrows or the tabs
            }
            const float w = f.TextW(size, it->label.c_str()) + 36.f;
            const ImVec2 a = f.P(x - w, cy - 21.f), b = f.P(x, cy + 21.f);
            dl->AddRectFilled(a, b, on_paper ? Col(PS4_UI_ROW) : Col(PS4_UI_WHITE, 0.16f), f.U(21.f));
            dl->AddRect(a, b, Col(PS4_UI_WHITE, on_paper ? 0.f : 0.6f), f.U(21.f), 0, f.U(1.5f));
            f.Label(size, x - w + 18.f, cy - size * 0.54f, Col(PS4_UI_WHITE), it->label.c_str(), true);
            g_ui.hits.push_back({a, b, HitKind::Prompt, it->act});
            x -= w + 12.f;
            continue;
        }
        if (g.count == 0 && g.key_count == 0) {
            continue;
        }
        const float lw = f.TextW(size, it->label.c_str()) + 4.f;
        float gw = 0.f;
        for (int i = 0; i < g.count; ++i) {
            gw += GlyphWidth(g.buttons[i], gh) + (i ? 4.f : 0.f);
        }
        for (int i = 0; i < g.key_count; ++i) {
            gw += KeyCapWidth(f.font, f.U(gh), g.keys[i]) / f.s + (i ? 4.f : 0.f);
        }
        const float w = gw + 8.f + lw;
        float gx = x - w;
        const float start = gx;
        for (int i = 0; i < g.count; ++i) {
            Glyph(dl, f.font, f.P(gx, cy - gh * 0.5f), f.U(gh), g.buttons[i], f.style);
            gx += GlyphWidth(g.buttons[i], gh) + 4.f;
        }
        for (int i = 0; i < g.key_count; ++i) {
            KeyCap(dl, f.font, f.P(gx, cy - gh * 0.5f), f.U(gh), g.keys[i]);
            gx += KeyCapWidth(f.font, f.U(gh), g.keys[i]) / f.s + 4.f;
        }
        if (on_paper) {
            f.Label(size, gx + 4.f, cy - size * 0.54f, Col(PS4_UI_INK), it->label.c_str(), true);
        } else {
            f.Label(size, gx + 4.f, cy - size * 0.54f, Col(PS4_UI_WHITE), it->label.c_str(), true, 1.5f);
        }
        g_ui.hits.push_back({f.P(start - 4.f, cy - 24.f), f.P(x + 4.f, cy + 24.f), HitKind::Prompt, it->act});
        x = start - 22.f;
    }
    return x;
}

// ---- The page list, the header and the Games page ----

// The torn edge between the two games, as in the launcher: across 0..1 of its width, down 0..1.
constexpr ImVec2 kTear[] = {{1.f, 0.f}, {0.83f, 0.14f}, {0.97f, 0.17f}, {0.63f, 0.38f}, {0.78f, 0.41f},
                            {0.30f, 0.63f}, {0.47f, 0.66f}, {0.08f, 0.86f}, {0.18f, 0.89f}, {0.f, 1.f}};
constexpr ImVec2 kSmallTear[] = {{1.f, 0.f}, {0.6f, 0.44f}, {0.82f, 0.52f}, {0.f, 1.f}}; // of the header's corner

struct Tear {
    float x0, x1, y0, y1; // units: its leftmost and rightmost x, top and bottom
    const ImVec2* shape = kTear;
    int points = static_cast<int>(std::size(kTear));
    ImVec2 At(int i) const { return ImVec2(x0 + shape[i].x * (x1 - x0), y0 + shape[i].y * (y1 - y0)); }
    float X(float y) const {
        const float t = std::clamp((y - y0) / (y1 - y0), 0.f, 1.f);
        int i = 0;
        while (i < points - 2 && shape[i + 1].y < t) {
            ++i;
        }
        const float u = (t - shape[i].y) / (shape[i + 1].y - shape[i].y);
        return x0 + (shape[i].x + u * (shape[i + 1].x - shape[i].x)) * (x1 - x0);
    }
};

// The torn white paper along the edge.
void DrawTearPaper(const Frame& f, const Tear& t, float k) {
    static constexpr float left[] = {8.f, 14.f, 9.f, 13.f, 8.f, 15.f, 9.f, 14.f, 9.f, 13.f}, right[] = {9.f, 6.f, 12.f, 7.f, 11.f, 6.f, 12.f, 7.f, 10.f, 7.f};
    std::vector<ImVec2> pts;
    for (int i = 0; i < t.points; ++i) {
        pts.push_back(f.P(t.At(i).x + right[i], t.At(i).y));
    }
    for (int i = t.points - 1; i >= 0; --i) {
        pts.push_back(f.P(t.At(i).x - left[i], t.At(i).y));
    }
    f.dl->AddConcavePolyFilled(pts.data(), static_cast<int>(pts.size()), Raw(PS4_UI_WHITE, k));
}

// Persona 5's red in a box of units: shards, cracks and stars inside each other around (cx, cy).
void DrawRedArea(const Frame& f, float x0, float y0, float x1, float y1, float cx, float cy, float star, float k) {
    ImDrawList* dl = f.dl;
    dl->PushClipRect(f.P(x0, y0), f.P(x1, y1), true);
    dl->AddRectFilled(f.P(x0, y0), f.P(x1, y1), Raw(PS4_UI_P5_RED, k));
    const float w = x1 - x0, h = y1 - y0;
    const auto p = [&](float x, float y) { return f.P(x0 + x * w, y0 + y * h); };
    dl->AddTriangleFilled(p(0.05f, 0.f), p(0.42f, 0.f), p(0.2f, 0.4f), Raw(PS4_UI_P5_DEEP, k));
    dl->AddTriangleFilled(p(1.f, 0.42f), p(1.f, 0.86f), p(0.74f, 0.62f), Raw(PS4_UI_P5_DEEP, k));
    dl->AddTriangleFilled(p(0.66f, 0.f), p(1.f, 0.f), p(1.f, 0.3f), Raw(PS4_UI_P5_BLACK, k));
    dl->AddTriangleFilled(p(0.93f, 0.f), p(1.f, 0.f), p(1.f, 0.09f), Raw(PS4_UI_P5_CYAN, k));
    if (star > 0.f) {
        for (int i = 0; i < 5; ++i) {
            const float grow = static_cast<float>(i);
            Star(dl, f.P(cx, cy), f.U(star * (0.4f + 0.3f * grow)), 0.16f, Raw(PS4_UI_P5_BLACK, (0.55f - 0.09f * grow) * k), f.U(5.f));
        }
        const ImVec2 crack[] = {p(0.12f, 0.f), p(0.42f, 0.36f), p(1.f, 0.2f)}, other[] = {p(0.42f, 0.36f), p(0.76f, 0.64f), p(0.6f, 1.f)};
        dl->AddPolyline(crack, 3, Raw(PS4_UI_P5_BLACK, 0.8f * k), ImDrawFlags_None, f.U(5.f));
        dl->AddPolyline(other, 3, Raw(PS4_UI_P5_BLACK, 0.8f * k), ImDrawFlags_None, f.U(5.f));
    }
    dl->PopClipRect();
}

// Persona 3's triangle mosaic: a cluster hanging from the top, its right end at x (units).
void DrawMosaic(const Frame& f, float x, float y, float side, float k) {
    static constexpr struct { int column, row; bool up; unsigned tint; } tiles[] = {
        {0, 0, false, PS4_UI_PINK}, {1, 0, true, PS4_UI_CYAN}, {2, 0, false, PS4_UI_YELLOW}, {3, 0, true, PS4_UI_PURPLE},
        {4, 0, false, PS4_UI_CYAN}, {5, 0, true, PS4_UI_LIME}, {3, 1, false, PS4_UI_LIME}, {4, 1, true, PS4_UI_PINK},
        {5, 1, false, PS4_UI_YELLOW}, {5, 2, true, PS4_UI_CYAN}, {4, 2, false, PS4_UI_PURPLE}};
    const float half = side * 0.5f, tall = side * 0.866f;
    for (const auto& t : tiles) {
        const float cx = x - (6.f - static_cast<float>(t.column)) * half, top = y + static_cast<float>(t.row) * tall;
        const float tip = t.up ? top : top + tall, base = t.up ? top + tall : top;
        f.dl->AddTriangleFilled(f.P(cx, tip), f.P(cx + half, base), f.P(cx - half, base), Raw(t.tint, 0.9f * k));
    }
}

bool BothGames() { return Mounted(PS4GPU_GAME_PERSONA3) && Mounted(PS4GPU_GAME_PERSONA5); }

// The other game shows through a tear in the header's corner.
void DrawCorner(const Frame& f, float k) {
    const float x1 = f.x1 - 150.f, x0 = x1 - 44.f, y1 = kHeaderH - (g_p5 ? 4.f : 0.f);
    const Tear tear{x0, x1, 0.f, y1, kSmallTear, static_cast<int>(std::size(kSmallTear))};
    std::vector<ImVec2> pts{f.P(f.cw, 0.f), f.P(f.cw, y1)};
    for (int i = tear.points - 1; i >= 0; --i) {
        pts.push_back(f.P(tear.At(i).x, tear.At(i).y));
    }
    f.dl->AddConcavePolyFilled(pts.data(), static_cast<int>(pts.size()), Raw(g_p5 ? PS4_UI_PANEL : PS4_UI_P5_RED, k));
    if (g_p5) {
        DrawMosaic(f, f.cw + 4.f, 0.f, 24.f, k);
    } else {
        f.dl->AddTriangleFilled(f.P(f.cw - 90.f, 0.f), f.P(f.cw, 0.f), f.P(f.cw, y1 * 0.8f), Raw(PS4_UI_P5_BLACK, k));
        f.dl->AddTriangleFilled(f.P(x1 + 6.f, y1), f.P(x1 + 60.f, y1), f.P(x1 + 40.f, 24.f), Raw(PS4_UI_P5_DEEP, k));
    }
    DrawTearPaper(f, tear, k);
    if (!g_p5) {
        f.dl->AddRectFilled(f.P(x0 - 10.f, y1 - 1.f), f.P(f.cw, y1 + 5.f), Raw(PS4_UI_WHITE, k));
    }
}

// The title, the marks of the games and, down the side, the pages: like the main menus of the two games.
void DrawHeader(const Frame& f, const ListGeometry& g, bool cards, float k) {
    ImDrawList* dl = f.dl;
    const bool corner = BothGames() && !(cards && !g_p5);
    if (corner) {
        DrawCorner(f, k);
    }
    const float slide = (1.f - k) * -30.f, title = 50.f, middle = kHeaderH * 0.5f + 2.f;
    if (g_p5) {
        CutLetters(dl, f.heading, f.U(title * 0.86f), f.P(f.x0 + slide, middle - title * 0.48f), "SETTINGS", k);
    } else {
        f.Head(title, f.x0 + slide + 3.f, middle + 3.f, Col(PS4_UI_INK, k), "SETTINGS");
        f.Head(title, f.x0 + slide, middle, Col(PS4_UI_WHITE, k), "SETTINGS");
        Sparkle(dl, f.P(f.x0 + f.HeadW(title, "SETTINGS") + 14.f + slide, middle - 18.f), f.U(10.f), Col(PS4_UI_YELLOW, k));
    }
    if (g_games_known) {
        static constexpr int order[] = {PS4GPU_GAME_PERSONA3, PS4GPU_GAME_PERSONA4, PS4GPU_GAME_PERSONA5};
        float x = f.x1 - 2.f * 46.f - 18.f;
        for (int game : order) {
            GameMark(dl, f.heading, f.P(x, kHeaderH * 0.5f), f.U(19.f), kNumbers[game], Mounted(game), k);
            x += 46.f;
        }
        g_ui.hits.push_back({f.P(f.x1 - 140.f, 4.f), f.P(f.cw, kHeaderH), HitKind::Tab, PS4GPU_MENU_PAGE_GAMES});
    }

    const bool marks = f.source != Source::Touch;
    if (f.narrow) {
        // The pages in a line, as large as fits, with the keys that turn them at its ends.
        const float gh = 26.f, side = marks ? 44.f : 0.f, y = kHeaderH + kTabsH * 0.5f - 4.f;
        float all = 0.f;
        for (const char* name : PageNames) {
            all += f.HeadW(30.f, name) / 30.f;
        }
        const float gap = 20.f, room = f.x1 - f.x0 - 2.f * side;
        const float size = std::min(34.f, (room - gap * static_cast<float>(PageCount - 1)) / all);
        const float space = (room - all * size) / static_cast<float>(PageCount - 1);
        for (int next = 0; marks && next < 2; ++next) {
            const float x = next ? f.x1 - 34.f : f.x0;
            if (f.source == Source::Pad) {
                Glyph(dl, f.font, f.P(x, y - gh * 0.5f), f.U(gh), next ? Button::R1 : Button::L1, f.style);
            } else {
                KeyCap(dl, f.font, f.P(x, y - gh * 0.5f), f.U(gh), next ? "E" : "Q");
            }
            g_ui.hits.push_back({f.P(x - 6.f, y - 24.f), f.P(x + 40.f, y + 24.f), next ? HitKind::PageNext : HitKind::PagePrev});
        }
        float x = f.x0 + side;
        for (int i = 0; i < PageCount; ++i) {
            const bool here = i == g_ui.page;
            const float w = f.HeadW(size, PageNames[i]);
            if (g_p5 && here) {
                CrookedBox(dl, f.P(x - 10.f, y - 20.f), f.P(x + w + 11.f, y + 20.f), f.U(6.f), Col(PS4_UI_WHITE, k));
                CrookedBox(dl, f.P(x - 6.f, y - 16.f), f.P(x + w + 7.f, y + 16.f), f.U(5.f), Col(PS4_UI_P5_BLACK, k));
            }
            f.Head(size, x, y, g_p5 || here ? Col(PS4_UI_WHITE, k) : Raw(PS4_UI_PALE, k), PageNames[i], g_p5 && here ? 0.f : here ? 3.5f : 2.f, k);
            if (!g_p5 && here) {
                dl->AddRectFilled(f.P(x, y + 17.f), f.P(x + w, y + 21.f), Col(PS4_UI_YELLOW, k), f.U(2.f));
            }
            g_ui.hits.push_back({f.P(x - space * 0.5f, y - kTabsH * 0.5f), f.P(x + w + space * 0.5f, y + kTabsH * 0.5f), HitKind::Tab, i});
            x += w + space;
        }
        return;
    }
    // The pages, following the leading edge of the list.
    const float top = g.top + 14.f + (marks ? 34.f : 0.f), bottom = g.bottom - 14.f - (marks ? 34.f : 0.f);
    const float step = std::min(58.f, (bottom - top) / static_cast<float>(PageCount));
    const auto page_mark = [&](bool next, float y) {
        const float gh = 28.f, x = f.x0 + 4.f;
        if (f.source == Source::Pad) {
            Glyph(dl, f.font, f.P(x, y - gh * 0.5f), f.U(gh), next ? Button::R1 : Button::L1, f.style);
        } else {
            KeyCap(dl, f.font, f.P(x, y - gh * 0.5f), f.U(gh), next ? "E" : "Q");
        }
        g_ui.hits.push_back({f.P(x - 6.f, y - 20.f), f.P(x + 60.f, y + 20.f), next ? HitKind::PageNext : HitKind::PagePrev});
    };
    if (marks) {
        page_mark(false, top - 16.f);
    }
    for (int i = 0; i < PageCount; ++i) {
        const bool here = i == g_ui.page;
        const float y = top + step * (static_cast<float>(i) + 0.5f);
        const float size = std::min(here ? 46.f : 36.f, step * (here ? 0.86f : 0.68f));
        const float x = f.x0 + 4.f + slide, w = f.HeadW(size, PageNames[i]);
        if (g_p5) {
            if (here) {
                CrookedBox(dl, f.P(x - 14.f, y - size * 0.54f), f.P(x + w + 18.f, y + size * 0.56f), f.U(9.f), Col(PS4_UI_WHITE, k));
                CrookedBox(dl, f.P(x - 9.f, y - size * 0.46f), f.P(x + w + 13.f, y + size * 0.47f), f.U(8.f), Col(PS4_UI_P5_BLACK, k));
            }
            f.Head(size, x, y, Col(PS4_UI_WHITE, k), PageNames[i], here ? 0.f : 2.5f, k);
        } else {
            f.Head(size, x, y, here ? Col(PS4_UI_WHITE, k) : Raw(PS4_UI_PALE, k), PageNames[i], here ? 4.f : 2.5f, k);
            if (here) {
                Sparkle(dl, f.P(x + w + 12.f, y - size * 0.3f), f.U(8.f), Col(PS4_UI_YELLOW, k));
            }
        }
        g_ui.hits.push_back({f.P(0.f, y - step * 0.5f), f.P(f.x0 + kNavW - 10.f, y + step * 0.5f), HitKind::Tab, i});
    }
    if (marks) {
        page_mark(true, top + step * static_cast<float>(PageCount) + 16.f);
    }
}

// A button of the Games page in its game's style.
void DrawCardButton(const Frame& f, const Row& r, int index, float x, float y, float w, float h, bool focused, float k) {
    ImDrawList* dl = f.dl;
    const float size = 25.f, tx = x + (w - f.HeadW(size, r.label.c_str())) * 0.5f, cy = y + h * 0.5f;
    if (r.game == PS4GPU_GAME_PERSONA3) {
        dl->AddRectFilled(f.P(x + 5.f, y + 5.f), f.P(x + w + 5.f, y + h + 5.f), Raw(PS4_UI_INK, k), f.U(h * 0.5f));
        dl->AddRectFilled(f.P(x, y), f.P(x + w, y + h), Raw(PS4_UI_WHITE, k), f.U(h * 0.5f));
        dl->AddRectFilled(f.P(x + 4.f, y + 4.f), f.P(x + w - 4.f, y + h - 4.f), Raw(focused ? PS4_UI_ORANGE : PS4_UI_ROW, k), f.U(h * 0.5f));
        f.Head(size, tx, cy, Raw(focused ? PS4_UI_INK : PS4_UI_WHITE, k), r.label.c_str());
    } else {
        // Black paper on white, or turned around with the focus; Persona 4's has the yellow under it.
        const unsigned edge = focused ? PS4_UI_P5_BLACK : r.game == PS4GPU_GAME_PERSONA5 ? PS4_UI_WHITE : PS4_UI_P5_BLACK;
        CrookedBox(dl, f.P(x + 5.f, y + 7.f), f.P(x + w + 7.f, y + h + 7.f), f.U(7.f), Raw(r.game == PS4GPU_GAME_PERSONA5 ? PS4_UI_P5_DEEP : PS4_UI_P4_SHADE, k));
        CrookedBox(dl, f.P(x, y), f.P(x + w, y + h), f.U(7.f), Raw(edge, k));
        CrookedBox(dl, f.P(x + 4.f, y + 4.f), f.P(x + w - 4.f, y + h - 4.f), f.U(6.f), Raw(focused ? PS4_UI_WHITE : PS4_UI_P5_BLACK, k));
        f.Head(size, tx, cy, Raw(focused ? PS4_UI_P5_BLACK : PS4_UI_WHITE, k), r.label.c_str());
    }
    if (focused && f.source != Source::Touch) {
        Sparkle(dl, f.P(x + 2.f, y + 2.f), f.U(13.f), Raw(r.game == PS4GPU_GAME_PERSONA4 ? PS4_UI_P5_BLACK : PS4_UI_YELLOW, k));
    }
    g_ui.cards[static_cast<size_t>(index)] = ImVec4(x, y, x + w, y + h);
    if (!Modal()) {
        g_ui.hits.push_back({f.P(x, y), f.P(x + w, y + h), HitKind::Row, index});
    }
}

const char* StateText(int game) {
    switch (g_games.games[game].state) {
    case PS4GPU_GAME_RUNNING:
        return "PLAYING NOW";
    case PS4GPU_GAME_ADDED:
        return "ADDED";
    case PS4GPU_GAME_NOT_USABLE:
        return "NOT USABLE";
    default:
        return "NOT ADDED";
    }
}

std::string Count(int n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

// What a game brings: "25 songs", "53 add-ons", its note, and whose menus are used.
std::vector<std::string> Facts(const HostCopy& host, int game, bool narrow) {
    const auto& g = g_games.games[game];
    const std::string songs = Count(g.songs, "song", "songs"), add_ons = Count(g.dlc.entry_count, "add-on", "add-ons");
    std::vector<std::string> out;
    if (narrow) {
        out.push_back(songs + ", " + add_ons);
    } else {
        out = {songs + " on the disc", add_ons};
    }
    if (g.note[0]) {
        out.push_back(g.note);
    }
    const int look = LookIsP5(host) ? PS4GPU_GAME_PERSONA5 : PS4GPU_GAME_PERSONA3;
    if (game == look) {
        out.push_back("Its menus are used");
    }
    return out;
}

// The Games page on a narrow canvas: the games below each other.
void DrawGamesNarrow(const Frame& f, const HostCopy& host, const std::vector<Row>& rows, const ListGeometry& g, float k, float text_k) {
    ImDrawList* dl = f.dl;
    const float height = g.bottom + 2.f - g.top, band = height * 0.355f;
    const float tops[PS4GPU_GAMES + 1] = {g.top, g.top + band, g.top + 2.f * band, g.bottom + 2.f};
    const float lean = 9.f; // each edge between two games falls to the left by this much
    const float w = f.cw + 2.f;
    dl->PushClipRect(f.P(0.f, g.top - lean - 4.f), f.P(f.cw, g.bottom + 2.f), true);
    for (int game = 0; game < PS4GPU_GAMES; ++game) { // Persona 3, 5, 4: each lies over the end of the one above
        const float y0 = tops[game], y1 = tops[game + 1] + lean;
        const auto sheet = [&](float up, ImU32 col) {
            dl->AddQuadFilled(f.P(-2.f, y0 + lean - up), f.P(w, y0 - lean - up), f.P(w, y1), f.P(-2.f, y1), col);
        };
        sheet(7.f, Raw(PS4_UI_WHITE, k));
        if (game == PS4GPU_GAME_PERSONA3) {
            sheet(0.f, Raw(PS4_UI_PANEL, k));
            DrawMosaic(f, f.cw + 6.f, y0 - lean, 40.f, k);
        } else if (game == PS4GPU_GAME_PERSONA5) {
            sheet(0.f, Raw(PS4_UI_P5_RED, k));
            dl->PushClipRect(f.P(0.f, y0 + lean), f.P(f.cw, y1), true);
            dl->AddTriangleFilled(f.P(f.cw, y0), f.P(f.cw, y1), f.P(f.cw - 150.f, y1), Raw(PS4_UI_P5_DEEP, k));
            for (int i = 0; i < 4; ++i) {
                const float grow = static_cast<float>(i);
                Star(dl, f.P(f.cw - 80.f, (y0 + y1) * 0.5f), f.U(34.f + 28.f * grow), 0.16f, Raw(PS4_UI_P5_BLACK, (0.5f - 0.1f * grow) * k), f.U(5.f));
            }
            dl->PopClipRect();
        } else {
            sheet(0.f, Raw(PS4_UI_P4_YELLOW, k));
            for (int row = 0; row < 16; ++row) {
                for (int column = 0; column < 14; ++column) {
                    const float y = y0 + 12.f + static_cast<float>(row) * 13.f;
                    dl->AddCircleFilled(f.P(f.cw - 205.f + static_cast<float>(column) * 15.f + (row % 2 ? 7.5f : 0.f), y),
                                        f.U(0.8f + 5.f * static_cast<float>(column) / 14.f), Raw(PS4_UI_P4_SHADE, 0.8f * k), 12);
                }
            }
        }
        const bool there = Mounted(game), four = game == PS4GPU_GAME_PERSONA4, five = game == PS4GPU_GAME_PERSONA5;
        if (!there) {
            sheet(0.f, Raw(PS4_UI_P5_BLACK, 0.72f * k));
        }
        // The name, then its subtitle and state, the facts and the buttons, spread over the band.
        const float space = tops[game + 1] - y0, x = f.x0, room = f.x1 - f.x0;
        const float part = std::clamp(space / 212.f, 0.7f, 1.3f), size = std::min(50.f * part, 50.f * room / (f.HeadW(50.f, kNames[game]) * 1.45f));
        const unsigned ink = four && there ? PS4_UI_P5_BLACK : PS4_UI_WHITE;
        float y = y0 + 14.f * part;
        if (five) {
            CutLetters(dl, f.heading, f.U(size * 0.92f), f.P(x, y), kNames[game], text_k * (there ? 1.f : 0.6f));
        } else {
            if (!four) {
                f.Head(size, x + 3.f, y + size * 0.54f + 3.f, Raw(PS4_UI_INK, text_k), kNames[game]);
            }
            f.Head(size, x, y + size * 0.54f, Raw(ink, text_k), kNames[game]);
        }
        y += size + 6.f * part + 14.f;
        const float sub = 24.f, tag = 19.f, sw = f.HeadW(sub, kSubtitles[game]), tx = x + sw + 26.f, tw = f.HeadW(tag, StateText(game));
        if (five) {
            CrookedBox(dl, f.P(x - 6.f, y - 14.f), f.P(x + sw + 10.f, y + 14.f), f.U(4.f), Raw(PS4_UI_P5_BLACK, text_k));
        }
        f.Head(sub, x + 1.f, y, Raw(ink, text_k), kSubtitles[game]);
        const bool playing = g_games.games[game].state == PS4GPU_GAME_RUNNING;
        const unsigned paper = four && there ? PS4_UI_P5_BLACK : playing ? (five ? PS4_UI_P5_CYAN : PS4_UI_YELLOW) : PS4_UI_WHITE;
        if (game == PS4GPU_GAME_PERSONA3) {
            dl->AddRectFilled(f.P(tx, y - 14.f), f.P(tx + tw + 24.f, y + 14.f), Raw(paper, text_k), f.U(14.f));
        } else {
            CrookedBox(dl, f.P(tx, y - 14.f), f.P(tx + tw + 24.f, y + 14.f), f.U(4.f), Raw(paper, text_k));
        }
        f.Head(tag, tx + 12.f, y, Raw(four && there ? PS4_UI_P4_YELLOW : PS4_UI_INK, text_k), StateText(game));
        y += 14.f + 8.f * part;
        for (const auto& fact : there ? Facts(host, game, true) : std::vector<std::string>{AbsentNote(game)}) {
            TextFit(dl, f.font, f.U(20.f), f.P(x + 1.f, y), Raw(ink, text_k), fact.c_str(), f.U(room));
            y += 24.f;
        }
        const float bh = std::min(46.f, space * 0.24f), lowest = tops[game + 1] - lean - bh - 8.f;
        const auto button_w = [&](const Row& row) { return f.HeadW(25.f, row.label.c_str()) + 40.f; };
        const bool beside = y + 2.f > lowest; // no room below the facts: to the right of them
        float bx = x, all = -10.f;
        for (const Row& row : rows) {
            all += row.game == game ? button_w(row) + 16.f : 0.f;
        }
        if (beside) {
            bx = f.x1 - all;
        }
        for (size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].game == game) {
                const float bw = button_w(rows[i]);
                DrawCardButton(f, rows[i], static_cast<int>(i), bx, beside ? lowest - 2.f : std::min(y + 6.f * part, lowest), bw, bh,
                               static_cast<int>(i) == g_ui.focus[g_ui.page], text_k);
                bx += bw + 16.f;
            }
        }
    }
    dl->PopClipRect();
}

// The Games page: the two games on either side of a tear, as in the launcher, and Persona 4 on a strip below.
void DrawGames(const Frame& f, const HostCopy& host, const std::vector<Row>& rows, const ListGeometry& g, float k_open, float k_page) {
    ImDrawList* dl = f.dl;
    const float k = k_open, text_k = k_open * (0.25f + 0.75f * k_page);
    if (g.narrow) {
        g_ui.cards.assign(rows.size(), ImVec4());
        DrawGamesNarrow(f, host, rows, g, k, text_k);
        return;
    }
    const float y0 = g_p5 ? g.top : 0.f, y1 = g.bottom + 2.f, height = g.bottom - g.top;
    const float strip = std::clamp(height * 0.24f, 84.f, 140.f), split = y1 - strip;
    const float edge = ListEdge(g, (g.top + g.bottom) * 0.5f), wide = f.cw - edge;
    const Tear tear{edge + wide * 0.45f, edge + wide * 0.56f, y0, split + 12.f};
    const auto edge_at = [&](float y) { return std::min(ListEdge(g, y), f.cw); };
    // Persona 5's half, then Persona 3's over it.
    DrawRedArea(f, tear.x0, y0, f.cw + 2.f, split + 12.f, f.cw - 110.f, split - 40.f, 130.f, k);
    if (!Mounted(PS4GPU_GAME_PERSONA5)) {
        dl->AddRectFilled(f.P(tear.x0, y0), f.P(f.cw + 2.f, split + 12.f), Raw(PS4_UI_P5_BLACK, 0.72f * k));
    }
    std::vector<ImVec2> half;
    for (int i = 0; i < tear.points; ++i) {
        half.push_back(f.P(tear.At(i).x, tear.At(i).y));
    }
    constexpr int steps = 24;
    for (int i = steps; i >= 0; --i) {
        const float y = y0 + (split + 12.f - y0) * static_cast<float>(i) / steps;
        half.push_back(f.P(edge_at(y), y));
    }
    dl->AddConcavePolyFilled(half.data(), static_cast<int>(half.size()), Raw(PS4_UI_PANEL, k));
    DrawMosaic(f, tear.X(y0) - 34.f, y0, f.touch ? 34.f : 44.f, k);
    if (!Mounted(PS4GPU_GAME_PERSONA3)) {
        dl->AddConcavePolyFilled(half.data(), static_cast<int>(half.size()), Raw(PS4_UI_INK, 0.72f * k));
    }
    DrawTearPaper(f, tear, k);
    // Persona 4's strip.
    const float rise = 12.f;
    const auto quad = [&](float up, ImU32 col) {
        dl->AddQuadFilled(f.P(edge_at(split + rise), split + rise - up), f.P(f.cw + 2.f, split - rise - up), f.P(f.cw + 2.f, y1), f.P(edge_at(y1), y1), col);
    };
    quad(8.f, Raw(PS4_UI_WHITE, k));
    quad(0.f, Raw(PS4_UI_P4_YELLOW, k));
    dl->PushClipRect(f.P(edge, split + rise), f.P(f.cw, y1), true);
    for (int row = 0; row < 12; ++row) {
        for (int column = 0; column < 26; ++column) {
            const float t = static_cast<float>(column) / 26.f;
            dl->AddCircleFilled(f.P(f.cw - 380.f + static_cast<float>(column) * 15.f + (row % 2 ? 7.5f : 0.f), split + 14.f + static_cast<float>(row) * 13.f),
                                f.U(0.8f + 5.4f * t), Raw(PS4_UI_P4_SHADE, 0.8f * k), 12);
        }
    }
    dl->PopClipRect();
    if (!Mounted(PS4GPU_GAME_PERSONA4)) {
        quad(0.f, Raw(PS4_UI_P5_BLACK, 0.74f * k));
    }
    // The leading edge over all of it.
    if (g_p5) {
        dl->AddQuadFilled(f.P(edge_at(y0) - 14.f, y0), f.P(edge_at(y0) + 3.f, y0), f.P(edge_at(y1) + 2.f, y1), f.P(edge_at(y1) - 9.f, y1), Raw(PS4_UI_WHITE, k));
        dl->AddQuadFilled(f.P(edge_at(y0) - 14.f, y0 - 1.f), f.P(f.cw + 2.f, y0 - 9.f), f.P(f.cw + 2.f, y0 + 1.f), f.P(edge_at(y0), y0 + 5.f), Raw(PS4_UI_WHITE, k));
    } else {
        dl->PushClipRect(f.P(0.f, 0.f), f.P(f.cw, y1), true);
        dl->AddCircle(f.P(g.c.x, g.c.y), f.U(g.r), Raw(PS4_UI_WHITE, k), 0, f.U(6.f));
        DottedRing(dl, f.P(g.c.x, g.c.y), f.U(g.r + 26.f), f.U(10.f), f.U(14.f), f.U(5.f), Raw(PS4_UI_WHITE, 0.9f * k), 2.2f, 4.1f);
        dl->PopClipRect();
    }

    g_ui.cards.assign(rows.size(), ImVec4());
    const float scale = std::clamp((split - g.top) / 420.f, 0.6f, 1.3f);
    for (int game = 0; game < PS4GPU_GAMES; ++game) {
        const bool there = Mounted(game), four = game == PS4GPU_GAME_PERSONA4;
        std::vector<int> buttons;
        for (size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].game == game) {
                buttons.push_back(static_cast<int>(i));
            }
        }
        const auto button = [&](int index, float x, float y, float h) {
            const float w = f.HeadW(25.f, rows[static_cast<size_t>(index)].label.c_str()) + 44.f;
            DrawCardButton(f, rows[static_cast<size_t>(index)], index, x, y, w, h, index == g_ui.focus[g_ui.page], text_k);
            return w;
        };
        const std::vector<std::string> facts = there ? Facts(host, game, scale < 0.8f) : std::vector<std::string>{AbsentNote(game)};
        const bool playing = g_games.games[game].state == PS4GPU_GAME_RUNNING;
        const float tag_size = 21.f;
        if (four) {
            const float cy = (split + rise + y1) * 0.5f, x = edge_at(cy) + 40.f, size = std::min(54.f, strip * 0.46f);
            const unsigned ink = there ? PS4_UI_P5_BLACK : PS4_UI_WHITE;
            f.Head(size, x, cy - size * 0.24f, Raw(ink, text_k), kNames[game]);
            f.Head(size * 0.4f, x + 2.f, cy + size * 0.42f, Raw(ink, text_k), kSubtitles[game]);
            // On a small screen the gaps shrink first, then the letters, so that the button hides nothing.
            const float tw = f.HeadW(tag_size, StateText(game)), name_end = x + f.HeadW(size, kNames[game]);
            float facts_w = 0.f, end = f.x1 - 20.f;
            for (const auto& fact : facts) {
                facts_w = std::max(facts_w, f.TextW(22.f, fact.c_str()));
            }
            for (int index : buttons) {
                end = std::min(end, f.x1 - f.HeadW(25.f, rows[static_cast<size_t>(index)].label.c_str()) - 64.f);
            }
            const float gap = std::clamp((end - name_end - tw - 26.f - facts_w) * 0.5f, 12.f, 34.f);
            const float left_w = std::max(end - name_end - tw - 26.f - 2.f * gap, 1.f), fact_size = std::clamp(22.f * left_w / std::max(facts_w, 1.f), 15.f, 22.f);
            float fx = name_end + gap + 10.f * (gap - 12.f) / 22.f, fy = cy - 16.f * static_cast<float>(facts.size() - 1) * 0.5f * 1.5f;
            CrookedBox(dl, f.P(fx, cy - 16.f), f.P(fx + tw + 26.f, cy + 16.f), f.U(5.f), Raw(there ? PS4_UI_P5_BLACK : PS4_UI_WHITE, text_k));
            f.Head(tag_size, fx + 13.f, cy, Raw(there ? PS4_UI_P4_YELLOW : PS4_UI_P5_BLACK, text_k), StateText(game));
            fx += tw + 26.f + gap;
            for (const auto& fact : facts) {
                f.Label(fact_size, fx, fy - 12.f, Raw(ink, text_k), fact.c_str());
                fy += 24.f;
            }
            for (int index : buttons) {
                const float w = f.HeadW(25.f, rows[static_cast<size_t>(index)].label.c_str()) + 44.f;
                button(index, f.x1 - w - 6.f, cy - 25.f, 50.f);
            }
            continue;
        }
        const bool five = game == PS4GPU_GAME_PERSONA5;
        float y = g.top + 26.f * scale;
        const float room = 1.f + std::max(0.f, five ? f.x1 - tear.x1 - 40.f : tear.x0 - edge - 70.f); // never below 1: a font has a size
        const float size = std::min(74.f * scale, 74.f * room / (f.HeadW(74.f, kNames[game]) * (five ? 1.45f : 1.f)));
        const auto left = [&](float at) { return five ? tear.x1 + (tear.x0 - tear.x1) * (at - tear.y0) / (tear.y1 - tear.y0) + 62.f : edge_at(at) + 40.f; };
        const float lead = left(y + 20.f);
        if (five) {
            CutLetters(dl, f.heading, f.U(size * 0.92f), f.P(lead, y), kNames[game], text_k * (there ? 1.f : 0.6f));
        } else {
            f.Head(size, lead + 4.f, y + size * 0.54f + 4.f, Raw(PS4_UI_INK, text_k), kNames[game]);
            f.Head(size, lead, y + size * 0.54f, Raw(PS4_UI_WHITE, text_k * (there ? 1.f : 0.6f)), kNames[game]);
        }
        y += size + 8.f * scale;
        const float sub = 27.f * std::max(scale, 0.8f), sx = left(y + 12.f);
        if (five) {
            CrookedBox(dl, f.P(sx - 4.f, y - 2.f), f.P(sx + f.HeadW(sub, kSubtitles[game]) + 18.f, y + sub + 2.f), f.U(5.f), Raw(PS4_UI_P5_BLACK, text_k));
        }
        f.Head(sub, sx + (five ? 8.f : 2.f), y + sub * 0.5f, Raw(PS4_UI_WHITE, text_k), kSubtitles[game]);
        y += sub + 18.f * scale;
        const float tw = f.HeadW(tag_size, StateText(game)), tx = left(y + 14.f);
        const unsigned tag = playing ? (five ? PS4_UI_P5_CYAN : PS4_UI_YELLOW) : PS4_UI_WHITE;
        if (five) {
            CrookedBox(dl, f.P(tx, y), f.P(tx + tw + 26.f, y + 30.f), f.U(5.f), Raw(tag, text_k));
        } else {
            dl->AddRectFilled(f.P(tx, y), f.P(tx + tw + 26.f, y + 30.f), Raw(tag, text_k), f.U(15.f));
        }
        f.Head(tag_size, tx + 13.f, y + 15.f, Raw(PS4_UI_INK, text_k), StateText(game));
        y += 30.f + 14.f * scale;
        for (const auto& fact : facts) {
            const float at = left(y + 12.f);
            f.Label(23.f, at + 2.f, y, Raw(PS4_UI_WHITE, text_k), fact.c_str());
            y += 23.f + 6.f * scale;
        }
        y += 14.f * scale;
        float bx = left(y + 25.f);
        for (int index : buttons) {
            bx += button(index, bx, y, 50.f) + 16.f;
        }
    }
}

void DrawBottomBar(const Frame& f, const std::vector<Prompt>& prompts, const std::string& help, unsigned help_color,
                   bool binding, float k) {
    ImDrawList* dl = f.dl;
    const float y0 = f.ch - f.bar;
    dl->AddRectFilled(f.P(0.f, y0), f.P(f.cw, f.ch), Col(PS4_UI_NIGHT, 0.94f * k));
    dl->AddLine(f.P(0.f, y0), f.P(f.cw, y0), Col(PS4_UI_WHITE, 0.25f * k), f.U(2.f));
    const float cy = f.ch - kBarH * 0.5f;
    const float left = DrawPrompts(f, prompts, f.x1, cy, false, binding);
    if (f.bar > kBarH) {
        TextFit(dl, f.font, f.U(19.f), f.P(f.x0, y0 + 13.f), Col(help_color, k), help.c_str(), f.U(f.x1 - f.x0));
    } else if (const float room = left - f.x0 - 16.f; f.narrow && !help.empty() && f.TextW(20.f, help.c_str()) > room) {
        // Two lines, smaller if they do not hold it.
        float size = 19.f;
        while (size > 13.f && TextSize(f.font, f.U(size), "A").y * 2.1f < f.font->CalcTextSizeA(f.U(size), FLT_MAX, f.U(room), help.c_str()).y) {
            size -= 1.f;
        }
        const float h = f.font->CalcTextSizeA(f.U(size), FLT_MAX, f.U(room), help.c_str()).y / f.s;
        dl->AddText(f.font, f.U(size), f.P(f.x0, cy - h * 0.5f), Col(help_color, k), help.c_str(), nullptr, f.U(room));
    } else if (!help.empty()) {
        const float size = 20.f;
        TextFit(dl, f.font, f.U(size), f.P(f.x0, cy - size * 0.54f), Col(help_color, k), help.c_str(),
                f.U(std::max(40.f, left - f.x0 - 16.f)));
    }
}

struct DialogSpec {
    std::string title;
    std::string body;
    std::vector<std::string> buttons;
    int primary = 0;
    float ring = -1.f;          // 0..1: countdown ring (press-to-bind), < 0 none
    std::string ring_text;
};

// A dialogue box over a dimmed screen: PAPER, a slanted ROW name tag, buttons in a row (the primary amber,
// red in Persona 5's look). Adds a DialogButton hit per button. prompts: the box's own prompt line (the quit question over the game).
void DrawDialog(const Frame& f, const DialogSpec& d, int focus, double opened, const std::vector<Prompt>* prompts) {
    ImDrawList* dl = f.dl;
    const float k = EaseOut(static_cast<float>((g_ui_time - opened) / 0.15));
    dl->AddRectFilled(ImVec2(0, 0), ImGui::GetIO().DisplaySize, Col(PS4_UI_INK, 0.55f * k));
    const float w = std::min(static_cast<float>(PS4_UI_PANEL_WIDTH) + 60.f, f.x1 - f.x0 - 20.f);
    const float body_size = 22.f, pad = 28.f;
    const float wrap = w - 2.f * pad - (d.ring >= 0.f ? 90.f : 0.f);
    const float body_h = d.body.empty() ? 0.f : TextSize(f.font, f.U(body_size), d.body.c_str(), nullptr).y / f.s;
    float body_lines_h = body_h;
    if (!d.body.empty()) {
        body_lines_h = f.font->CalcTextSizeA(f.U(body_size), FLT_MAX, f.U(wrap), d.body.c_str()).y / f.s;
    }
    const float btn_h = 50.f;
    const auto button_w = [&](size_t i) { return std::max(140.f, f.HeadW(25.f, d.buttons[i].c_str()) + 52.f); };
    float all_w = -14.f;
    for (size_t i = 0; i < d.buttons.size(); ++i) {
        all_w += button_w(i) + 14.f;
    }
    const bool below = all_w > w - 2.f * pad; // no room for the buttons in a line
    const float more_h = below ? (btn_h + 12.f) * static_cast<float>(d.buttons.size() - 1) : 0.f;
    const float h = 40.f + std::max(body_lines_h, d.ring >= 0.f ? 72.f : 0.f) + 28.f + btn_h + more_h + (prompts ? 44.f : 0.f) + 26.f;
    const float scale = 0.94f + 0.06f * k;
    const float cx = f.cw * 0.5f, cy = f.ch * 0.5f;
    const float x0 = cx - w * 0.5f * scale, y0 = cy - h * 0.5f * scale, x1 = cx + w * 0.5f * scale, y1 = cy + h * 0.5f * scale;
    if (g_p5) {
        CrookedBox(dl, f.P(x0 - 14.f, y0 - 10.f), f.P(x1 + 16.f, y1 + 12.f), f.U(12.f), Col(PS4_UI_P5_BLACK, k));
        CrookedBox(dl, f.P(x0 - 6.f, y0 - 2.f), f.P(x1 + 8.f, y1 + 5.f), f.U(8.f), Col(PS4_UI_WHITE, k));
    } else {
        dl->AddRectFilled(f.P(x0 + 6.f, y0 + 8.f), f.P(x1 + 6.f, y1 + 8.f), Col(PS4_UI_INK, 0.5f * k), f.U(10.f));
        dl->AddRectFilled(f.P(x0, y0), f.P(x1, y1), Col(PS4_UI_PAPER, k), f.U(10.f));
        dl->AddRect(f.P(x0, y0), f.P(x1, y1), Col(PS4_UI_WHITE, k), f.U(10.f), 0, f.U(3.f));
    }
    // Name tag over the top edge.
    const float ts = 27.f, tw = f.HeadW(ts, d.title.c_str()) + 44.f;
    NameTag(dl, f.P(x0 + 24.f, y0 - 22.f), f.P(x0 + 24.f + tw, y0 + 20.f), Col(PS4_UI_ROW, k));
    f.Head(ts, x0 + 46.f, y0 - 1.f, Col(PS4_UI_WHITE, k), d.title.c_str());
    float y = y0 + 40.f;
    float text_x = x0 + pad;
    if (d.ring >= 0.f) {
        const ImVec2 c = f.P(x0 + pad + 32.f, y + 34.f);
        dl->AddCircle(c, f.U(30.f), Col(PS4_UI_PAPER_LINE, k), 40, f.U(6.f));
        dl->PathArcTo(c, f.U(30.f), -1.5707963f, -1.5707963f + 6.2831853f * std::clamp(d.ring, 0.f, 1.f), 40);
        dl->PathStroke(Col(PS4_UI_ORANGE, k), ImDrawFlags_None, f.U(6.f));
        const float rs = 24.f, rw = f.TextW(rs, d.ring_text.c_str());
        f.Label(rs, x0 + pad + 32.f - rw * 0.5f, y + 34.f - rs * 0.66f, Col(PS4_UI_INK, k), d.ring_text.c_str(), true);
        text_x += 90.f;
    }
    if (!d.body.empty()) {
        dl->AddText(f.font, f.U(body_size), f.P(text_x, y), Col(PS4_UI_INK, k), d.body.c_str(), nullptr, f.U(wrap));
    }
    y += std::max(body_lines_h, d.ring >= 0.f ? 72.f : 0.f) + 28.f;
    // Buttons, right-aligned.
    float bx = x1 - pad;
    std::vector<std::pair<float, float>> spans(d.buttons.size());
    for (int i = static_cast<int>(d.buttons.size()) - 1; i >= 0; --i) {
        const float bw = button_w(static_cast<size_t>(i));
        spans[static_cast<size_t>(i)] = below ? std::pair(x0 + pad, x1 - pad) : std::pair(bx - bw, bx);
        bx -= bw + 14.f;
    }
    for (size_t i = 0; i < d.buttons.size(); ++i) {
        const auto [a, b] = spans[i];
        if (below && i > 0) {
            y += btn_h + 12.f;
        }
        const bool primary = static_cast<int>(i) == d.primary, focused = static_cast<int>(i) == focus;
        const ImVec2 p0 = f.P(a, y), p1 = f.P(b, y + btn_h);
        unsigned fill = primary ? PS4_UI_ORANGE : PS4_UI_WHITE, ink = primary ? PS4_UI_INK : PS4_UI_ROW;
        if (focused && !primary) {
            fill = PS4_UI_ROW;
            ink = PS4_UI_WHITE;
        }
        if (g_p5) {
            fill = primary ? PS4_UI_P5_RED : focused ? PS4_UI_P5_BLACK : PS4_UI_WHITE;
            ink = primary || focused ? PS4_UI_WHITE : PS4_UI_P5_BLACK;
            // The focused button stands on a black shadow.
            CrookedBox(dl, f.P(a + (focused ? 5.f : -2.f), y + (focused ? 6.f : -2.f)), f.P(b + (focused ? 6.f : 2.f), y + btn_h + (focused ? 7.f : 2.f)),
                       f.U(7.f), Col(PS4_UI_P5_BLACK, k));
        }
        Box(dl, p0, p1, Col(fill, k), f.U(8.f));
        if (!g_p5 && !primary && !focused) {
            dl->AddRect(p0, p1, Col(PS4_UI_PAPER_LINE, k), f.U(8.f), 0, f.U(2.f));
        }
        if (g_p5 && focused && f.source != Source::Touch) {
            Sparkle(dl, f.P(a + 18.f, y + btn_h * 0.5f), f.U(8.f), Col(PS4_UI_YELLOW, k));
        } else if (focused && f.source != Source::Touch) {
            dl->AddRect(f.P(a - 4.f, y - 4.f), f.P(b + 4.f, y + btn_h + 4.f), Col(primary ? PS4_UI_ROW : PS4_UI_ORANGE, k), f.U(10.f),
                        0, f.U(3.f));
            Sparkle(dl, f.P(a + 14.f, y + btn_h * 0.5f), f.U(7.f), Col(primary ? PS4_UI_ROW : PS4_UI_ORANGE, k));
        }
        const char* label = d.buttons[i].c_str();
        f.Head(25.f, (a + b - f.HeadW(25.f, label)) * 0.5f, y + btn_h * 0.5f, Col(ink, k), label);
        g_ui.hits.push_back({p0, p1, HitKind::DialogButton, static_cast<int>(i)});
    }
    if (prompts && !prompts->empty()) {
        DrawPrompts(f, *prompts, x1 - pad, y + btn_h + 30.f, true, false);
    }
}

// Dialog input: left / right move between the buttons, Cross or a click answers, Circle cancels (the last
// button). Returns the chosen button or -1. A dialog takes input only after 0.15 s.
int DialogInput(const Input& in, int count, int& focus, double opened) {
    if (in.dialog_click >= 0) {
        return in.dialog_click;
    }
    if (g_ui_time - opened < 0.15) {
        return -1;
    }
    if (in.left) {
        focus = std::max(0, focus - 1);
    }
    if (in.right) {
        focus = std::min(count - 1, focus + 1);
    }
    if (in.confirm) {
        return focus;
    }
    if (in.back) {
        return count - 1;
    }
    return -1;
}

std::vector<Prompt> DialogPrompts(const char* confirm, const char* back) {
    return {{PConfirm, confirm}, {PBack, back}};
}

void BuildUi(vk::Extent2D extent) {
    HostCopy host;
    int request;
    {
        std::scoped_lock lk{g_mutex};
        host = g_host;
        request = g_requested_page;
        g_requested_page = -1;
    }
    Frame f = MakeFrame(extent);
    g_p5 = LookIsP5(host);
    // Snapshots of the host's views: the prompts follow the controller labels, a capture or question shows
    // on every page.
    g_controls_valid = false;
    if (host.controls_view && host.controls_command) {
        host.controls_view(&g_controls_view, host.controls_user);
        g_controls_valid = true;
    }
    g_actions = Ps4GpuMenuActions{};
    if (host.actions_view) {
        host.actions_view(&g_actions, host.actions_user);
    }
    f.style = PadStyle(host);
    if (g_render.opened) {
        g_render.opened = false;
        g_code_shown = false;
        g_ui.open_t = g_ui_time;
        g_ui.dialog = Dialog::None;
        g_ui.editing = -1;
        g_ui.down = false;
        g_ui.hits.clear();
        g_ui.scroll = g_ui.scroll_target = 0.f;
        g_ui.band = -1.f;
        g_ui.keep_visible = true;
        g_status = Status{};
        if (request < 0) {
            std::fprintf(stderr, "[ps4gpu] settings page %s\n", PageNames[g_ui.page]);
        }
    }
    if (request >= 0) {
        g_ui.page = -1;
        SwitchPage(request, 0);
        g_ui.focus[request] = -1;
        g_ui.page_t = g_ui.open_t;
    }
    const bool capture = g_controls_valid && g_controls_view.capture_row >= 0;
    const bool question = g_controls_valid && g_controls_view.question != 0;
    if (question && !g_ui.question_up) {
        g_ui.dialog_t = g_ui_time;
        g_ui.dialog_focus = 0;
    }
    if (capture && !g_ui.capture_up) {
        g_ui.dialog_t = g_ui_time;
    }
    g_ui.capture_up = capture;
    g_ui.question_up = question;

    Input in = ReadInput(g_ui.editing >= 0);
    Ps4GpuMenuSettings next = host.settings;
    ReadGames(host);
    std::vector<Row> rows;
    BuildRows(host, next, g_ui.page, rows);
    if (g_ui.page == PS4GPU_MENU_PAGE_DLC && g_ui.dlc_from >= 0) {
        for (size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].game == g_ui.dlc_from) {
                g_ui.focus[g_ui.page] = static_cast<int>(i);
            }
        }
        g_ui.dlc_from = -1;
        g_ui.keep_visible = true;
    }
    const bool cards = g_ui.page == PS4GPU_MENU_PAGE_GAMES && g_games_known;

    if (f.narrow) {
        for (Row& row : rows) {
            row.stacked = Stacked(f, row, f.x1 - 8.f - 44.f);
        }
    }
    // Row positions (list units) and the list geometry.
    std::vector<float> ys(rows.size());
    float y = 0.f;
    for (size_t i = 0; i < rows.size(); ++i) {
        ys[i] = y;
        y += RowHeight(rows[i]);
    }
    const float content = cards ? 0.f : y + 20.f;
    ListGeometry g;
    g.narrow = f.narrow;
    g.top = kHeaderH + 4.f + (f.narrow ? kTabsH : 0.f);
    g.bottom = f.ch - f.bar - 2.f;
    g_ui.list_top = g.top;
    g_ui.list_bottom = g.bottom;
    const float k_open = EaseOut(static_cast<float>((g_ui_time - g_ui.open_t) / static_cast<double>(PS4_UI_MOTION_ENTER)));
    const float k_page = EaseOut(static_cast<float>((g_ui_time - g_ui.page_t) / 0.15));
    g.r = std::max(f.ch * 1.35f, 900.f);
    const float arc_x = f.x0 + kNavW + (1.f - k_open) * 160.f;
    g.c = ImVec2(arc_x + g.r, (g.top + g.bottom) * 0.5f);
    g.value_r = std::min(f.x1 - 14.f, arc_x + 1160.f);
    if (g.narrow) {
        g.r = f.cw * 3.f;
        g.c = ImVec2(f.cw * 0.5f, g.top - 4.f + g.r + (1.f - k_open) * 160.f);
        g.value_r = f.x1 - 8.f;
    }

    PointerInput(host, f, rows, in);

    // Questions first, then typing, then the list.
    if (question) {
        const int answer = DialogInput(in, 3, g_ui.dialog_focus, g_ui.dialog_t);
        if (answer >= 0 && host.controls_command) {
            host.controls_command(answer == 2 ? PS4GPU_CONTROLS_CANCEL : PS4GPU_CONTROLS_RESOLVE, 0, 0, answer == 0 ? 1 : 0,
                                  host.controls_user);
        }
    } else if (capture) {
        if (in.dialog_click == 0 && host.controls_command) {
            host.controls_command(PS4GPU_CONTROLS_CANCEL, 0, 0, 0, host.controls_user);
        }
    } else if (g_ui.dialog == Dialog::Restart) {
        const int answer = DialogInput(in, 2, g_ui.dialog_focus, g_ui.dialog_t);
        if (answer == 0) {
            if (void (*restart)() = RestartHandler()) {
                std::fprintf(stderr, "[ps4gpu] restart requested from the settings menu\n");
                restart();
            }
            g_ui.dialog = Dialog::None;
        } else if (answer == 1) {
            g_ui.dialog = Dialog::None;
        }
    } else if (g_ui.editing >= 0) {
        TypeInput(host, in);
    } else {
        if (in.prev || in.next) {
            SwitchPage(g_ui.page + (in.next ? 1 : -1), in.next ? 1 : -1);
        } else {
            if (cards) {
                CardInput(in, rows.size());
            }
            ListInput(host, rows, in);
        }
    }
    if (std::memcmp(&next, &host.settings, sizeof(next)) != 0) {
        Commit(host, next);
    }

    // Scrolling: keep the focus in view after a key or button moved it; ease towards the target.
    const float view = g.bottom - g.top;
    const float max_scroll = std::max(0.f, content - view);
    const int focus = g_ui.focus[g_ui.page];
    if (g_ui.keep_visible && focus >= 0 && focus < static_cast<int>(rows.size())) {
        const float top = ys[static_cast<size_t>(focus)], bottom = top + RowHeight(rows[static_cast<size_t>(focus)]) + 20.f;
        const float margin = kRowH * 0.8f;
        if (top - margin < g_ui.scroll_target) {
            g_ui.scroll_target = top - margin - (focus > 0 && rows[static_cast<size_t>(focus - 1)].kind == RowKind::Section ? kSectionH : 0.f);
        } else if (bottom + margin > g_ui.scroll_target + view) {
            g_ui.scroll_target = bottom + margin - view;
        }
        g_ui.keep_visible = false;
    }
    const float dt = ImGui::GetIO().DeltaTime;
    if (!g_ui.down && std::fabs(g_ui.velocity) > 5.f) {
        g_ui.scroll_target += g_ui.velocity * dt;
        g_ui.velocity *= std::exp(-dt / 0.17f);
    }
    g_ui.scroll_target = std::clamp(g_ui.scroll_target, 0.f, max_scroll);
    if (g_ui.dragging) {
        g_ui.scroll = std::clamp(g_ui.scroll, 0.f, max_scroll);
    } else {
        g_ui.scroll += (g_ui.scroll_target - g_ui.scroll) * (1.f - std::exp(-dt / 0.05f));
        if (std::fabs(g_ui.scroll_target - g_ui.scroll) < 0.25f) {
            g_ui.scroll = g_ui.scroll_target;
        }
    }
    if (focus >= 0 && focus < static_cast<int>(rows.size())) {
        const float target = ys[static_cast<size_t>(focus)];
        if (g_ui.band < 0.f || k_page < 1.f) {
            g_ui.band = target;
        } else {
            g_ui.band += (target - g_ui.band) * (1.f - std::exp(-dt / 0.035f));
            if (std::fabs(target - g_ui.band) < 0.25f) {
                g_ui.band = target;
            }
        }
    }

    // Help line and prompts for the current state.
    std::vector<Prompt> prompts;
    std::string help;
    unsigned help_color = PS4_UI_WHITE;
    bool binding = false;
    const Row* fr = focus >= 0 && focus < static_cast<int>(rows.size()) ? &rows[static_cast<size_t>(focus)] : nullptr;
    if (question) {
        prompts = DialogPrompts("Select", "Cancel");
    } else if (capture) {
        // The capture takes the controller; only the dialog's Cancel and Escape remain.
    } else if (g_ui.dialog != Dialog::None) {
        prompts = DialogPrompts("Select", "Cancel");
    } else if (g_ui.editing >= 0) {
        prompts = {{PConfirm, "Save"}, {PBack, "Cancel"}};
        help = (g_ui.editing == 2 ? "Type the address. Leave it empty to turn cross-save off." : g_ui.editing == 3 ? "Type the 16 letters and digits." : "Type the folder. Leave it empty for the default.");
    } else {
        if (fr) {
            binding = fr->kind == RowKind::Binding;
            const bool changeable = !fr->locked && !fr->dim;
            switch (fr->kind) {
            case RowKind::Toggle:
            case RowKind::Choice:
            case RowKind::Slider:
                if (changeable) {
                    prompts.push_back({PChange, "Change"});
                    if (!AtDefault(*fr)) {
                        prompts.push_back({PSquare, "Default"});
                    }
                }
                break;
            case RowKind::Action:
                if (!fr->dim) {
                    prompts.push_back({PConfirm, "Select"});
                }
                break;
            case RowKind::Field:
                if (changeable) {
                    prompts.push_back({PConfirm, "Edit"});
                }
                break;
            case RowKind::Binding:
                prompts.push_back({PConfirm, "Set"});
                prompts.push_back({PSquare, "Add"});
                prompts.push_back({PTriangle, "Clear"});
                break;
            default:
                break;
            }
            help = fr->note;
            if (fr->warning) {
                help_color = PS4_UI_YELLOW;
            }
        }
        if (!f.narrow) { // there its keys are beside the pages
            prompts.push_back({PPages, "Page"});
        }
        prompts.push_back({PBack, "Close"});
    }
    // Results and problems take the help line before the row's note.
    if (!g_status.text.empty() && (g_status.error || g_ui_time - g_status.at < 1.5)) {
        help = g_status.text;
        help_color = g_status.error ? PS4_UI_DANGER_ON_BLUE : PS4_UI_WHITE;
    } else if (g_ui.page == PS4GPU_MENU_PAGE_CONTROLS && g_controls_valid && g_controls_view.message[0] &&
               (help.empty() || g_controls_view.message_error)) {
        help = g_controls_view.message;
        help_color = g_controls_view.message_error ? PS4_UI_DANGER_ON_BLUE : PS4_UI_WHITE;
    } else if (g_actions.status[0] && help.empty()) {
        help = g_actions.status;
        help_color = g_actions.status_error ? PS4_UI_DANGER_ON_BLUE : PS4_UI_WHITE;
    } else if (help.empty() && !host.config_error.empty()) {
        help = "The settings file has an error and is not saved: " + host.config_error;
        help_color = PS4_UI_DANGER_ON_BLUE;
    } else if (help.empty() && !host.attached) {
        help = "No settings file is attached: changes apply to this run only.";
        help_color = PS4_UI_YELLOW;
    }

    // Draw: backdrop, disc and rows, header, bottom bar, then any dialog. Targets are collected for the next frame.
    g_ui.hits.clear();
    DrawBackdrop(f, k_open);
    if (cards) {
        DrawGames(f, host, rows, g, k_open, k_page);
    } else {
        DrawList(f, host, rows, ys, g, k_open, k_page);
    }
    DrawHeader(f, g, cards, k_open);
    DrawBottomBar(f, prompts, help, help_color, binding, k_open);
    if (question) {
        DialogSpec d{"ALREADY IN USE", g_controls_view.question_text, {"Move it here", "Keep both", "Cancel"}, 0};
        DrawDialog(f, d, g_ui.dialog_focus, g_ui.dialog_t, nullptr);
    } else if (capture) {
        const int row = std::clamp(g_controls_view.capture_row, 0, PS4GPU_CONTROLS_MAX_ROWS - 1);
        const bool keyboard = g_controls_view.capture_device == PS4GPU_CONTROLS_KEYBOARD;
        DialogSpec d;
        d.title = g_controls_view.capture_add ? "ADD AN INPUT" : "SET AN INPUT";
        d.body = std::string(keyboard ? "Press a key for " : "Press a controller button or move a stick for ") +
                 g_controls_view.rows[row].label + "." + (keyboard ? " Escape cancels." : "");
        d.buttons = {"Cancel"};
        d.primary = -1;
        d.ring = static_cast<float>(g_controls_view.capture_ms_left) / 5000.f;
        d.ring_text = std::to_string(g_controls_view.capture_ms_left / 1000 + 1);
        DrawDialog(f, d, 0, g_ui.dialog_t, nullptr);
    } else if (g_ui.dialog == Dialog::Restart) {
        DialogSpec d{"RESTART THE GAME?",
                     "The game boots again with the new settings. Progress since your last in-game save is lost.",
                     {"Restart", "Later"},
                     0};
        DrawDialog(f, d, g_ui.dialog_focus, g_ui.dialog_t, nullptr);
    }
    g_inner_modal = g_ui.dialog != Dialog::None || g_ui.editing >= 0 || question;

    if (g_ui.close) {
        g_ui.close = false;
        const bool by_pad = Pressed(ImGuiKey_GamepadFaceRight);
        std::scoped_lock lk{g_mutex};
        SetOpenLocked(false);
        if (by_pad) {
            g_pad_suppress = true; // the held Circle stays out of the game until released
        }
    }
}

// "Quit the game?" (Quit / Cancel) over the game or the menu. Enter, Cross or a click on Quit quits; Escape,
// Circle or Cancel returns to the game.
void BuildQuitPrompt(vk::Extent2D extent) {
    static int focus = 0;
    static double opened = 0.0;
    if (!g_render.quit_shown) {
        focus = 0;
        opened = g_ui_time;
        g_ui.hits.clear();
    }
    g_render.quit_shown = true;
    Frame f = MakeFrame(extent);
    {
        HostCopy host;
        {
            std::scoped_lock lk{g_mutex};
            host = g_host;
        }
        g_p5 = LookIsP5(host);
        f.style = PadStyle(host);
    }
    Input in = ReadInput(false);
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsMousePosValid()) {
        if (const Hit* h = HitAt(io.MousePos); h && h->kind == HitKind::DialogButton && f.source == Source::Mouse) {
            focus = h->i;
        }
        if (io.MouseReleased[0]) {
            if (const Hit* h = HitAt(io.MousePos)) {
                if (h->kind == HitKind::DialogButton) {
                    in.dialog_click = h->i;
                } else if (h->kind == HitKind::Prompt) {
                    ApplyPrompt(in, h->i);
                }
            }
        }
    }
    const int answer = DialogInput(in, 2, focus, opened);
    g_ui.hits.clear();
    const std::vector<Prompt> prompts = DialogPrompts("Select", "Cancel");
    DialogSpec d{"QUIT THE GAME?", "Progress since your last in-game save is lost.", {"Quit", "Cancel"}, 0};
    DrawDialog(f, d, focus, opened, f.source == Source::Touch ? nullptr : &prompts);
    if (answer == 0) {
        void (*quit)() = nullptr;
        {
            std::scoped_lock lk{g_mutex};
            quit = g_quit_handler;
            SetQuitPromptLocked(false);
        }
        std::fprintf(stderr, "[ps4gpu] quit confirmed\n");
        if (quit) {
            quit();
        }
    } else if (answer == 1) {
        const bool by_pad = Pressed(ImGuiKey_GamepadFaceRight);
        std::scoped_lock lk{g_mutex};
        SetQuitPromptLocked(false);
        if (by_pad) {
            g_pad_suppress = true;
        }
    }
}

} // namespace ui

ImGuiKey KeyFor(int key) {
    switch (key) {
    case PS4GPU_KEY_UP:
        return ImGuiKey_UpArrow;
    case PS4GPU_KEY_DOWN:
        return ImGuiKey_DownArrow;
    case PS4GPU_KEY_LEFT:
        return ImGuiKey_LeftArrow;
    case PS4GPU_KEY_RIGHT:
        return ImGuiKey_RightArrow;
    case PS4GPU_KEY_ENTER:
        return ImGuiKey_Enter;
    case PS4GPU_KEY_SPACE:
        return ImGuiKey_Space;
    case PS4GPU_KEY_ESCAPE:
        return ImGuiKey_Escape;
    case PS4GPU_KEY_TAB:
        return ImGuiKey_Tab;
    case PS4GPU_KEY_BACKSPACE:
        return ImGuiKey_Backspace;
    case PS4GPU_KEY_PAGE_PREV:
        return ImGuiKey_PageUp;
    case PS4GPU_KEY_PAGE_NEXT:
        return ImGuiKey_PageDown;
    default:
        return ImGuiKey_None;
    }
}

// Development only: PS4_MENU_SCRIPT replays menu input through the host entry points (ps4gpu_menu_mouse,
// _wheel, _key, _escape), so probes can check pointer, touch and keyboard paths without a window system
// that accepts synthetic input. Steps are separated by ';', times are milliseconds after the menu or the
// quit prompt first took input, and points are in a 1280x720 frame scaled to the drawable:
// move@T:X,Y  click@T:X,Y  rclick@T:X,Y  tap@T:X,Y (a finger)  drag@T:X0,Y0:X1,Y1:MS (a finger, a move
// every 16 ms)  wheel@T:N  leave@T  key@T:NAME (up, down, left, right, enter, space, escape, tab,
// backspace, q, e). A malformed script exits 2. Unset, nothing changes.
struct ScriptEvent {
    uint64_t at_ms;
    enum Kind { Pointer, Wheel, Key, Escape } kind;
    float x, y; // Pointer: normalized, negative = left the window
    int value;  // Pointer: buttons; Wheel: lines; Key: PS4GPU_KEY_* with bit 8 = released
};

std::vector<ScriptEvent> ParseMenuScript(const char* text) {
    std::vector<ScriptEvent> out;
    const auto fail = [&](const char* at) {
        std::fprintf(stderr, "[ps4gpu] FATAL malformed PS4_MENU_SCRIPT at '%s'\n", at);
        std::exit(2);
    };
    const auto point = [&](const char*& p, float& x, float& y) {
        char* end;
        x = std::strtof(p, &end);
        if (end == p || *end != ',') {
            fail(p);
        }
        p = end + 1;
        y = std::strtof(p, &end);
        if (end == p) {
            fail(p);
        }
        p = end;
        x /= 1280.f;
        y /= 720.f;
    };
    const char* p = text;
    while (*p) {
        const char* step = p;
        const char* at = std::strchr(p, '@');
        if (!at) {
            fail(step);
        }
        const std::string kind(p, at);
        char* end;
        const uint64_t t = std::strtoull(at + 1, &end, 10);
        if (end == at + 1) {
            fail(step);
        }
        p = end;
        float x = 0.f, y = 0.f;
        const auto args = [&] {
            if (*p != ':') {
                fail(step);
            }
            ++p;
        };
        if (kind == "move" || kind == "click" || kind == "rclick" || kind == "tap") {
            args();
            point(p, x, y);
            const int touch = kind == "tap" ? 4 : 0;
            out.push_back({t, ScriptEvent::Pointer, x, y, touch});
            if (kind != "move") {
                const int button = kind == "rclick" ? 2 : 1;
                out.push_back({t + 16, ScriptEvent::Pointer, x, y, touch | button});
                out.push_back({t + 96, ScriptEvent::Pointer, x, y, touch});
            }
            if (kind == "tap") {
                out.push_back({t + 112, ScriptEvent::Pointer, -1.f, -1.f, 0});
            }
        } else if (kind == "drag") {
            float x1 = 0.f, y1 = 0.f;
            args();
            point(p, x, y);
            args();
            point(p, x1, y1);
            args();
            const uint64_t ms = std::strtoull(p, &end, 10);
            if (end == p || ms == 0) {
                fail(step);
            }
            p = end;
            out.push_back({t, ScriptEvent::Pointer, x, y, 5});
            for (uint64_t d = 16; d < ms; d += 16) {
                const float f = static_cast<float>(d) / static_cast<float>(ms);
                out.push_back({t + d, ScriptEvent::Pointer, x + (x1 - x) * f, y + (y1 - y) * f, 5});
            }
            out.push_back({t + ms, ScriptEvent::Pointer, x1, y1, 5});
            out.push_back({t + ms, ScriptEvent::Pointer, x1, y1, 4});
            out.push_back({t + ms + 16, ScriptEvent::Pointer, -1.f, -1.f, 0});
        } else if (kind == "wheel") {
            args();
            const long lines = std::strtol(p, &end, 10);
            if (end == p) {
                fail(step);
            }
            p = end;
            out.push_back({t, ScriptEvent::Wheel, 0.f, 0.f, static_cast<int>(lines)});
        } else if (kind == "leave") {
            out.push_back({t, ScriptEvent::Pointer, -1.f, -1.f, 0});
        } else if (kind == "key") {
            args();
            const char* name = p;
            while (*p && *p != ';') {
                ++p;
            }
            const std::string key(name, p);
            static const std::array<std::pair<const char*, int>, 11> keys{{
                {"up", PS4GPU_KEY_UP},
                {"down", PS4GPU_KEY_DOWN},
                {"left", PS4GPU_KEY_LEFT},
                {"right", PS4GPU_KEY_RIGHT},
                {"enter", PS4GPU_KEY_ENTER},
                {"space", PS4GPU_KEY_SPACE},
                {"escape", 0},
                {"tab", PS4GPU_KEY_TAB},
                {"backspace", PS4GPU_KEY_BACKSPACE},
                {"q", PS4GPU_KEY_PAGE_PREV},
                {"e", PS4GPU_KEY_PAGE_NEXT},
            }};
            const auto it = std::find_if(keys.begin(), keys.end(),
                                         [&](const auto& k) { return key == k.first; });
            if (it == keys.end()) {
                fail(step);
            }
            if (it->second == 0) {
                out.push_back({t, ScriptEvent::Escape, 0.f, 0.f, 0});
            } else {
                out.push_back({t, ScriptEvent::Key, 0.f, 0.f, it->second});
                out.push_back({t + 80, ScriptEvent::Key, 0.f, 0.f, it->second | 0x100});
            }
        } else {
            fail(step);
        }
        if (*p == ';') {
            ++p;
        } else if (*p) {
            fail(p);
        }
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const ScriptEvent& a, const ScriptEvent& b) { return a.at_ms < b.at_ms; });
    return out;
}

// Called by the present thread every frame; the clock starts when the menu or the prompt first takes input.
void RunMenuScript() {
    static const char* text = std::getenv("PS4_MENU_SCRIPT");
    if (!text || !*text) {
        return;
    }
    static const std::vector<ScriptEvent> events = [] {
        auto parsed = ParseMenuScript(text);
        std::fprintf(stderr, "[ps4gpu] PS4_MENU_SCRIPT: %zu event(s)\n", parsed.size());
        return parsed;
    }();
    static size_t next = 0;
    static uint64_t start_us = 0;
    if (start_us == 0) {
        if (!InputActive()) {
            return;
        }
        start_us = NowUs();
    }
    const uint64_t now_ms = (NowUs() - start_us) / 1000;
    while (next < events.size() && events[next].at_ms <= now_ms) {
        const ScriptEvent& e = events[next++];
        switch (e.kind) {
        case ScriptEvent::Pointer:
            ps4gpu_menu_mouse(e.x, e.y, e.value);
            break;
        case ScriptEvent::Wheel:
            ps4gpu_menu_wheel(static_cast<float>(e.value));
            break;
        case ScriptEvent::Key:
            ps4gpu_menu_key(e.value & 0xff, (e.value & 0x100) == 0);
            break;
        case ScriptEvent::Escape:
            ps4gpu_menu_escape();
            break;
        }
        if (e.kind != ScriptEvent::Pointer || e.value != 5) {
            std::fprintf(stderr, "[ps4gpu] menu script t=%llu ms: kind=%d (%.3f, %.3f) value=%d\n",
                         static_cast<unsigned long long>(e.at_ms), static_cast<int>(e.kind),
                         static_cast<double>(e.x), static_cast<double>(e.y), e.value);
        }
    }
}

} // namespace

namespace Ps4Gpu::Menu {

bool BeginFrame(const Vulkan::Instance& instance, vk::Format format, u32 frames_in_flight,
                vk::Extent2D extent) {
    if (FakeDeviceClass() == FakeDevice::Portrait) {
        extent.width = std::min(extent.width, extent.height * g_fake_width / g_fake_height);
    }
    g_render.draw_data = nullptr;
    RunMenuScript();
    // With the menu and the prompt closed, ImGui still runs while there is something to draw over the
    // game image (the pause button, a hold's progress); it gets no input then.
    const bool overlay = !InputActive() && GestureOverlayWanted();
    if (!InputActive()) {
        g_render.quit_shown = false;
        if (!overlay) {
            return false;
        }
    }
    if (!g_render.initialized) {
        InitImGui(instance, format, frames_in_flight);
    } else if (format != g_render.format) {
        g_render.format = format;
        ImGui::Vulkan::OnSurfaceFormatChange(format);
    }
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(extent.width), static_cast<float>(extent.height));
    io.DisplayFramebufferScale = ImVec2(1.f, 1.f);
    const auto now = std::chrono::steady_clock::now();
    io.DeltaTime = std::max(std::chrono::duration<float>(now - g_render.last).count(), 1e-4f);
    g_render.last = now;
    g_ui_time += io.DeltaTime;
    DrainInput(io);
    ImGui::GetStyle().FontScaleMain = 1.f;
    ImGui::NewFrame();
    if (g_open.load()) {
        ui::BuildUi(extent);
    }
    if (g_quit_prompt.load()) {
        ui::BuildQuitPrompt(extent);
    }
    if (overlay) {
        DrawGestureOverlay(extent);
    }
    ImGui::Render();
    if (!InputActive() && !overlay) {
        // Closed by Circle, the Close prompt or the quit prompt: nothing more to draw this frame.
        return false;
    }
    g_render.draw_data = ImGui::GetDrawData();
    return g_render.draw_data != nullptr;
}

void RecordUploads(vk::CommandBuffer cmdbuf) {
    ImGui::Vulkan::UpdateTextures(*g_render.draw_data, cmdbuf);
}

void RecordDraw(vk::CommandBuffer cmdbuf) {
    ImGui::Vulkan::RenderDrawData(*g_render.draw_data, cmdbuf);
}

void Shutdown() {
    if (!g_render.initialized) {
        return;
    }
    ImGui::Vulkan::Shutdown();
    ImGui::DestroyContext();
    g_render = RenderState{};
}

} // namespace Ps4Gpu::Menu

extern "C" void ps4gpu_menu_configure(const Ps4GpuMenuHost* host) {
    std::scoped_lock lk{g_mutex};
    if (!host) {
        g_host = HostCopy{};
        return;
    }
    g_host.attached = true;
    g_host.settings = host->settings;
    g_host.ps4_pro_at_launch = host->ps4_pro_at_launch;
    g_host.full_shadows_at_launch = host->full_shadows_at_launch;
    g_host.metal_hud_live = host->metal_hud_live;
    g_host.window_max_height = host->window_max_height;
    g_host.env_mask = host->env_mask;
    for (int i = 0; i < PS4GPU_MENU_ENV_COUNT; ++i) {
        g_host.env_names[i] = host->env_names[i] ? host->env_names[i] : "";
    }
    g_host.render_size_known = host->render_size_known;
    g_host.game_render_width = host->game_render_width;
    g_host.game_render_height = host->game_render_height;
    g_host.render_width = host->render_width;
    g_host.render_height = host->render_height;
    g_host.title = host->title ? host->title : "";
    g_host.config_path = host->config_path ? host->config_path : "";
    g_host.config_error = host->config_error ? host->config_error : "";
    g_host.on_change = host->on_change;
    g_host.user = host->user;
    g_host.controls_view = host->controls_view;
    g_host.controls_command = host->controls_command;
    g_host.controls_user = host->controls_user;
    g_host.dlc_view = host->dlc_view;
    g_host.dlc_set_folder = host->dlc_set_folder;
    g_host.dlc_user = host->dlc_user;
    g_host.save_view = host->save_view;
    g_host.save_set_folder = host->save_set_folder;
    g_host.save_user = host->save_user;
    g_host.actions_view = host->actions_view;
    g_host.action = host->action;
    g_host.actions_user = host->actions_user;
    g_host.no_typed_folders = host->no_typed_folders;
    g_host.ask_text = host->ask_text;
    g_host.input_changed = host->input_changed;
}

extern "C" void ps4gpu_menu_set_games(void (*view)(Ps4GpuGamesView*)) {
    std::scoped_lock lk{g_mutex};
    g_games_view = view;
}

extern "C" void ps4gpu_menu_set_cross_save(void (*view)(Ps4GpuCrossSaveView*), void (*run)(int, const char*)) {
    std::scoped_lock lk{g_mutex};
    g_cross_view = view;
    g_cross_run = run;
}

extern "C" void ps4gpu_menu_set_progress(void (*view)(Ps4GpuProgressView*), void (*run)(int)) {
    std::scoped_lock lk{g_mutex};
    g_progress_view = view;
    g_progress_run = run;
}

extern "C" void ps4gpu_menu_set_open(int open) {
    std::scoped_lock lk{g_mutex};
    if (open && !g_open.load()) {
        // A gesture (pause button long press, two fingers held): touch on a touch screen, else the mouse.
        g_source = static_cast<int>(g_pixels_per_point.load() > 0.f ? Source::Touch : Source::Mouse);
    }
    SetOpenLocked(open != 0);
}

extern "C" int ps4gpu_menu_open_page(int page) {
    std::scoped_lock lk{g_mutex};
    if (page < 0 || page >= PS4GPU_MENU_PAGE_COUNT || !g_host.attached || g_quit_prompt.load() || g_inner_modal.load()) return 0;
    g_requested_page = page;
    SetOpenLocked(true);
    return 1;
}

extern "C" void ps4gpu_menu_toggle(void) {
    std::scoped_lock lk{g_mutex};
    if (g_quit_prompt.load()) {
        return; // F1 waits until the quit prompt is answered
    }
    g_source = static_cast<int>(Source::Keyboard);
    SetOpenLocked(!g_open.load());
}

extern "C" void ps4gpu_menu_set_pixels_per_point(float pixels_per_point) {
    g_pixels_per_point.store(pixels_per_point > 0.f ? pixels_per_point : 0.f);
}

extern "C" void ps4gpu_menu_set_side_insets(float left, float right) {
    g_inset_left.store(std::max(0.f, left));
    g_inset_right.store(std::max(0.f, right));
}

extern "C" void ps4gpu_set_pause_button_shift(float layout_units) {
    g_pause_shift.store(std::isfinite(layout_units) ? layout_units : 0.f);
}

extern "C" void ps4gpu_set_pause_button(int visible, int pressed, float hold) {
    g_pause_pressed = pressed != 0;
    g_pause_hold = hold;
    g_pause_visible = visible != 0;
    g_pause_stamp_us = NowUs();
}

extern "C" void ps4gpu_menu_set_hold_progress(float progress) {
    g_hold_progress = progress;
    g_hold_stamp_us = progress >= 0.f ? NowUs() : 0;
}

extern "C" void ps4gpu_menu_escape(void) {
    std::scoped_lock lk{g_mutex};
    if (g_open.load()) {
        if (g_inner_modal.load()) {
            // A question of the menu or a folder being typed answers Escape first (cancel).
            QueueLocked({InputEvent::Key, ImGuiKey_Escape, true, 0.f, 0.f});
            QueueLocked({InputEvent::Key, ImGuiKey_Escape, false, 0.f, 0.f});
        } else {
            SetOpenLocked(false);
        }
    } else if (g_quit_prompt.load()) {
        SetQuitPromptLocked(false);
    } else {
        g_source = static_cast<int>(Source::Keyboard);
        SetQuitPromptLocked(true);
    }
}

extern "C" int ps4gpu_menu_quit_now(void) {
    void (*quit)() = nullptr;
    {
        std::scoped_lock lk{g_mutex};
        quit = g_quit_handler;
    }
    if (!quit) return 0;
    quit();
    return 1;
}

extern "C" void ps4gpu_menu_set_quit_handler(void (*quit)(void)) {
    std::scoped_lock lk{g_mutex};
    g_quit_handler = quit;
}

extern "C" void ps4gpu_menu_set_restart_handler(void (*restart)(void)) {
    std::scoped_lock lk{g_mutex};
    g_restart_handler = restart;
}

extern "C" void ps4gpu_menu_note_fullscreen(int on) {
    std::scoped_lock lk{g_mutex};
    g_host.settings.fullscreen = on ? 1 : 0;
}

extern "C" int ps4gpu_menu_settings(Ps4GpuMenuSettings* out) {
    std::scoped_lock lk{g_mutex};
    if (!g_host.attached || !out) return -1;
    *out = g_host.settings;
    return 0;
}

extern "C" void ps4gpu_menu_update_settings(const Ps4GpuMenuSettings* settings) {
    std::scoped_lock lk{g_mutex};
    if (g_host.attached && settings) g_host.settings = *settings;
}

extern "C" int ps4gpu_menu_is_open(void) {
    return InputActive() ? 1 : 0;
}

extern "C" void ps4gpu_menu_key(int key, int down) {
    const ImGuiKey imgui_key = KeyFor(key);
    if (imgui_key == ImGuiKey_None) {
        return;
    }
    std::scoped_lock lk{g_mutex};
    QueueLocked({InputEvent::Key, imgui_key, down != 0, 0.f, 0.f});
}

extern "C" void ps4gpu_menu_text(unsigned int codepoint) {
    std::scoped_lock lk{g_mutex};
    QueueLocked({InputEvent::Char, static_cast<int>(codepoint), false, 0.f, 0.f});
}

extern "C" void ps4gpu_menu_mouse(float x, float y, int buttons) {
    static int last_buttons = 0;
    std::scoped_lock lk{g_mutex};
    // Button bit 2: the pointer is a finger (the iOS host), so a vertical drag scrolls the list.
    QueueLocked({InputEvent::MousePos, (buttons & 4) != 0 ? 1 : 0, false, x, y});
    for (int b = 0; b < 2; ++b) {
        const bool down = (buttons >> b) & 1;
        if (down != (((last_buttons >> b) & 1) != 0)) {
            QueueLocked({InputEvent::MouseButton, b, down, 0.f, 0.f});
        }
    }
    last_buttons = buttons;
}

extern "C" void ps4gpu_menu_wheel(float dy) {
    std::scoped_lock lk{g_mutex};
    QueueLocked({InputEvent::Wheel, 0, false, 0.f, dy});
}

extern "C" int ps4gpu_menu_pad(uint32_t buttons, uint8_t lx, uint8_t ly) {
    std::scoped_lock lk{g_mutex};
    const uint32_t last = g_pad_last;
    g_pad_last = buttons;
    if (buttons & ~last) {
        g_source = static_cast<int>(Source::Pad); // the prompts show this controller's buttons
    }
    // L3+R3 held for PS4GPU_MENU_HOLD_CHORD_MS opens or closes the menu (an instant chord was pressed
    // by accident during songs). Until then the game sees L3 and R3 as usual.
    static Ps4GpuHold chord{};
    const uint64_t now = NowUs();
    const bool chord_held = !g_quit_prompt.load() && (buttons & Chord) == Chord;
    if (ps4gpu_hold_update(&chord, chord_held, now, PS4GPU_MENU_HOLD_CHORD_MS)) {
        g_chord_progress = -1.f;
        SetOpenLocked(!g_open.load());
        if (!g_open.load()) {
            g_pad_suppress = true;
        }
        return 1;
    }
    if (!g_open.load()) {
        const float progress = ps4gpu_hold_progress(&chord, now, PS4GPU_MENU_HOLD_CHORD_MS);
        g_chord_progress = progress;
        g_chord_stamp_us = progress >= 0.f ? now : 0;
    }
    if (InputActive()) {
        static constexpr std::array<std::pair<uint32_t, ImGuiKey>, 10> map{{
            {PadUp, ImGuiKey_GamepadDpadUp},
            {PadDown, ImGuiKey_GamepadDpadDown},
            {PadLeft, ImGuiKey_GamepadDpadLeft},
            {PadRight, ImGuiKey_GamepadDpadRight},
            {PadCross, ImGuiKey_GamepadFaceDown},
            {PadCircle, ImGuiKey_GamepadFaceRight},
            {PadSquare, ImGuiKey_GamepadFaceLeft},
            {PadTriangle, ImGuiKey_GamepadFaceUp},
            {PadL1, ImGuiKey_GamepadL1},
            {PadR1, ImGuiKey_GamepadR1},
        }};
        for (const auto& [bit, key] : map) {
            if ((buttons ^ last) & bit) {
                QueueLocked({InputEvent::PadKey, key, (buttons & bit) != 0, 0.f, 0.f});
            }
        }
        static uint8_t last_lx = 128, last_ly = 128;
        if (lx != last_lx || ly != last_ly) {
            const float x = (lx - 127.5f) / 127.5f, y = (ly - 127.5f) / 127.5f;
            const auto axis = [](ImGuiKey neg, ImGuiKey pos, float v) {
                constexpr float dead = 0.35f;
                const float n = v < -dead ? -v : 0.f, p = v > dead ? v : 0.f;
                QueueLocked({InputEvent::PadAnalog, neg, n > 0.f, n, 0.f});
                QueueLocked({InputEvent::PadAnalog, pos, p > 0.f, p, 0.f});
            };
            axis(ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight, x);
            axis(ImGuiKey_GamepadLStickUp, ImGuiKey_GamepadLStickDown, y);
            last_lx = lx;
            last_ly = ly;
        }
        return 1;
    }
    if (g_pad_suppress) {
        if (buttons == 0) {
            g_pad_suppress = false;
        } else {
            return 1;
        }
    }
    return 0;
}
