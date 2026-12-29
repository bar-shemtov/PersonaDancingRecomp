// SPDX-License-Identifier: GPL-2.0-or-later
// Linux host of the in-game settings menu, ported from the overlay's macOS
// ps4_settings_menu.m. The shared Dear ImGui menu (runtime/gpu/ps4gpu/menu.cpp)
// draws it. This file applies and saves its changes, serves the DLC, saves and
// Controls pages, and routes SDL keyboard, mouse and controller input to it.
// Key codes are the input map's codes (ps4_input_key_from_hid_usage).
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "linux_host.h"
#include "ps4_addcont.h"
#include "ps4_config.h"
#include "ps4_render_size.h"
#include "ps4_settings_menu.h"
#include "ps4_sfo.h"
#include "ps4gpu.h"

#define KEY_F1 122
#define KEY_ESCAPE 53

static atomic_int attached;
static char title[256];
static Ps4GpuMenuHost menu_host;

// Present thread: the menu changed a setting (overlay and frame cap already applied by ps4gpu).
static int on_menu_change(const Ps4GpuMenuSettings *s, char *error, size_t error_size, void *user) {
    (void)user;
    Ps4Config *cfg = ps4_config_get();
    ps4_config_lock();
    const int window_changed = s->fullscreen != cfg->effective.fullscreen ||
                               s->window_height != cfg->effective.window_height;
    // Only the changed setting goes to the file, so an environment override is never saved.
#define MENU_TAKE(field)                                                                           \
    if (s->field != cfg->effective.field) {                                                        \
        cfg->effective.field = s->field;                                                           \
        cfg->file.field = s->field;                                                                \
    }
    MENU_TAKE(show_fps_counter)
    MENU_TAKE(frame_rate_cap)
    MENU_TAKE(is_ps4_pro)
    MENU_TAKE(render_height)
    MENU_TAKE(fullscreen)
    MENU_TAKE(window_height)
    MENU_TAKE(skip_intro)
    MENU_TAKE(game_mouse)
    MENU_TAKE(scaling_filter)
    MENU_TAKE(sharpness)
    MENU_TAKE(anisotropy)
    MENU_TAKE(anti_aliasing)
    MENU_TAKE(game_anti_aliasing) // live: read at every frame (games/p3d/p3d_quality.c)
    MENU_TAKE(depth_of_field)
    MENU_TAKE(full_shadows)
    MENU_TAKE(pause_button)
    MENU_TAKE(touch_controls)
    MENU_TAKE(button_icons)
    MENU_TAKE(menu_look)
#undef MENU_TAKE
    const int rc = ps4_config_save(cfg);
    if (rc != 0) snprintf(error, error_size, "%s", cfg->error);
    const int fullscreen = cfg->effective.fullscreen, height = cfg->effective.window_height;
    ps4_config_unlock();
    if (window_changed) linux_host_window_mode(fullscreen, height);
    return rc;
}

static const char *menu_getenv(const char *name) {
    return getenv(name);
}

static void dlc_entry(const Ps4AddcontEntry *e, int valid, const char *why, void *user) {
    (void)why;
    Ps4GpuDlcView *view = user;
    if (!valid) {
        view->skipped_count++;
        return;
    }
    view->entry_count++;
    if (view->shown < PS4GPU_DLC_MAX_ENTRIES) {
        const int i = view->shown++;
        snprintf(view->entries[i].title, sizeof(view->entries[i].title), "%s", e->title);
        snprintf(view->entries[i].content_id, sizeof(view->entries[i].content_id), "%s", e->content_id);
    }
}

static void dlc_view(Ps4GpuDlcView *view, void *user) {
    (void)user;
    Ps4Config *cfg = ps4_config_get();
    Ps4DlcFolderSource source = PS4_DLC_FOLDER_DEFAULT;
    ps4_config_lock();
    snprintf(view->folder_value, sizeof(view->folder_value), "%s", cfg->file.dlc_folder);
    if (ps4_config_dlc_folder(cfg, menu_getenv, view->folder, sizeof(view->folder), &source) != 0)
        snprintf(view->error, sizeof(view->error), "the folder cannot be formed; set [dlc] folder in config.toml");
    view->env_fixed = (cfg->env_mask & PS4_SETTING_DLC_FOLDER) != 0;
    ps4_config_unlock();
    snprintf(view->source, sizeof(view->source), "%s",
             source == PS4_DLC_FOLDER_ENV    ? "PS4_ADDCONT_DIR, this run"
             : source == PS4_DLC_FOLDER_FILE ? "config.toml [dlc] folder"
                                             : "the default folder next to config.toml");
    struct stat st;
    view->folder_exists = view->folder[0] && stat(view->folder, &st) == 0 && S_ISDIR(st.st_mode);
    if (view->folder_exists && view->error[0] == '\0' && ps4_addcont_scan(view->folder, dlc_entry, view) != 0)
        snprintf(view->error, sizeof(view->error), "cannot read it: %s", strerror(errno));
}

