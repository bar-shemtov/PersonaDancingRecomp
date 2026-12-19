// SPDX-License-Identifier: GPL-2.0-only
#ifndef PDR_LINUX_HOST_H
#define PDR_LINUX_HOST_H
#include "ps4gpu.h"

int linux_host_run(int argc, char **argv, int (*guest_main)(int, char **));
void linux_gpu_surface(Ps4GpuConfig *cfg);
int linux_audio_open(void (*mixer)(float *out, uint32_t frames), uint32_t rate);
int linux_audio_pause(void);
int linux_audio_resume(void);
/* Settings menu host (settings_menu.c). Any thread. */
void linux_host_window_mode(int fullscreen, int window_height);
int linux_host_window_max_height(void);
_Noreturn void linux_host_quit(void);
void linux_host_restart(void);
#endif
