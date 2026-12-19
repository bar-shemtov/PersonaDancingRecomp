// SPDX-License-Identifier: GPL-2.0-only
// SDL3 playback device for the AudioOut mixer (48 kHz interleaved stereo float).
// SDL calls feed() on its audio thread; the mixer is lock-free for that caller.
#include <SDL3/SDL.h>
#include <stdio.h>

#include "linux_host.h"

enum { CHUNK = 1024, FRAME_BYTES = 2 * sizeof(float) };

static SDL_AudioStream *stream;
static void (*render)(float *out, uint32_t frames);

static void SDLCALL feed(void *user, SDL_AudioStream *out, int additional, int total) {
    (void)user;
    (void)total;
    static float buffer[CHUNK * 2];
    for (int frames = (additional + FRAME_BYTES - 1) / FRAME_BYTES; frames > 0; frames -= CHUNK) {
        int n = frames < CHUNK ? frames : CHUNK;
        render(buffer, (uint32_t)n);
        if (!SDL_PutAudioStreamData(out, buffer, n * FRAME_BYTES)) {
            fprintf(stderr, "[audio] SDL_PutAudioStreamData: %s\n", SDL_GetError());
            return;
        }
    }
}

int linux_audio_open(void (*mixer)(float *out, uint32_t frames), uint32_t rate) {
    if (stream || !mixer) return -1;
    const SDL_AudioSpec spec = {SDL_AUDIO_F32, 2, (int)rate};
    render = mixer;
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, NULL);
    if (!stream || !SDL_ResumeAudioStreamDevice(stream)) {
        fprintf(stderr, "[audio] no SDL playback device: %s\n", SDL_GetError());
        if (stream) SDL_DestroyAudioStream(stream);
        stream = NULL;
        return -1;
    }
    SDL_AudioSpec device;
    int frames = 0;
    if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &device, &frames))
        fprintf(stderr, "[audio] SDL %s: device %d Hz, %d ch, %d-frame buffer\n",
                SDL_GetCurrentAudioDriver(), device.freq, device.channels, frames);
    return 0;
}

// SDL does not call feed() again once the pause returns.
int linux_audio_pause(void) {
    return stream && SDL_PauseAudioStreamDevice(stream) ? 0 : -1;
}

int linux_audio_resume(void) {
    return stream && SDL_ResumeAudioStreamDevice(stream) ? 0 : -1;
}
