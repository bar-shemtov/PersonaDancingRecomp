// SPDX-License-Identifier: GPL-2.0-only
#include "linux_host.h"
#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

void linux_pad_event(const SDL_Event *event);
void linux_pad_shutdown(void);

static SDL_Window *window;
static int width = 1280, height = 720;
static atomic_bool done;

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

int linux_host_run(int argc, char **argv, int (*guest_main)(int, char **)) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) goto fail;
    if (!getenv("PS4GPU_HEADLESS")) {
        window = SDL_CreateWindow("Persona Dancing Recomp", width, height,
                                  SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!window || !SDL_GetWindowSizeInPixels(window, &width, &height) ||
            ps4gpu_linux_prepare_window(window) != 0) goto fail;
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
        if (!SDL_WaitEventTimeout(&event, 10)) continue;
        if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            // No guest stop protocol yet. Never tear down memory under a running guest.
            fprintf(stderr, "[linux] Window closed, terminating guest process\n");
            _Exit(0);
        }
        if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED && event.window.data1 > 0 && event.window.data2 > 0)
            ps4gpu_set_surface_size(event.window.data1, event.window.data2);
        linux_pad_event(&event);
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