static void saves_view(Ps4GpuSaveView *view, void *user) {
    (void)user;
    Ps4Config *cfg = ps4_config_get();
    Ps4SaveFolderSource source = PS4_SAVE_FOLDER_DEFAULT;
    ps4_config_lock();
    snprintf(view->folder_value, sizeof(view->folder_value), "%s", cfg->file.save_folder);
    if (ps4_config_save_folder(cfg, menu_getenv, view->folder, sizeof(view->folder), &source) != 0)
        snprintf(view->folder, sizeof(view->folder), "(cannot be formed: set [saves] folder in config.toml)");
    view->env_fixed = (cfg->env_mask & PS4_SETTING_SAVE_FOLDER) != 0;
    ps4_config_unlock();
    snprintf(view->source, sizeof(view->source), "%s",
             source == PS4_SAVE_FOLDER_ENV    ? "PS4_SAVEDATA_DIR, this run"
             : source == PS4_SAVE_FOLDER_FILE ? "config.toml [saves] folder"
                                              : "the default save folder");
}

// Saves a typed folder to config.toml; it applies at next launch.
static int set_folder(char *field, size_t capacity, const char *what, const char *folder, char *error,
                      size_t error_size) {
    Ps4Config *cfg = ps4_config_get();
    ps4_config_lock();
    if (strlen(folder) >= capacity) {
        snprintf(error, error_size, "the folder is longer than %d bytes", (int)capacity - 1);
        ps4_config_unlock();
        return -1;
    }
    char previous[1024];
    snprintf(previous, sizeof(previous), "%s", field);
    snprintf(field, capacity, "%s", folder);
    const int rc = ps4_config_save(cfg);
    if (rc != 0) {
        snprintf(error, error_size, "%s", cfg->error);
        snprintf(field, capacity, "%s", previous);
    }
    ps4_config_unlock();
    fprintf(stderr, "[settings] %s folder %s: '%s'\n", what, rc == 0 ? "saved" : "not saved", folder);
    return rc;
}

static int saves_set_folder(const char *folder, char *error, size_t error_size, void *user) {
    (void)user;
    Ps4Config *cfg = ps4_config_get();
    _Static_assert(sizeof(cfg->file.save_folder) <= 1024, "previous buffer");
    return set_folder(cfg->file.save_folder, sizeof(cfg->file.save_folder), "save", folder, error, error_size);
}

static int dlc_set_folder(const char *folder, char *error, size_t error_size, void *user) {
    (void)user;
    Ps4Config *cfg = ps4_config_get();
    _Static_assert(sizeof(cfg->file.dlc_folder) <= 1024, "previous buffer");
    return set_folder(cfg->file.dlc_folder, sizeof(cfg->file.dlc_folder), "DLC", folder, error, error_size);
}

static void controls_view(Ps4GpuControlsView *view, void *user) {
    ps4_pad_controls_view(view, user);
}

static void controls_command(int command, int row, int device, int arg, void *user) {
    ps4_pad_controls_command(command, row, device, arg, user);
}

static void build_title(void) {
    char name[128] = "", title_id[32] = "";
    Ps4SfoContext sfo = {0};
    if (ps4_sfo_find_and_load(&sfo)) {
        ps4_sfo_get_string(&sfo, "TITLE", name, sizeof(name));
        ps4_sfo_get_string(&sfo, "TITLE_ID", title_id, sizeof(title_id));
        ps4_sfo_free(&sfo);
    }
    if (name[0] && title_id[0]) snprintf(title, sizeof(title), "%s (%s)", name, title_id);
    else snprintf(title, sizeof(title), "%s", name[0] ? name : title_id);
}

static void quit_from_menu(void) {
    linux_host_quit();
}

static void restart_from_menu(void) {
    linux_host_restart();
}

