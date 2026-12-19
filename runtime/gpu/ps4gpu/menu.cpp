// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: in-game settings menu (see menu.h and ps4gpu.h). Phase 2 adds the Controls page:
// controller choice and press-to-bind remapping, with the data and the capture in the host.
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
#include <mutex>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <imgui.h>
#include <imgui_internal.h> // SetKeyOwner: left/right step the render-resolution slider

#include "imgui/renderer/imgui_impl_vulkan.h"
#include "ps4gpu.h"
#include "menu_gesture.h"
#include "menu_theme.h"
#include "video_core/renderer_vulkan/vk_instance.h"

// NotoSans-Regular.ttf (SIL OFL 1.1) from the exported shadPS4 sources, compressed at build time
// by ImGui's misc/fonts/binary_to_compressed_c (-u8 -nostatic).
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
};

std::mutex g_mutex; // guards everything below except g_open
std::atomic<bool> g_open{false};
std::atomic<bool> g_quit_prompt{false}; // "Quit the game?" is up (set under g_mutex)
std::atomic<bool> g_dlc_stale{true};   // the DLC snapshot is taken again before the page is drawn
std::atomic<bool> g_save_stale{true};  // the save folder snapshot is taken again before the System page is drawn
void (*g_quit_handler)() = nullptr;     // host: the player confirmed Quit (set under g_mutex)
void (*g_restart_handler)() = nullptr;  // host: restart the game to apply launch-only settings (g_mutex)
std::vector<InputEvent> g_events;
HostCopy g_host;
uint32_t g_pad_last = 0;
bool g_pad_suppress = false; // closed by the chord: game input stays neutral until release
bool g_clear_input = false;  // the menu (re)opened: drop stale ImGui key state

// Present thread only.
struct RenderState {
    bool initialized = false;
    vk::Format format = vk::Format::eUndefined;
    std::array<vk::Format, 1> formats{};
    std::chrono::steady_clock::time_point last;
    ImDrawData* draw_data = nullptr;
    std::string status;     // last save result shown in the footer
    bool status_error = false;
    bool focus_next = false;       // focus the menu window (it was opened)
    bool focus_first_item = false; // put the navigation cursor on the page's first setting
    bool restart_confirm = false;  // "Restart now" was pressed: ask before restarting
    bool restart_focus = false;    // put the navigation cursor on the confirming Restart button
    int page = 0;                  // selected page (Display, System, Controls)
    bool quit_shown = false;       // the quit prompt was drawn last frame (focus it when it opens)
    bool dlc_text_active = false;  // a folder field (DLC or save) is being edited (page keys type instead)
    bool popup_open_last = false;  // a popup was open last frame (the Circle that closed it must not close the menu)
    bool touch_source = false;     // the latest pointer event came from a finger (iOS host, button bit 2)
    ImGuiStyle base_style;         // the style after InitImGui; iOS sizes are scaled from it each frame
    // A press that may become a touch scroll (iOS): see UpdateTouchScroll.
    struct TouchScroll {
        bool pending = false;  // the press is a candidate scroll (it started from a finger)
        bool engaged = false;  // the press has moved vertically: it is a scroll, not a click
        ImVec2 start{};
        ImVec2 last{};
        float velocity = 0.f;  // finger speed in pixels per second, decays after release
    } touch;
} g_render;

// Drawable pixels per point, set by the iOS host (0 on macOS, where the layout follows the drawable height).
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
// Development only: PS4_MENU_FAKE_DEVICE=phone|tablet makes macOS take the iOS touch layout (1 point per
// pixel) with the device class forced. Unset, nothing changes.
enum class FakeDevice { None, Phone, Tablet };
FakeDevice FakeDeviceClass() {
    static const FakeDevice device = [] {
        const char* v = std::getenv("PS4_MENU_FAKE_DEVICE");
        if (v && std::strcmp(v, "phone") == 0) {
            return FakeDevice::Phone;
        }
        if (v && std::strcmp(v, "tablet") == 0) {
            return FakeDevice::Tablet;
        }
        return FakeDevice::None;
    }();
    return device;
}
float PixelsPerPoint() {
    return FakeDeviceClass() != FakeDevice::None ? 1.f : g_pixels_per_point.load();
}
// Font size in pixels at FontScaleMain 1 (the atlas is rasterized at this size).
constexpr float kBaseFontPx = 26.f;

struct MenuLayout {
    float scale; // font and layout scale (ImGui FontScaleMain): pixels per layout unit
    float top;   // window top, pixels
    ImVec2 size; // window size, pixels
};

// Laid out for a 1280x720 surface (the window's default drawable) and scaled with its height. The
// top margin keeps the performance overlay (top-left corner) visible.
// iOS: the drawable is in device pixels, so the layout is worked out in points. The text size is set
// for the device class: a phone (short side under 500 points) gets 17.5 point text and nearly the whole
// screen (96% of the width, less the notch side, and 92% of the height); a tablet gets 21 point text,
// at most 70% of the width and 80% of the height. The window stays scrollable.
MenuLayout ComputeLayout(vk::Extent2D extent) {
    const float w = static_cast<float>(extent.width);
    const float h = static_cast<float>(extent.height);
    const float ppp = PixelsPerPoint();
    if (ppp <= 0.f) {
        const float scale = std::clamp(h / 720.f, 0.75f, 3.f);
        const float top = 64.f * scale;
        return {scale, top,
                ImVec2{std::min(1152.f * scale, w * 0.94f),
                       std::max(200.f, std::min(632.f * scale, h - top - 16.f * scale))}};
    }
    const FakeDevice fake = FakeDeviceClass();
    const bool phone = fake != FakeDevice::None ? fake == FakeDevice::Phone : std::min(w, h) / ppp < 500.f;
    const float scale = (phone ? 17.5f : 21.f) * ppp / kBaseFontPx;
    if (phone) {
        const float inset = fake != FakeDevice::None
                                ? 44.f * ppp
                                : std::max(g_inset_left.load(), g_inset_right.load()) * ppp;
        const float height = 0.92f * h;
        const float width = std::min(0.96f * w, w - 2.f * (inset + 8.f * ppp));
        return {scale, (h - height) * 0.5f, ImVec2{width, height}};
    }
    const float top = 40.f * ppp;
    return {scale, top,
            ImVec2{0.70f * w, std::max(200.f * ppp, std::min(0.80f * h, h - top - 16.f * ppp))}};
}

// iOS touch rows: a tab is 42 points tall (its own frame padding; widgets keep the normal padding).
ImVec2 TabFramePadding() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float ppp = PixelsPerPoint();
    if (ppp <= 0.f) {
        return style.FramePadding;
    }
    const float font_px = kBaseFontPx * style.FontScaleMain;
    return ImVec2(style.FramePadding.x, std::max(style.FramePadding.y, (42.f * ppp - font_px) * 0.5f));
}

