// SPDX-License-Identifier: GPL-2.0-only
#include "linux_host.h"
#include <SDL3/SDL.h>
#include <pthread.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ps4_config.h"
#include "ps4_game_mouse.h"
#include "ps4_input_map.h"
#include "ps4_settings_menu.h"

void linux_pad_event(const SDL_Event *event);
void linux_pad_shutdown(void);

static SDL_Window *window;
static int width = 1280, height = 720;
static atomic_bool done;
static char **saved_argv;
static atomic_int max_height;
static bool text_input;

typedef struct {
    int argc;
    char **argv;
    int (*run)(int, char **);
    int result;
} Guest;

static void *start_guest(void *arg) {
    Guest *guest = arg;
    guest->result = guest->run(guest->argc, guest->argv);
    atomic_store(&done, true);
    return NULL;
}

void linux_gpu_surface(Ps4GpuConfig *cfg) {
    cfg->linux_window = window;
    cfg->surface_width = width;
    cfg->surface_height = height;
}

// Largest 16:9 content height, a multiple of 9, that fits the usable display area.
static int fitting_height(void) {
    SDL_Rect area;
    SDL_DisplayID display = window ? SDL_GetDisplayForWindow(window) : SDL_GetPrimaryDisplay();
    if (!display || !SDL_GetDisplayUsableBounds(display, &area)) return 0;
    int h = area.h < area.w * 9 / 16 ? area.h : area.w * 9 / 16;
    return h >= 9 ? h / 9 * 9 : 0;
}

int linux_host_window_max_height(void) {
    return atomic_load(&max_height);
}

typedef struct {
    int fullscreen, height;
} WindowMode;

// Main thread: windowHeight is the 16:9 content height in points, 0 for the default size.
static void apply_window_mode(void *arg) {
    WindowMode *mode = arg;
    if (window) {
        const int limit = atomic_load(&max_height);
        int h = mode->height > 0 ? mode->height : 720;
        if (limit > 0 && h > limit) h = limit;
        if (!SDL_SetWindowFullscreen(window, mode->fullscreen != 0))
            fprintf(stderr, "[linux] fullscreen %d: %s\n", mode->fullscreen, SDL_GetError());
        if (!mode->fullscreen && !SDL_SetWindowSize(window, h * 16 / 9, h))
            fprintf(stderr, "[linux] window size: %s\n", SDL_GetError());
        fprintf(stderr, "[linux] window %s, content height %d\n", mode->fullscreen ? "fullscreen" : "windowed", h);
    }
    free(mode);
}

void linux_host_window_mode(int fullscreen, int window_height) {
    WindowMode *mode = malloc(sizeof(*mode));
    if (!mode) return;
    *mode = (WindowMode){fullscreen, window_height};
    if (!SDL_RunOnMainThread(apply_window_mode, mode, false)) {
        fprintf(stderr, "[linux] window change not applied: %s\n", SDL_GetError());
        free(mode);
    }
}

// A fullscreen change made by the window manager is shown in the menu and saved.
static void note_fullscreen(bool on) {
    ps4gpu_menu_note_fullscreen(on);
    Ps4Config *cfg = ps4_config_get();
    ps4_config_lock();
    if (cfg->effective.fullscreen != on) {
        cfg->effective.fullscreen = cfg->file.fullscreen = on;
        if (ps4_config_save(cfg) != 0) fprintf(stderr, "[linux] fullscreen not saved: %s\n", cfg->error);
    }
    ps4_config_unlock();
}

_Noreturn void linux_host_quit(void) {
    // No guest stop protocol yet. Never tear down memory under a running guest.
    fprintf(stderr, "[linux] Quit, terminating guest process\n");
    fflush(stderr);
    _Exit(0);
}

// The menu's "Restart now" for launch-only settings: the guest has no cooperative
// shutdown, so the process image is replaced with the same arguments and environment.
void linux_host_restart(void) {
    fprintf(stderr, "[linux] restarting the game to apply launch-only settings\n");
    fflush(stdout);
    fflush(stderr);
    execv("/proc/self/exe", saved_argv);
    fprintf(stderr, "[linux] restart failed: execv: %s\n", strerror(errno));
}