void ps4_settings_menu_attach(void *layer) {
    (void)layer;
    if (atomic_load(&attached)) return;
    Ps4Config *cfg = ps4_config_get();
    ps4_config_lock();
    const Ps4Settings e = cfg->effective;
    Ps4GpuMenuHost host;
    memset(&host, 0, sizeof(host));
    host.settings.show_fps_counter = e.show_fps_counter;
    host.settings.frame_rate_cap = e.frame_rate_cap;
    host.settings.is_ps4_pro = e.is_ps4_pro;
    host.settings.render_height = e.render_height;
    host.settings.fullscreen = e.fullscreen;
    host.settings.window_height = e.window_height;
    host.settings.game_mouse = e.game_mouse;
    host.settings.skip_intro = e.skip_intro;
    host.settings.scaling_filter = e.scaling_filter;
    host.settings.sharpness = e.sharpness;
    host.settings.anisotropy = e.anisotropy;
    host.settings.anti_aliasing = e.anti_aliasing;
    host.settings.game_anti_aliasing = e.game_anti_aliasing;
    host.settings.depth_of_field = e.depth_of_field;
    host.settings.full_shadows = e.full_shadows;
    host.settings.pause_button = e.pause_button;
    host.settings.touch_controls = e.touch_controls;
    host.settings.button_icons = e.button_icons;
    host.settings.menu_look = e.menu_look;
    host.window_max_height = linux_host_window_max_height();
    host.ps4_pro_at_launch = cfg->launch.is_ps4_pro;
    host.full_shadows_at_launch = cfg->launch.full_shadows;
    host.render_size_known = ps4_render_size_status(&host.game_render_width, &host.game_render_height,
                                                    &host.render_width, &host.render_height);
    host.metal_hud_live = 0; // Apple's Metal HUD does not exist here
    host.env_mask = cfg->env_mask; // PS4_SETTING_* and PS4GPU_MENU_ENV_* share bit positions
    _Static_assert(PS4_SETTING_COUNT == PS4GPU_MENU_ENV_COUNT, "settings and menu environment bits differ");
    for (int i = 0; i < PS4_SETTING_COUNT; i++) host.env_names[i] = cfg->env_names[i][0] ? cfg->env_names[i] : NULL;
    build_title();
    host.title = title;
    host.config_path = cfg->path;
    host.config_error = cfg->file_error ? cfg->error : "";
    host.on_change = on_menu_change;
    host.controls_view = controls_view;
    host.controls_command = controls_command;
    host.dlc_view = dlc_view;
    host.dlc_set_folder = dlc_set_folder;
    host.save_view = saves_view;
    host.save_set_folder = saves_set_folder;
    ps4gpu_menu_configure(&host);
    menu_host = host;
    ps4_config_unlock();
    ps4gpu_set_perf_overlay(e.show_fps_counter);
    if (ps4gpu_set_frame_cap((uint32_t)e.frame_rate_cap) != 0 || ps4gpu_set_scaling(e.scaling_filter, e.sharpness) != 0 ||
        ps4gpu_set_anisotropy(e.anisotropy) != 0 || ps4gpu_set_post_aa(e.anti_aliasing) != 0) {
        fprintf(stderr, "[settings] FATAL saved display settings rejected by the GPU backend (frameRateCap=%d "
                        "scalingFilter=%d sharpness=%d anisotropicFiltering=%d antiAliasing=%d)\n",
                e.frame_rate_cap, e.scaling_filter, e.sharpness, e.anisotropy, e.anti_aliasing);
        abort();
    }
    ps4gpu_menu_set_quit_handler(quit_from_menu);
    ps4gpu_menu_set_restart_handler(restart_from_menu);
    atomic_store(&attached, 1);
    fprintf(stderr, "[settings] in-game menu ready: F1 or hold L3+R3 (settings file %s)\n", cfg->path);
}

int ps4_settings_menu_is_open(void) {
    return atomic_load(&attached) && ps4gpu_menu_is_open();
}

static int menu_key_for(int code) {
    switch (code) {
    case 126: return PS4GPU_KEY_UP;
    case 125: return PS4GPU_KEY_DOWN;
    case 123: return PS4GPU_KEY_LEFT;
    case 124: return PS4GPU_KEY_RIGHT;
    case 36: case 76: return PS4GPU_KEY_ENTER; // Return, keypad Enter
    case 49: return PS4GPU_KEY_SPACE;
    case 48: return PS4GPU_KEY_TAB;
    case 51: return PS4GPU_KEY_BACKSPACE;
    case 12: return PS4GPU_KEY_PAGE_PREV; // Q (L1 in the game's keyboard map)
    case 14: return PS4GPU_KEY_PAGE_NEXT; // E (R1)
    default: return 0;
    }
}