// iOS: a finger that moves mostly vertically (more than 8 points) scrolls the settings window instead
// of pressing what it started on. A press that stays still is a click, as before; a mostly horizontal
// drag still moves sliders. After a scroll is released it keeps moving and slows over about half a second.
void UpdateTouchScroll(const ImGuiIO& io, float ppp) {
    auto& t = g_render.touch;
    auto scroll_by = [](float delta) {
        ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + delta, 0.f, ImGui::GetScrollMaxY()));
    };
    if (io.MouseClicked[0]) {
        t = {};
        t.pending = g_render.touch_source;
        t.start = t.last = io.MousePos;
    }
    if (io.MouseDown[0] && t.pending) {
        const float dx = io.MousePos.x - t.start.x;
        const float dy = io.MousePos.y - t.start.y;
        if (!t.engaged && std::fabs(dy) > 8.f * ppp && std::fabs(dy) >= std::fabs(dx)) {
            t.engaged = true;
            t.last = io.MousePos;
        }
        if (t.engaged) {
            ImGui::ClearActiveID(); // the press is no longer a click or a slider drag
            const float move = io.MousePos.y - t.last.y;
            t.last = io.MousePos;
            if (io.DeltaTime > 0.f) {
                t.velocity = 0.5f * t.velocity + 0.5f * (move / io.DeltaTime);
            }
            scroll_by(-move);
        }
    }
    if (io.MouseReleased[0]) {
        t.pending = false;
        t.engaged = false;
    }
    if (!t.pending && std::fabs(t.velocity) > 4.f && io.DeltaTime > 0.f) {
        scroll_by(-t.velocity * io.DeltaTime);
        t.velocity *= std::exp(-io.DeltaTime / 0.17f); // about 5% left after half a second
    } else if (!t.pending) {
        t.velocity = 0.f;
    }
}

// Called right after a page's first widget.
void FocusFirstItem() {
    if (g_render.focus_first_item) {
        ImGui::SetKeyboardFocusHere(-1);
        ImGui::SetNavCursorVisible(true);
        g_render.focus_first_item = false;
    }
}

void CheckVk(vk::Result result) {
    std::fprintf(stderr, "[ps4gpu] FATAL menu Vulkan error %s\n", vk::to_string(result).c_str());
    std::abort();
}

void SetOpenLocked(bool open) {
    if (g_open.load() == open) {
        return;
    }
    g_open = open;
    g_events.clear();
    if (open) {
        g_clear_input = true;
        g_dlc_stale = true;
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
    g_quit_prompt = open;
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
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.BackendPlatformName = "ps4gpu_menu";

    ImFontConfig font_cfg;
    font_cfg.FontDataOwnedByAtlas = true;
    ImFont* font = io.Fonts->AddFontFromMemoryCompressedTTF(
        ps4gpu_menu_font_compressed_data, static_cast<int>(ps4gpu_menu_font_compressed_size),
        26.0f, &font_cfg);
    if (!font) {
        std::fprintf(stderr, "[ps4gpu] FATAL menu font could not be loaded\n");
        std::abort();
    }
    io.FontDefault = font;

    ImGuiStyle& style = ImGui::GetStyle();
    ps4gpu_theme::ApplyStyle(style);
    style.FontSizeBase = 26.0f;
    style.ScaleAllSizes(1.4f);
    g_render.base_style = style;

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
        g_render.focus_next = true;
        g_render.focus_first_item = true;
    }
    for (const auto& e : events) {
        switch (e.type) {
        case InputEvent::Key:
        case InputEvent::PadKey:
            io.AddKeyEvent(static_cast<ImGuiKey>(e.key), e.down);
            break;
        case InputEvent::Char:
            io.AddInputCharacter(static_cast<unsigned int>(e.key));
            break;
        case InputEvent::PadAnalog:
            io.AddKeyAnalogEvent(static_cast<ImGuiKey>(e.key), e.down, e.x);
            break;
        case InputEvent::MousePos:
            g_render.touch_source = e.key != 0;
            if (e.x < 0.f || e.y < 0.f) {
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            } else {
                io.AddMousePosEvent(e.x * io.DisplaySize.x, e.y * io.DisplaySize.y);
            }
            break;
        case InputEvent::MouseButton:
            io.AddMouseButtonEvent(e.key, e.down);
            break;
        case InputEvent::Wheel:
            io.AddMouseWheelEvent(0.f, e.y);
            break;
        }
    }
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
        g_render.status = "Applied for this run (no settings file attached)";
        g_render.status_error = true;
    } else if (host.on_change(&next, error, sizeof(error), host.user) != 0) {
        g_render.status = host.config_error.empty()
                              ? std::string("Not saved: ") + error
                              : std::string("Applied for this run; not saved (the settings file has "
                                            "an error, see above)");
        g_render.status_error = true;
    } else {
        g_render.status = "Saved to " + host.config_path;
        g_render.status_error = false;
    }
    std::fprintf(stderr,
                 "[ps4gpu] menu settings: showFpsCounter=%d metalHud=%d frameRateCap=%d isPS4Pro=%d "
                 "renderHeight=%d mouse=%d (%s)\n",
                 next.show_fps_counter, next.metal_hud, next.frame_rate_cap, next.is_ps4_pro,
                 next.render_height, next.game_mouse,
                 g_render.status.c_str());
    std::fprintf(stderr,
                 "[ps4gpu] menu graphics: scalingFilter=%d sharpness=%d anisotropicFiltering=%d "
                 "antiAliasing=%d pauseButton=%d\n",
                 next.scaling_filter, next.sharpness, next.anisotropy, next.anti_aliasing,
                 next.pause_button);
}

void EnvNote(const HostCopy& host, unsigned bit) {
    for (int i = 0; i < PS4GPU_MENU_ENV_COUNT; ++i) {
        if (bit == (1u << i) && (host.env_mask & bit)) {
            ImGui::SameLine();
            ImGui::TextDisabled("(%s was set at launch; it overrides the file)",
                                host.env_names[i].empty() ? "an environment variable"
                                                          : host.env_names[i].c_str());
        }
    }
}

