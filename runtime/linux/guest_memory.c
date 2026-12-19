// SPDX-License-Identifier: GPL-2.0-only
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "guest_memory.h"

#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>

// Leave a guard before, between and after the views, plus room to align the first one.
static size_t reservation_size(size_t size) {
    return 2 * size + 4 * GUEST_PAGE_SIZE;
}

int linux_guest_create(LinuxGuestMemory *window, size_t size) {
    if (!window || window->reservation || !size || size % GUEST_PAGE_SIZE ||
        size > (PTRDIFF_MAX - 4 * GUEST_PAGE_SIZE) / 2) {
        errno = EINVAL;
        return -1;
    }
    long page = sysconf(_SC_PAGESIZE);
    if (page <= 0 || GUEST_PAGE_SIZE % page) {
        errno = ENOTSUP;
        return -1;
    }

    int fd = memfd_create("ps4-guest", MFD_CLOEXEC);
    if (fd < 0) return -1;
    size_t total = reservation_size(size);
    void *base = MAP_FAILED;
    if (ftruncate(fd, (off_t)size)) goto fail;
    base = mmap(NULL, total, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) goto fail;

    uintptr_t first = (uintptr_t)base + GUEST_PAGE_SIZE;
    uint8_t *cpu = (uint8_t *)((first + GUEST_PAGE_SIZE - 1) & ~(uintptr_t)(GUEST_PAGE_SIZE - 1));
    uint8_t *backing = cpu + size + GUEST_PAGE_SIZE;
    // MAP_FIXED replaces only our own PROT_NONE reservation. Keep the file sparse.
    int flags = MAP_SHARED | MAP_FIXED;
    int rw = PROT_READ | PROT_WRITE;
    if (mmap(cpu, size, rw, flags, fd, 0) == MAP_FAILED ||
        mmap(backing, size, rw, flags, fd, 0) == MAP_FAILED) goto fail;

    close(fd);
    *window = (LinuxGuestMemory){cpu, backing, size, base};
    return 0;

fail: {
    int saved = errno;
    if (base != MAP_FAILED) munmap(base, total);
    close(fd);
    errno = saved;
    return -1;
}
}

int linux_guest_destroy(LinuxGuestMemory *window) {
    if (!window || !window->reservation) {
        errno = EINVAL;
        return -1;
    }
    if (munmap(window->reservation, reservation_size(window->size))) return -1;
    *window = (LinuxGuestMemory){0};
    return 0;
}

static bool valid_range(const LinuxGuestMemory *window, uint64_t offset, size_t length) {
    return window && window->reservation && length && offset < window->size && length <= window->size - offset;
}

int linux_guest_set_writable(const LinuxGuestMemory *window, uint64_t offset, size_t length, bool writable) {
    if (!valid_range(window, offset, length)) {
        errno = EINVAL;
        return -1;
    }
    size_t mask = GUEST_PAGE_SIZE - 1;
    size_t start = offset & ~mask;
    size_t end = (offset + length + mask) & ~mask;
    return mprotect(window->cpu + start, end - start, writable ? PROT_READ | PROT_WRITE : PROT_READ);
}

int linux_guest_discard(const LinuxGuestMemory *window, uint64_t offset, size_t length) {
    long page = sysconf(_SC_PAGESIZE);
    if (!valid_range(window, offset, length) || page <= 0 || offset % page || length % page) {
        errno = EINVAL;
        return -1;
    }
    // MADV_DONTNEED can reload the old contents of a shared mapping. Punch a hole
    // via the writable alias so that reusing a guest allocation reads as zero.
    return madvise(window->backing + offset, length, MADV_REMOVE);
}
