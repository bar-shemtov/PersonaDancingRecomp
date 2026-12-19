// Force-included by the Linux AppImage build (tools/package_linux_app.py), which compiles on
// glibc 2.28 with kernel 4.18 headers so the result runs on older distributions.
#pragma once

#ifdef __linux__
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

// glibc added the gettid() wrapper in 2.30.
#if !defined(__GLIBC__) || __GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 30)
#else
static inline pid_t gettid(void) {
    return (pid_t)syscall(SYS_gettid);
}
#endif

// Kernel ABI value from linux/userfaultfd.h (5.11). Older kernels reject the flag with EINVAL;
// shadPS4's page manager then falls back to its signal-based implementation.
#ifndef UFFD_USER_MODE_ONLY
#define UFFD_USER_MODE_ONLY 1
#endif
#endif