// Launch-only settings (render resolution, PS4 Pro mode) that differ from this run: offers to restart the
// game (the host re-executes it with the same arguments; nothing is applied to the running game).
void DrawRestartForLaunchSettings(const HostCopy& host, const Ps4GpuMenuSettings& next) {
    const int next_height = next.render_height ? next.render_height : (next.is_ps4_pro ? 2160 : 1080);
    const bool size_pending = host.render_size_known && next_height != host.render_height;
    const bool pro_pending = (next.is_ps4_pro != 0) != (host.ps4_pro_at_launch != 0);
    if (!size_pending && !pro_pending) {
        g_render.restart_confirm = false;
        return;
    }
    void (*restart)() = nullptr;
    {
        std::scoped_lock lk{g_mutex};
        restart = g_restart_handler;
    }
    ImGui::TextColored(ps4gpu_theme::Color(PS4_UI_YELLOW), "    Saved; takes effect when the game restarts (%s%s%s).",
                       size_pending ? "render resolution" : "", size_pending && pro_pending ? ", " : "",
                       pro_pending ? "PS4 Pro mode" : "");
    if (!restart) {
#if TARGET_OS_IPHONE
        // An iOS app cannot start itself again: the host offers no restart (ps4_settings_menu.m).
        ImGui::TextUnformatted("    Close and reopen the app to apply.");
#endif
        return;
    }
    if (!g_render.restart_confirm) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 1.2f);
        if (ImGui::Button("Restart now to apply")) {
            g_render.restart_confirm = true;
            g_render.restart_focus = true;
        }
        return;
    }
    ImGui::TextUnformatted("    Restart the game now? It boots again from the start; progress since your last");
    ImGui::TextUnformatted("    in-game save is lost.");
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 1.2f);
    if (g_render.restart_focus) {
        ImGui::SetKeyboardFocusHere(0);
        ImGui::SetNavCursorVisible(true);
        g_render.restart_focus = false;
    }
    if (ImGui::Button("Restart")) {
        std::fprintf(stderr, "[ps4gpu] restart requested from the settings menu\n");
        restart();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel##restart")) {
        g_render.restart_confirm = false;
    }
}

// Render resolution ([display] renderHeight): 0 = the game's choice, else 540..2160 in steps of 180.
constexpr int RenderHeightMin = 540, RenderHeightMax = 2160, RenderHeightStep = 180;
constexpr int RenderSteps = (RenderHeightMax - RenderHeightMin) / RenderHeightStep + 1; // 10 sizes

void DrawRenderResolution(const HostCopy& host, Ps4GpuMenuSettings& next) {
    ImGui::Spacing();
    ImGui::TextUnformatted("Render resolution (applies when the game restarts)");
    EnvNote(host, PS4GPU_MENU_ENV_RENDER_HEIGHT);
    int step = 0;
    if (next.render_height >= RenderHeightMin && next.render_height <= RenderHeightMax) {
        step = (next.render_height - RenderHeightMin) / RenderHeightStep + 1;
    }
    char label[96];
    if (step == 0) {
        std::snprintf(label, sizeof(label), "Game default: %s",
                      next.is_ps4_pro ? "3840x2160 (PS4 Pro mode)" : "1920x1080 (base PS4)");
    } else {
        const int h = RenderHeightMin + (step - 1) * RenderHeightStep;
        std::snprintf(label, sizeof(label), "%dx%d", h * 16 / 9, h);
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 20.f);
    bool changed = ImGui::SliderInt("##render_resolution", &step, 0, RenderSteps, label,
                                    ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    // Left/right (d-pad or arrows) step the slider while it has the navigation cursor, without
    // first activating it with Cross. Owning the keys keeps navigation from moving the cursor
    // sideways (it only moves on keys without an owner).
    if (ImGui::IsItemFocused() && !ImGui::IsItemActive()) {
        const ImGuiID id = ImGui::GetItemID();
        for (const ImGuiKey key : {ImGuiKey_GamepadDpadLeft, ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadRight,
                                   ImGuiKey_RightArrow}) {
            ImGui::SetKeyOwner(key, id);
        }
        if ((ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) &&
            step > 0) {
            --step;
            changed = true;
        }
        if ((ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight) || ImGui::IsKeyPressed(ImGuiKey_RightArrow)) &&
            step < RenderSteps) {
            ++step;
            changed = true;
        }
    }
    if (changed) {
        next.render_height = step == 0 ? 0 : RenderHeightMin + (step - 1) * RenderHeightStep;
    }
    if (!host.render_size_known) {
        ImGui::TextDisabled("    This run: not reported. This build has no render-size hook, so the setting");
        ImGui::TextDisabled("    has no effect (rebuild with tools/full_boot_build.py).");
    } else if (host.render_width == host.game_render_width &&
               host.render_height == host.game_render_height) {
        ImGui::Text("    This run: %dx%d (the game's choice).", host.render_width, host.render_height);
    } else {
        ImGui::Text("    This run: %dx%d (the game chose %dx%d).", host.render_width, host.render_height,
                    host.game_render_width, host.game_render_height);
    }
    ImGui::TextDisabled("    The game renders at this size; the window shows it scaled (linear filter).");
    ImGui::TextDisabled("    Independent of PS4 Pro mode. GPU work grows with the pixel count:");
    ImGui::TextDisabled("    2160 is 4x the pixels of 1080, 1440 is 1.8x. The game sizes its render targets");
    ImGui::TextDisabled("    once at boot, so a change needs a restart.");
    DrawRestartForLaunchSettings(host, next);
}

// Window (live, [display] fullscreen and windowHeight): native full screen, and the content height of the
// window at 16:9 (Default = the launch size). The host applies both at once (on_change); sizes that do not
// fit the screen are shown disabled and the host clamps any saved value.
constexpr int WindowHeights[] = {0, 540, 720, 900, 1080, 1440};

void DrawWindowMode(const HostCopy& host, Ps4GpuMenuSettings& next) {
    ImGui::Spacing();
    bool full = next.fullscreen != 0;
    if (ImGui::Checkbox("Fullscreen", &full)) {
        next.fullscreen = full;
    }
    EnvNote(host, PS4GPU_MENU_ENV_FULLSCREEN);
    ImGui::TextUnformatted("Window size (16:9)");
    EnvNote(host, PS4GPU_MENU_ENV_WINDOW_HEIGHT);
    for (size_t i = 0; i < sizeof(WindowHeights) / sizeof(WindowHeights[0]); ++i) {
        const int h = WindowHeights[i];
        const bool too_big = h > 0 && host.window_max_height > 0 && h > host.window_max_height;
        char label[16];
        if (h == 0) {
            std::snprintf(label, sizeof(label), "Default");
        } else {
            std::snprintf(label, sizeof(label), "%dp", h);
        }
        if (i) {
            ImGui::SameLine();
        }
        ImGui::BeginDisabled(too_big);
        if (ImGui::RadioButton(label, next.window_height == h)) {
            next.window_height = h;
        }
        ImGui::EndDisabled();
    }
    if (host.window_max_height > 0) {
        ImGui::TextDisabled("    Largest that fits this screen: %dx%d. Larger sizes are off.",
                            host.window_max_height * 16 / 9, host.window_max_height);
    }
    ImGui::TextDisabled("    Applies at once and is saved. Resizing the window by hand is not saved.");
}