int ps4_settings_menu_handle_key(unsigned short code, int is_down, int is_repeat, int command_down) {
    if (command_down) return 0;
    // The Controls page waits for a key to bind: it gets the key first (F1 included).
    if (ps4_settings_menu_is_open() && ps4_pad_capture_key(code, is_down, is_repeat)) return 1;
    if (code == KEY_F1) {
        if (!is_down || is_repeat) return 1;
        if (!atomic_load(&attached)) {
            fprintf(stderr, "[settings] menu not ready yet (the GPU backend starts with the first frame)\n");
            return 1;
        }
        ps4gpu_menu_toggle();
        if (ps4gpu_menu_is_open()) ps4_pad_release_keys();
        return 1;
    }
    if (code == KEY_ESCAPE) {
        // Escape closes the menu, dismisses the quit prompt, or asks "Quit the game?".
        if (is_down && !is_repeat) {
            if (!atomic_load(&attached)) {
                linux_host_quit();
                return 1;
            }
            ps4gpu_menu_escape();
            if (ps4_settings_menu_is_open()) ps4_pad_release_keys();
        }
        return 1;
    }
    if (!ps4_settings_menu_is_open()) return 0;
    const int key = menu_key_for(code);
    if (key && !(is_down && is_repeat && key != PS4GPU_KEY_UP && key != PS4GPU_KEY_DOWN &&
                 key != PS4GPU_KEY_LEFT && key != PS4GPU_KEY_RIGHT))
        ps4gpu_menu_key(key, is_down);
    return 1;
}

void ps4_settings_menu_handle_mouse(float x, float y, int buttons, float wheel) {
    if (!ps4_settings_menu_is_open()) return;
    ps4gpu_menu_mouse(x, y, buttons);
    if (wheel != 0.f) ps4gpu_menu_wheel(wheel);
}

int ps4_settings_menu_filter_pad(uint32_t buttons, uint8_t lx, uint8_t ly) {
    if (!atomic_load(&attached)) return 0;
    return ps4gpu_menu_pad(buttons, lx, ly);
}

void ps4_settings_native_set_open(int open) {
    (void)open;
}

// SDL delivers UTF-8 text; the menu takes one codepoint at a time and drops control characters.
void ps4_settings_menu_handle_text(const char *utf8) {
    if (!utf8 || !ps4_settings_menu_is_open()) return;
    const unsigned char *p = (const unsigned char *)utf8;
    while (*p) {
        unsigned int cp = *p;
        int more = 0;
        if (cp >= 0xF0 && cp < 0xF8) {
            cp &= 0x07;
            more = 3;
        } else if (cp >= 0xE0 && cp < 0xF0) {
            cp &= 0x0F;
            more = 2;
        } else if (cp >= 0xC0 && cp < 0xE0) {
            cp &= 0x1F;
            more = 1;
        } else if (cp >= 0x80) {
            p++; // a stray continuation byte
            continue;
        }
        p++;
        for (; more && *p; more--, p++) cp = (cp << 6) | (*p & 0x3F);
        if (more == 0 && cp >= 0x20 && cp != 0x7F) ps4gpu_menu_text(cp);
    }
}

void ps4_settings_menu_open_page(int page) {
    if (ps4gpu_menu_open_page(page)) ps4_pad_release_keys();
}

void ps4_settings_menu_open_by_gesture(const char *gesture) {
    if (!atomic_load(&attached)) {
        fprintf(stderr, "[settings] menu not ready yet (the GPU backend starts with the first frame)\n");
        return;
    }
    if (ps4gpu_menu_is_open()) return;
    fprintf(stderr, "[settings] menu opened by %s\n", gesture ? gesture : "a gesture");
    ps4gpu_menu_set_open(1);
    ps4_pad_release_keys();
}

void ps4_settings_menu_hold_progress(float progress) {
    ps4gpu_menu_set_hold_progress(progress);
}

void ps4_settings_pause_button(int visible, int pressed, float hold) {
    ps4gpu_set_pause_button(visible, pressed, hold);
}