// Keyboard, mouse and text go to the menu first; it keeps what belongs to it.
static bool menu_event(const SDL_Event *event) {
    static SDL_MouseButtonFlags held;
    switch (event->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        const int code = ps4_input_key_from_hid_usage(event->key.scancode);
        const bool command = (event->key.mod & SDL_KMOD_GUI) != 0;
        return code >= 0 && ps4_settings_menu_handle_key((unsigned short)code, event->key.down, event->key.repeat, command);
    }
    case SDL_EVENT_TEXT_INPUT:
        ps4_settings_menu_handle_text(event->text.text);
        return true;
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL: {
        int w = 0, h = 0;
        float x = 0, y = 0;
        if (!window || !SDL_GetWindowSize(window, &w, &h) || w <= 0 || h <= 0) return false;
        // Use queued coordinates and edges. SDL_GetMouseState may already be past a fast click.
        float wheel = 0.f;
        if (event->type == SDL_EVENT_MOUSE_MOTION) {
            x = event->motion.x;
            y = event->motion.y;
            held = event->motion.state;
        } else if (event->type == SDL_EVENT_MOUSE_WHEEL) {
            x = event->wheel.mouse_x;
            y = event->wheel.mouse_y;
            wheel = event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event->wheel.y : event->wheel.y;
        } else {
            x = event->button.x;
            y = event->button.y;
            if (event->button.button != SDL_BUTTON_LEFT && event->button.button != SDL_BUTTON_RIGHT)
                return false;
            const SDL_MouseButtonFlags bit = SDL_BUTTON_MASK(event->button.button);
            if (event->button.down) held |= bit;
            else held &= ~bit;
        }
        const int buttons = (held & SDL_BUTTON_LMASK ? PS4_GAME_MOUSE_LEFT : 0) |
                            (held & SDL_BUTTON_RMASK ? PS4_GAME_MOUSE_RIGHT : 0);
        if (ps4_settings_menu_is_open())
            ps4_settings_menu_handle_mouse(x / w, y / h, buttons, wheel);
        else
            ps4_game_mouse_host_event(x / w, y / h, w, h, buttons, -wheel);
        return true;
    }
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        held = 0;
        ps4_game_mouse_leave();
        ps4_settings_menu_handle_mouse(-1.f, -1.f, 0, 0.f);
        return false;
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
        note_fullscreen(event->type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN);
        return false;
    default:
        return false;
    }
}

int linux_host_run(int argc, char **argv, int (*guest_main)(int, char **)) {
    saved_argv = argv;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) goto fail;
    if (!getenv("PS4GPU_HEADLESS")) {
        atomic_store(&max_height, fitting_height());
        Ps4Config *cfg = ps4_config_get();
        ps4_config_lock();
        const int fullscreen = cfg->effective.fullscreen, requested = cfg->effective.window_height;
        ps4_config_unlock();
        int h = requested > 0 ? requested : height;
        if (atomic_load(&max_height) > 0 && h > atomic_load(&max_height)) h = atomic_load(&max_height);
        window = SDL_CreateWindow("Persona Dancing Recomp", h * 16 / 9, h,
                                  SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                      (fullscreen ? SDL_WINDOW_FULLSCREEN : 0));
        if (!window || !SDL_GetWindowSizeInPixels(window, &width, &height) ||
            ps4gpu_linux_prepare_window(window) != 0) goto fail;
        atomic_store(&max_height, fitting_height());
    }
    fprintf(stderr, "[linux] SDL3 %s, drawable %dx%d\n", SDL_GetCurrentVideoDriver(), width, height);
    Guest guest = {argc, argv, guest_main, 1};
    pthread_t thread;
    if (pthread_create(&thread, NULL, start_guest, &guest)) {
        fprintf(stderr, "[linux] Cannot start guest thread\n");
        SDL_Quit();
        return 1;
    }
    while (!atomic_load(&done)) {
        SDL_Event event;
        // Text input only while the menu is open, so typing never reaches an input method otherwise.
        const bool open = ps4_settings_menu_is_open();
        if (window && open != text_input) {
            text_input = open;
            if (open) {
                ps4_game_mouse_leave();
                SDL_StartTextInput(window);
            }
            else SDL_StopTextInput(window);
        }
        if (!SDL_WaitEventTimeout(&event, 10)) continue;
        if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            fprintf(stderr, "[linux] Window closed\n");
            linux_host_quit();
        }
        if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED && event.window.data1 > 0 && event.window.data2 > 0)
            ps4gpu_set_surface_size(event.window.data1, event.window.data2);
        if (event.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED) atomic_store(&max_height, fitting_height());
        if (!menu_event(&event)) linux_pad_event(&event);
    }
    pthread_join(thread, NULL);
    linux_pad_shutdown();
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
    return guest.result;
fail:
    fprintf(stderr, "[linux] Cannot initialize window: %s\n", SDL_GetError());
    SDL_Quit();
    return 1;
}

uint32_t ps4_scanout_dump_every(void) {
    const char *dir = getenv("PS4_SCANOUT_DUMP_DIR");
    const char *step = getenv("PS4_SCANOUT_DUMP_EVERY");
    return dir && *dir ? (step ? strtoul(step, NULL, 10) : 60) : 0;
}

int ps4_scanout_dump_write(const uint8_t *bgra, int w, int h, uint64_t n) {
    char path[4096];
    const char *dir = getenv("PS4_SCANOUT_DUMP_DIR");
    if (!dir || snprintf(path, sizeof(path), "%s/frame-%08llu.bmp", dir, (unsigned long long)n) >= sizeof(path))
        return -1;
    SDL_Surface *surface = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_BGRA32, (void *)bgra, w * 4);
    if (!surface) return -1;
    bool ok = SDL_SaveBMP(surface, path);
    SDL_DestroySurface(surface);
    return ok ? 0 : -1;
}