// Left/right (d-pad or arrows) step an integer slider while it has the navigation cursor (as the
// render-resolution slider does). Returns whether the value changed.
bool StepFocusedSlider(int& value, int min, int max) {
    if (!ImGui::IsItemFocused() || ImGui::IsItemActive()) {
        return false;
    }
    const ImGuiID id = ImGui::GetItemID();
    for (const ImGuiKey key :
         {ImGuiKey_GamepadDpadLeft, ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadRight, ImGuiKey_RightArrow}) {
        ImGui::SetKeyOwner(key, id);
    }
    const int old = value;
    if ((ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) &&
        value > min) {
        --value;
    }
    if ((ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight) || ImGui::IsKeyPressed(ImGuiKey_RightArrow)) &&
        value < max) {
        ++value;
    }
    return value != old;
}

// Graphics options (decision 0007; live, [display] scalingFilter, sharpness, anisotropicFiltering,
// antiAliasing): how the game image is scaled into the window, texture filtering and anti-aliasing.
void DrawGraphicsOptions(const HostCopy& host, Ps4GpuMenuSettings& next) {
    ImGui::Spacing();
    ImGui::TextUnformatted("Scaling filter (game image to window)");
    if (ImGui::RadioButton("Linear", next.scaling_filter == 0)) {
        next.scaling_filter = 0;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("FSR 1 (AMD FidelityFX Super Resolution)", next.scaling_filter == 1)) {
        next.scaling_filter = 1;
    }
    ImGui::BeginDisabled(next.scaling_filter != 1);
    ImGui::TextUnformatted("Sharpness");
    ImGui::SameLine();
    char label[32];
    std::snprintf(label, sizeof(label), next.sharpness ? "%d" : "0 (off)", next.sharpness);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.f);
    int sharpness = next.sharpness;
    bool changed = ImGui::SliderInt("##sharpness", &sharpness, 0, 10, label,
                                    ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    changed |= StepFocusedSlider(sharpness, 0, 10);
    if (changed) {
        next.sharpness = sharpness;
    }
    ImGui::EndDisabled();
    // What the filter does with this run's sizes: the frame is letterboxed at 16:9 into the drawable.
    const ImVec2 drawable = ImGui::GetIO().DisplaySize;
    if (host.render_size_known && drawable.x > 0.f && drawable.y > 0.f) {
        const float fit_h = std::min(drawable.y, drawable.x * 9.f / 16.f);
        const int out_h = static_cast<int>(fit_h);
        const char* what = out_h > host.render_height ? "upscaled"
                           : out_h < host.render_height ? "downscaled"
                                                        : "shown 1:1";
        ImGui::Text("    This run: %dx%d rendered, %s to %dx%d.", host.render_width,
                    host.render_height, what, out_h * 16 / 9, out_h);
    }
    ImGui::TextDisabled("    FSR 1 sharpens upscaling from a lower render resolution (for example 720p");
    ImGui::TextDisabled("    on a phone, 1080p on a 1440p or 4K screen); above the window's size it");
    ImGui::TextDisabled("    downscales with a smooth filter (supersampling). Linear is the cheapest.");

    ImGui::Spacing();
    ImGui::TextUnformatted("Anisotropic filtering");
    static constexpr int AnisoLevels[] = {0, 2, 4, 8, 16};
    for (size_t i = 0; i < sizeof(AnisoLevels) / sizeof(AnisoLevels[0]); ++i) {
        const int level = AnisoLevels[i];
        char name[16];
        std::snprintf(name, sizeof(name), level ? "%dx" : "Game", level);
        if (i) {
            ImGui::SameLine();
        }
        if (ImGui::RadioButton(name, next.anisotropy == level)) {
            next.anisotropy = level;
        }
    }
    ImGui::TextDisabled("    Sharper textures at grazing angles (floors, stages). Game = the game's own.");

    ImGui::Spacing();
    ImGui::TextUnformatted("Anti-aliasing");
    if (ImGui::RadioButton("Off", next.anti_aliasing == 0)) {
        next.anti_aliasing = 0;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("FXAA", next.anti_aliasing == 1)) {
        next.anti_aliasing = 1;
    }
    ImGui::TextDisabled("    FXAA smooths jagged edges of the rendered image (and softens small text a little).");
    ImGui::TextDisabled("    A higher render resolution than the window also removes jaggies (with FSR 1).");
    ImGui::TextDisabled("    These options apply at once and are saved.");
}

void DrawDisplayTab(HostCopy& host) {
    Ps4GpuMenuSettings next = host.settings;
    bool fps = next.show_fps_counter != 0;
    if (ImGui::Checkbox("Performance overlay (FPS, frame time)", &fps)) {
        next.show_fps_counter = fps;
    }
    FocusFirstItem();
    EnvNote(host, PS4GPU_MENU_ENV_SHOW_FPS_COUNTER);

#if defined(__APPLE__) && !TARGET_OS_IPHONE
    // iOS: the host never enables Apple's Metal HUD (it can lock up the GPU; decision 0009), so the
    // checkbox is left out there instead of doing nothing.
    bool hud = next.metal_hud != 0;
    if (ImGui::Checkbox("Apple Metal HUD", &hud)) {
        next.metal_hud = hud;
    }
    EnvNote(host, PS4GPU_MENU_ENV_METAL_HUD);
    if (!host.metal_hud_live) {
        ImGui::TextDisabled("    The HUD was off at launch: turning it on takes effect after a restart.");
    }
#endif

    ImGui::Spacing();
    ImGui::TextUnformatted("Pause button during songs");
    if (ImGui::RadioButton("Automatic (touch screens)", next.pause_button == 0)) {
        next.pause_button = 0;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("On##pause", next.pause_button == 1)) {
        next.pause_button = 1;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Off##pause", next.pause_button == 2)) {
        next.pause_button = 2;
    }
    ImGui::TextDisabled("    Top centre of the song screen: tap or click it to pause the game; hold it to open");
    ImGui::TextDisabled("    this menu.");

    ImGui::Spacing();
    ImGui::TextUnformatted("Frame-rate cap");
    EnvNote(host, PS4GPU_MENU_ENV_FRAME_RATE_CAP);
    if (ImGui::RadioButton("30 (game runs at half speed)", next.frame_rate_cap == 30)) {
        next.frame_rate_cap = 30;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("60 FPS", next.frame_rate_cap == 60)) {
        next.frame_rate_cap = 60;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("120 FPS", next.frame_rate_cap == 120)) {
        next.frame_rate_cap = 120;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("240 FPS", next.frame_rate_cap == 240)) {
        next.frame_rate_cap = 240;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("240 needs a 240 Hz display and a frame time under 4.2 ms;\n"
                          "built-in ProMotion displays show at most 120.");
    }
    ImGui::TextDisabled("    120 / 240 apply while a song is played: the song, notes, judgement and dancing");
    ImGui::TextDisabled("    follow the music. Menus stay at 60 (their animations step once per frame).");
    ImGui::TextDisabled("    Lower the render resolution if the song does not reach the cap.");
    ImGui::TextDisabled("    30 presents at most one frame per two vblanks; the game steps once per frame,");
    ImGui::TextDisabled("    so menus and movies run at half speed.");

    DrawWindowMode(host, next);
    DrawRenderResolution(host, next);
    DrawGraphicsOptions(host, next);

    if (std::memcmp(&next, &host.settings, sizeof(next)) != 0) {
        Commit(host, next);
    }
}

