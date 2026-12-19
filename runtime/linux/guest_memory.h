// SPDX-License-Identifier: GPL-2.0-only
#ifndef PDR_LINUX_GUEST_MEMORY_H
#define PDR_LINUX_GUEST_MEMORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GUEST_PAGE_SIZE 16384u

// One owner per process window. Both pointers are host addresses of guest offset 0.
// Protect the CPU mapping for write tracking. GPU writes use the same pages via backing.
typedef struct {
    uint8_t *cpu;
    uint8_t *backing;
    size_t size;
    void *reservation;
} LinuxGuestMemory;

// Start with a zero-initialized window. Functions return 0 or -1 with errno set.
int linux_guest_create(LinuxGuestMemory *window, size_t size);
int linux_guest_destroy(LinuxGuestMemory *window);
// Protect all guest pages touched by a nonempty byte range.
int linux_guest_set_writable(const LinuxGuestMemory *window, uint64_t offset, size_t length, bool writable);
// Release whole host pages through both views. CPU permissions stay unchanged.
int linux_guest_discard(const LinuxGuestMemory *window, uint64_t offset, size_t length);

#endif