// Present thread only: the save folder snapshot (taken when the menu opens and after a save) and the text
// that the field edits.
Ps4GpuSaveView g_save_view;
char g_save_edit[1024] = "";

// System page, below the launch settings: the save-data root and a field to change it (saved to config.toml;
// applies at next launch; existing saves are never moved, copied or deleted).
void DrawSaveFolder(const HostCopy& host) {
    ImGui::Spacing();
    ImGui::TextUnformatted("Save folder (applies at next launch; existing saves are not moved)");
    EnvNote(host, PS4GPU_MENU_ENV_SAVE_FOLDER);
    if (!host.save_view || !host.save_set_folder) {
        ImGui::TextDisabled("    The save folder is not available: the host attached no save provider.");
        return;
    }
    if (g_save_stale.exchange(false)) {
        std::memset(&g_save_view, 0, sizeof(g_save_view));
        host.save_view(&g_save_view, host.save_user);
        std::snprintf(g_save_edit, sizeof(g_save_edit), "%s", g_save_view.folder_value);
    }
    ImGui::PushTextWrapPos(0.f);
    ImGui::Text("This run saves to: %s", g_save_view.folder);
    ImGui::TextDisabled("    Source: %s", g_save_view.source);
    ImGui::PopTextWrapPos();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 34.f);
    const bool entered = ImGui::InputText("##save_folder", g_save_edit, sizeof(g_save_edit),
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    g_render.dlc_text_active = g_render.dlc_text_active || ImGui::IsItemActive();
    ImGui::SameLine();
    if (ImGui::Button("Save##save_folder") || entered) {
        char error[256] = "";
        if (host.save_set_folder(g_save_edit, error, sizeof(error), host.save_user) != 0) {
            g_render.status = host.config_error.empty()
                                  ? std::string("Not saved: ") + error
                                  : std::string("Not saved (the settings file has an error, see above)");
            g_render.status_error = true;
        } else {
            g_render.status = "Saved to " + host.config_path + " (the save folder applies at next launch)";
            g_render.status_error = false;
            g_save_stale = true;
        }
    }
    ImGui::TextDisabled("    Empty = the default save folder. A leading ~ is your home folder; a relative path is");
    ImGui::TextDisabled("    relative to config.toml. Type the path (keyboard). PS4_SAVEDATA_DIR overrides it for one run.");
    if (g_save_view.env_fixed) {
        ImGui::TextDisabled("    PS4_SAVEDATA_DIR is set for this run: it overrides the saved folder.");
    }
    ImGui::TextDisabled("    If the folder cannot be created or written, the save fails with a warning in the log.");
}

void DrawSystemTab(HostCopy& host) {
    Ps4GpuMenuSettings next = host.settings;
    g_render.dlc_text_active = false; // set again by DrawSaveFolder if its field is being edited
    bool pro = next.is_ps4_pro != 0;
    if (ImGui::Checkbox("PS4 Pro (Neo) mode", &pro)) {
        next.is_ps4_pro = pro;
    }
    FocusFirstItem();
    EnvNote(host, PS4GPU_MENU_ENV_IS_PS4_PRO);
    ImGui::TextDisabled("    Applies at next launch: the game asks sceKernelIsNeoMode while it boots.");
    ImGui::Text("    This run: %s.", host.ps4_pro_at_launch ? "PS4 Pro (Neo) mode" : "base PS4");
    ImGui::TextDisabled("    The game then renders at 3840x2160 unless Display > Render resolution sets a size;");
    ImGui::TextDisabled("    the mode also changes other hardware paths (GPU clock, memory, tiling).");
    DrawRestartForLaunchSettings(host, next);
    if (std::memcmp(&next, &host.settings, sizeof(next)) != 0) {
        Commit(host, next);
    }
    DrawSaveFolder(host);
}

// Present thread only: the Controls page snapshot (large; rebuilt every frame the page is shown).
Ps4GpuControlsView g_controls_view;

// Controls page, first row: [input] mouse. The host applies it at once (the game's menu hooks read the
// setting at every poll) and saves it.
void DrawGameMouse(HostCopy& host) {
    Ps4GpuMenuSettings next = host.settings;
    bool mouse = next.game_mouse != 0;
    if (ImGui::Checkbox("Mouse and touch in the game's own menus and songs", &mouse)) {
        next.game_mouse = mouse;
    }
    FocusFirstItem();
    ImGui::TextDisabled("    Hover or tap selects, click confirms, right click goes back, wheel or drag scrolls;");
    ImGui::TextDisabled("    during a song fingers on the drawn targets are the buttons and a swipe is a scratch.");
    ImGui::TextDisabled("    Off: the game only reads the controller and the keyboard. Applies at once.");
    if (std::memcmp(&next, &host.settings, sizeof(next)) != 0) {
        Commit(host, next);
    }
    ImGui::Spacing();
}

void DrawControlsTab(HostCopy& host) {
    DrawGameMouse(host);
    if (!host.controls_view || !host.controls_command) {
        ImGui::TextUnformatted("Controls are not available: the host attached no controls provider.");
        g_render.focus_first_item = false;
        return;
    }
    Ps4GpuControlsView& view = g_controls_view;
    host.controls_view(&view, host.controls_user);
    const auto command = [&host](int cmd, int row, int device, int arg) {
        host.controls_command(cmd, row, device, arg, host.controls_user);
    };

    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24.f);
    const char* preview =
        view.choice >= 0 && view.choice < view.choice_count ? view.choices[view.choice] : "";
    if (ImGui::BeginCombo("Game controller", preview)) {
        for (int i = 0; i < view.choice_count; ++i) {
            ImGui::PushID(i);
            if (ImGui::Selectable(view.choices[i], i == view.choice)) {
                command(PS4GPU_CONTROLS_CHOOSE, 0, 0, i);
            }
            if (i == view.choice) {
                ImGui::SetItemDefaultFocus();
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    FocusFirstItem();
    ImGui::TextDisabled("Driving the game now: %s", view.active);
    if (ImGui::Button("Reset all to defaults")) {
        command(PS4GPU_CONTROLS_RESET, 0, -1, 0);
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset keyboard")) {
        command(PS4GPU_CONTROLS_RESET, 0, PS4GPU_CONTROLS_KEYBOARD, 0);
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset controller")) {
        command(PS4GPU_CONTROLS_RESET, 0, PS4GPU_CONTROLS_PAD, 0);
    }
    ImGui::TextDisabled("Cross / Enter / click: set.  Square / right-click: add another.  "
                        "Triangle / Backspace: unbind.");
    if (view.message[0]) {
        ImGui::TextColored(view.message_error ? ps4gpu_theme::Color(PS4_UI_DANGER_ON_BLUE)
                                              : ps4gpu_theme::Color(PS4_UI_MUTED),
                           "%s", view.message);
    } else {
        ImGui::TextDisabled("Changes apply at once and are saved to the settings file.");
    }

    const ImVec4 conflict_color = ps4gpu_theme::Color(PS4_UI_YELLOW);
    const float table_height =
        std::max(ImGui::GetFrameHeight() * 3.f,
                 ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 3.5f);
    // Header in its own table; the rows scroll in a navigation-flattened child so the d-pad moves
    // straight from the reset buttons into the cells (a ScrollY table's own child window would
    // first take the cursor as a whole and need an extra Cross to enter). Navigation keeps the
    // focused cell visible, which is how the pad scrolls the page.
    const auto setup_columns = [&view]() {
        ImGui::TableSetupColumn("PS4 input", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn("Keyboard", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableSetupColumn(view.pad_column, ImGuiTableColumnFlags_WidthStretch, 1.f);
    };
    if (ImGui::BeginTable("controls_header", 3, ImGuiTableFlags_None,
                          ImVec2(ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize, 0.f))) {
        setup_columns();
        // Plain text: TableHeadersRow() cells would take the pad cursor.
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        for (int col = 0; col < 3; ++col) {
            ImGui::TableSetColumnIndex(col);
            ImGui::TextUnformatted(ImGui::TableGetColumnName(col));
        }
        ImGui::EndTable();
    }
    const bool scroll_open = ImGui::BeginChild("controls_rows", ImVec2(0.f, table_height),
                                               ImGuiChildFlags_NavFlattened);
    if (scroll_open && ImGui::BeginTable("controls", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
        setup_columns();
        for (int row = 0; row < view.row_count && row < PS4GPU_CONTROLS_MAX_ROWS; ++row) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(view.rows[row].label);
            for (int device = 0; device < 2; ++device) {
                ImGui::TableSetColumnIndex(1 + device);
                ImGui::PushID(row * 2 + device);
                const bool conflict = view.rows[row].conflict[device] != 0;
                if (conflict) {
                    ImGui::PushStyleColor(ImGuiCol_Text, conflict_color);
                }
                if (ImGui::Button(view.rows[row].binding[device], ImVec2(-FLT_MIN, 0.f))) {
                    command(PS4GPU_CONTROLS_CAPTURE, row, device, 0);
                }
                if (conflict) {
                    ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                        ImGui::SetTooltip("An input here also drives another PS4 input of the same kind.");
                    }
                }
                const bool focused = ImGui::IsItemFocused();
                if ((ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) ||
                    (focused && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false))) {
                    command(PS4GPU_CONTROLS_CAPTURE, row, device, 1);
                } else if (focused && (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false) ||
                                       ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
                    command(PS4GPU_CONTROLS_CLEAR, row, device, 0);
                }
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::TextDisabled("Yellow: the input also drives another button (or another stick direction).");

    // Press-to-bind: the host captures the next key or controller input.
    if (view.capture_row >= 0 && !ImGui::IsPopupOpen("Bind input")) {
        ImGui::OpenPopup("Bind input");
    }
    if (ImGui::BeginPopupModal("Bind input", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        if (view.capture_row < 0) {
            ImGui::CloseCurrentPopup();
        } else {
            const bool keyboard = view.capture_device == PS4GPU_CONTROLS_KEYBOARD;
            ImGui::Text("%s %s %s", keyboard ? "Press a key" : "Press a controller button or move a stick",
                        view.capture_add ? "to add to" : "for",
                        view.rows[view.capture_row].label);
            ImGui::TextDisabled("%d s left.  %s", view.capture_ms_left / 1000 + 1,
                                keyboard ? "Escape cancels." : "Escape, Cancel or waiting cancels.");
            if (ImGui::Button("Cancel")) {
                command(PS4GPU_CONTROLS_CANCEL, 0, 0, 0);
            }
        }
        ImGui::EndPopup();
    }
    // A captured input that is already bound elsewhere.
    if (view.question && !ImGui::IsPopupOpen("Binding conflict")) {
        ImGui::OpenPopup("Binding conflict");
    }
    if (ImGui::BeginPopupModal("Binding conflict", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        if (!view.question) {
            ImGui::CloseCurrentPopup();
        } else {
            ImGui::TextUnformatted(view.question_text);
            if (ImGui::Button("Move it here")) {
                command(PS4GPU_CONTROLS_RESOLVE, 0, 0, 1);
            }
            ImGui::SameLine();
            if (ImGui::Button("Keep both")) {
                command(PS4GPU_CONTROLS_RESOLVE, 0, 0, 0);
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
                command(PS4GPU_CONTROLS_CANCEL, 0, 0, 0);
            }
        }
        ImGui::EndPopup();
    }
}

// "Quit the game?" (Quit / Cancel). Enter, Cross or a click on Quit quits; Escape or Cancel stays.
// Present thread only: the DLC snapshot (taken when the menu opens and after a save) and the folder
// text that the field edits.
Ps4GpuDlcView g_dlc_view;
char g_dlc_edit[1024] = "";

void DrawDlcTab(const HostCopy& host) {
    g_render.dlc_text_active = false;
    // No automatic focus on the field: a page switch must not start editing the folder.
    g_render.focus_first_item = false;
    if (!host.dlc_view || !host.dlc_set_folder) {
        ImGui::TextUnformatted("DLC is not available: the host attached no DLC provider.");
        return;
    }
    if (g_dlc_stale.exchange(false)) {
        std::memset(&g_dlc_view, 0, sizeof(g_dlc_view));
        host.dlc_view(&g_dlc_view, host.dlc_user);
        std::snprintf(g_dlc_edit, sizeof(g_dlc_edit), "%s", g_dlc_view.folder_value);
    }
    ImGui::TextUnformatted("DLC folder (applies at next launch)");
    EnvNote(host, PS4GPU_MENU_ENV_DLC_FOLDER);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 34.f);
    const bool entered = ImGui::InputText("##dlc_folder", g_dlc_edit, sizeof(g_dlc_edit),
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    g_render.dlc_text_active = ImGui::IsItemActive();
    ImGui::SameLine();
    if (ImGui::Button("Save folder") || entered) {
        char error[256] = "";
        if (host.dlc_set_folder(g_dlc_edit, error, sizeof(error), host.dlc_user) != 0) {
            g_render.status = host.config_error.empty()
                                  ? std::string("Not saved: ") + error
                                  : std::string("Not saved (the settings file has an error, see above)");
            g_render.status_error = true;
        } else {
            g_render.status = "Saved to " + host.config_path + " (the DLC folder applies at next launch)";
            g_render.status_error = false;
            g_dlc_stale = true;
        }
    }
    ImGui::TextDisabled("    Type the path (keyboard); a leading ~ is your home folder. Empty = the default folder.");
    ImGui::TextDisabled("    The default folder is addcont next to config.toml (created at launch).");
    if (g_dlc_view.env_fixed) {
        ImGui::TextDisabled("    PS4_ADDCONT_DIR is set for this run: it overrides the saved folder.");
    }
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0.f);
    if (g_dlc_view.error[0]) {
        ImGui::TextColored(ps4gpu_theme::Color(PS4_UI_DANGER_ON_BLUE), "This run reads: %s (%s)", g_dlc_view.folder,
                           g_dlc_view.error);
    } else {
        ImGui::Text("This run reads: %s", g_dlc_view.folder);
        ImGui::TextDisabled("    Source: %s%s", g_dlc_view.source,
                            g_dlc_view.folder_exists ? "" : " (missing: created at launch if it is the default)");
    }
    ImGui::PopTextWrapPos();
    ImGui::Text("Add-ons found: %d. Skipped folder entries: %d (one WARNING each in the log at launch).",
                g_dlc_view.entry_count, g_dlc_view.skipped_count);
    ImGui::TextDisabled("    Every valid add-on is listed to the game at launch; no flag is needed per launch.");
    ImGui::Spacing();
    if (ImGui::BeginChild("##dlc_entries", ImVec2(0.f, ImGui::GetTextLineHeightWithSpacing() * 9.f), true)) {
        if (g_dlc_view.shown == 0) {
            ImGui::TextDisabled("No add-ons yet. Copy add-on folders (each with sce_sys/param.sfo) into the folder.");
        }
        for (int i = 0; i < g_dlc_view.shown; ++i) {
            const auto& e = g_dlc_view.entries[i];
            ImGui::Text("%d. %s", i + 1, e.title[0] ? e.title : "(no title)");
            ImGui::SameLine();
            ImGui::TextDisabled("%s", e.content_id);
        }
        if (g_dlc_view.entry_count > g_dlc_view.shown) {
            ImGui::TextDisabled("... and %d more (all are listed to the game)", g_dlc_view.entry_count - g_dlc_view.shown);
        }
    }
    ImGui::EndChild();
}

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

void BuildQuitPrompt(vk::Extent2D extent) {
    const bool first = !g_render.quit_shown;
    g_render.quit_shown = true;
    ImGui::SetNextWindowPos(ImVec2(extent.width * 0.5f, extent.height * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (first) {
        ImGui::SetNextWindowFocus();
    }
    // A light dialogue box with a blue title bar; the title is drawn by Begin, in white.
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ps4gpu_theme::Color(PS4_UI_PAPER));
    ImGui::PushStyleColor(ImGuiCol_NavCursor, ps4gpu_theme::Color(PS4_UI_INK));
    ImGui::PushStyleColor(ImGuiCol_Border, ps4gpu_theme::Color(PS4_UI_ROW));
    ImGui::Begin("QUIT THE GAME?###ps4gpu_quit", nullptr,
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);
    if (first) {
        ImGui::SetKeyboardFocusHere(0); // the Quit button
        ImGui::SetNavCursorVisible(true);
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ps4gpu_theme::Color(PS4_UI_INK));
    for (ImGuiCol slot : {ImGuiCol_Button, ImGuiCol_ButtonHovered, ImGuiCol_ButtonActive}) {
        ImGui::PushStyleColor(slot, ps4gpu_theme::Color(PS4_UI_ORANGE)); // the primary answer
    }
    const ImVec2 answer(ImGui::GetFontSize() * 9.f, ImGui::GetFontSize() * 1.9f);
    const bool quit_pressed = ImGui::Button("Quit", answer);
    ImGui::PopStyleColor(3);
    if (quit_pressed) {
        void (*quit)() = nullptr;
        {
            std::scoped_lock lk{g_mutex};
            quit = g_quit_handler;
            SetQuitPromptLocked(false);
        }
        if (quit) {
            quit();
        }
    }
    ImGui::SameLine();
    for (ImGuiCol slot : {ImGuiCol_Button, ImGuiCol_ButtonHovered, ImGuiCol_ButtonActive}) {
        ImGui::PushStyleColor(slot, ps4gpu_theme::Color(PS4_UI_WHITE));
    }
    const bool cancel_pressed = ImGui::Button("Cancel", answer);
    ImGui::PopStyleColor(3);
    if (cancel_pressed) {
        std::scoped_lock lk{g_mutex};
        SetQuitPromptLocked(false);
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ps4gpu_theme::Color(PS4_UI_INK_SOFT));
    ImGui::TextUnformatted("Enter or Cross: quit.  Escape or Cancel: stay in the game.");
    ImGui::PopStyleColor(2); // this and the dialogue box's ink
    ImGui::End();
    ImGui::PopStyleColor(3);
}

void BuildUi(vk::Extent2D extent) {
    HostCopy host;
    {
        std::scoped_lock lk{g_mutex};
        host = g_host;
    }
    const MenuLayout layout = ComputeLayout(extent); // FontScaleMain and the touch row height are set in BeginFrame
    ImGui::SetNextWindowPos(ImVec2(extent.width * 0.5f, layout.top), ImGuiCond_Always, ImVec2(0.5f, 0.f));
    ImGui::SetNextWindowSize(layout.size, ImGuiCond_Always);
    if (g_render.focus_next) {
        ImGui::SetNextWindowFocus();
        g_render.focus_next = false;
    }
    const std::string title =
        "SETTINGS" + (host.title.empty() ? std::string() : " - " + host.title) + "###ps4gpu_menu";
    // The title bar's X (ImGui draws it, mouse and touch) closes the menu.
    bool window_open = true;
    ImGui::Begin(title.c_str(), &window_open,
                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoSavedSettings);
    ps4gpu_theme::DrawBackdrop();
    // iOS: long help texts wrap at the window edge (macOS keeps its one-line texts).
    const bool touch_ui = PixelsPerPoint() > 0.f;
    if (touch_ui) {
        ImGui::PushTextWrapPos(0.f);
    }
    if (!host.attached) {
        ImGui::TextColored(ps4gpu_theme::Color(PS4_UI_YELLOW),
                           "No host settings are attached; changes apply to this run only.");
    }
    if (!host.config_error.empty()) {
        ImGui::PushTextWrapPos(0.f);
        ImGui::TextColored(ps4gpu_theme::Color(PS4_UI_DANGER_ON_BLUE),
                           "Settings file error (it will not be overwritten): %s",
                           host.config_error.c_str());
        ImGui::PopTextWrapPos();
    }
    // L1/R1 (Q/E on the keyboard) switch pages; the tab bar is also reachable with the d-pad.
    constexpr int PageCount = 4;
    int request = -1;
    // Circle (Back) with nothing left to cancel closes the menu. A popup that this press closed (it was
    // open last frame) and a field being edited keep the menu open; Escape stays with the host.
    const bool popup_open = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    const bool back_closes = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) && !popup_open &&
                             !g_render.popup_open_last && !g_render.dlc_text_active &&
                             !ImGui::IsAnyItemActive();
    g_render.popup_open_last = popup_open;
    if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) || g_render.dlc_text_active) {
        // A Controls page question or capture is open, or the DLC folder is being typed: stay on the page.
    } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_PageUp, false)) {
        request = (g_render.page + PageCount - 1) % PageCount;
    } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) ||
               ImGui::IsKeyPressed(ImGuiKey_PageDown, false)) {
        request = (g_render.page + 1) % PageCount;
    }
    if (request >= 0) {
        g_render.focus_first_item = true;
    }
    static constexpr const char* PageNames[PageCount] = {"DISPLAY", "SYSTEM", "CONTROLS", "DLC"};
    if (ImGui::BeginTabBar("pages")) {
        for (int i = 0; i < PageCount; ++i) {
            const ImGuiTabItemFlags flags = request == i ? ImGuiTabItemFlags_SetSelected : 0;
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, TabFramePadding());
            const bool tab_open = ImGui::BeginTabItem(PageNames[i], nullptr, flags);
            ImGui::PopStyleVar();
            if (tab_open) {
                if (g_render.page != i && request < 0) {
                    g_render.focus_first_item = true; // selected with the d-pad or the mouse
                }
                g_render.page = i;
                ImGui::Spacing();
                switch (i) {
                case 0:
                    DrawDisplayTab(host);
                    break;
                case 1:
                    DrawSystemTab(host);
                    break;
                case 2:
                    DrawControlsTab(host);
                    break;
                default:
                    DrawDlcTab(host);
                    break;
                }
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    const float footer = ImGui::GetFrameHeightWithSpacing() * 2.f + ImGui::GetStyle().WindowPadding.y;
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), ImGui::GetWindowHeight() - footer));
    ImGui::Separator();
    if (!g_render.status.empty()) {
        ImGui::TextColored(g_render.status_error ? ps4gpu_theme::Color(PS4_UI_DANGER_ON_BLUE)
                                                 : ps4gpu_theme::Color(PS4_UI_MUTED),
                           "%s", g_render.status.c_str());
    } else {
        ImGui::TextDisabled("Settings file: %s",
                            host.config_path.empty() ? "(none)" : host.config_path.c_str());
    }
    if (ImGui::Button("Close")) {
        std::scoped_lock lk{g_mutex};
        SetOpenLocked(false);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("F1, Esc, Circle or holding L3+R3: close.  L1/R1 or Q/E: change page.  "
                        "The game gets no input while the menu is open.");
    if (touch_ui) {
        ImGui::PopTextWrapPos();
        if (popup_open) {
            g_render.touch = {};
        } else {
            UpdateTouchScroll(ImGui::GetIO(), PixelsPerPoint());
        }
    }
    ImGui::End();
    if (back_closes || !window_open) {
        std::scoped_lock lk{g_mutex};
        SetOpenLocked(false);
        if (back_closes) {
            g_pad_suppress = true; // the held Circle stays out of the game until released
        }
    }
}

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

} // namespace

namespace Ps4Gpu::Menu {

bool BeginFrame(const Vulkan::Instance& instance, vk::Format format, u32 frames_in_flight,
                vk::Extent2D extent) {
    g_render.draw_data = nullptr;
    // With the menu and the prompt closed, ImGui still runs while there is something to draw over the
    // game image (the pause button, a hold's progress); it gets no input then.
    const bool overlay = !InputActive() && GestureOverlayWanted();
    if (!InputActive()) {
        g_render.quit_shown = false;
        g_render.popup_open_last = false;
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
    DrainInput(io);
    ImGuiStyle& style = ImGui::GetStyle();
    const float scale = ComputeLayout(extent).scale;
    style.FontScaleMain = scale;
    const float ppp = PixelsPerPoint();
    if (ppp > 0.f) {
        // iOS: the sizes follow the text (checkboxes and frames stay about 1.3 times the font height). A
        // touch row is at least 44 points high: the item spacing makes up the rest, not the frame padding.
        const ImGuiStyle& base = g_render.base_style;
        auto sc = [scale](ImVec2 v) { return ImVec2(ImTrunc(v.x * scale), ImTrunc(v.y * scale)); };
        style.WindowPadding = sc(base.WindowPadding);
        style.FramePadding = sc(base.FramePadding);
        style.ItemSpacing = sc(base.ItemSpacing);
        style.ItemInnerSpacing = sc(base.ItemInnerSpacing);
        style.WindowRounding = ImTrunc(base.WindowRounding * scale);
        style.FrameRounding = ImTrunc(base.FrameRounding * scale);
        style.ScrollbarSize = ImTrunc(base.ScrollbarSize * scale);
        style.GrabMinSize = ImTrunc(base.GrabMinSize * scale);
        const float frame_h = kBaseFontPx * scale + 2.f * style.FramePadding.y;
        style.ItemSpacing.y = std::max(style.ItemSpacing.y, 44.f * ppp - frame_h);
    }
    ImGui::NewFrame();
    if (g_open.load()) {
        BuildUi(extent);
    }
    if (g_quit_prompt.load()) {
        BuildQuitPrompt(extent);
    }
    if (overlay) {
        DrawGestureOverlay(extent);
    }
    ImGui::Render();
    if (!InputActive() && !overlay) {
        // Closed by the Close button or the prompt: nothing more to draw this frame.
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
}

extern "C" void ps4gpu_menu_set_open(int open) {
    std::scoped_lock lk{g_mutex};
    SetOpenLocked(open != 0);
}

extern "C" void ps4gpu_menu_toggle(void) {
    std::scoped_lock lk{g_mutex};
    if (g_quit_prompt.load()) {
        return; // F1 waits until the quit prompt is answered
    }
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
        SetOpenLocked(false);
    } else if (g_quit_prompt.load()) {
        SetQuitPromptLocked(false);
    } else {
        SetQuitPromptLocked(true);
    }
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
    // Button bit 2: the pointer is a finger (the iOS host), so a vertical drag scrolls the window.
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
