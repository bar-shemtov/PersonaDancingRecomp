// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include "guest_memory.h"

#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static void *expected_fault;

static void check_fault(int sig, siginfo_t *info, void *context) {
    (void)context;
    _exit(sig == SIGSEGV && info->si_code == SEGV_ACCERR && info->si_addr == expected_fault ? 0 : 2);
}

static void expect_protected(void *address, bool write) {
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        expected_fault = address;
        struct sigaction sa = {.sa_sigaction = check_fault, .sa_flags = SA_SIGINFO};
        sigemptyset(&sa.sa_mask);
        if (sigaction(SIGSEGV, &sa, NULL)) _exit(3);
        if (write) *(volatile uint8_t *)address = 1;
        else (void)*(volatile uint8_t *)address;
        _exit(1);
    }
    int status;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void check_span(LinuxGuestMemory *m, size_t boundary, size_t first, size_t last) {
    const size_t page = GUEST_PAGE_SIZE;
    uint8_t expected[4 * GUEST_PAGE_SIZE];
    memset(expected, 0x5a, sizeof(expected));
    memcpy(m->cpu, expected, sizeof(expected));
    assert(!memcmp(m->backing, expected, sizeof(expected)));
    assert(!linux_guest_set_writable(m, boundary - 2, 4, false));
    expect_protected(m->cpu + first, true);
    expect_protected(m->cpu + last + page - 1, true);
    // Both adjacent guest pages must still be writable.
    expected[first - 1] = m->cpu[first - 1] = 9;
    expected[last + page] = m->cpu[last + page] = 8;
    memset(m->backing + boundary - 2, 0x71, 4);
    memset(expected + boundary - 2, 0x71, 4);
    assert(!memcmp(m->cpu, expected, sizeof(expected)));
    assert(!memcmp(m->backing, expected, sizeof(expected)));
    assert(!linux_guest_set_writable(m, boundary - 2, 4, true));
    m->cpu[boundary] = 0x11;
    assert(m->backing[boundary] == 0x11);
    printf("PASS offset %zu spans guest pages %zu..%zu, neighbors writable\n",
           boundary - 2, first / page, last / page);
}

int main(void) {
    const size_t page = GUEST_PAGE_SIZE;
    const size_t size = 4 * page;
    const size_t host = (size_t)sysconf(_SC_PAGESIZE);
    LinuxGuestMemory m = {0};
    assert(linux_guest_create(&m, 0) < 0);
    assert(linux_guest_create(&m, size - 1) < 0);
    assert(linux_guest_create(&m, SIZE_MAX - page + 1) < 0);
    assert(!linux_guest_create(&m, size));
    assert(linux_guest_create(&m, size) < 0);
    assert(!((uintptr_t)m.cpu % page) && !((uintptr_t)m.backing % page));
    assert(linux_guest_set_writable(&m, size, 1, false) < 0);
    assert(linux_guest_set_writable(&m, size - 1, 2, false) < 0);
    assert(linux_guest_set_writable(&m, UINT64_MAX, 2, false) < 0);
    assert(linux_guest_set_writable(&m, 1, SIZE_MAX, false) < 0);
    assert(linux_guest_set_writable(&m, 1, 0, false) < 0);
    expect_protected(m.cpu - 1, false);
    expect_protected(m.cpu + size, true);
    expect_protected(m.backing - 1, true);
    expect_protected(m.backing + size, false);
    check_span(&m, 2 * page, page, 2 * page);
    if (host < page) check_span(&m, page + host, page, page);

    memset(m.cpu, 0x7f, size);
    assert(!linux_guest_set_writable(&m, page, page, false));
    assert(linux_guest_discard(&m, page - 1, host) < 0);
    assert(linux_guest_discard(&m, page, host - 1) < 0);
    assert(linux_guest_discard(&m, size, host) < 0);
    assert(!linux_guest_discard(&m, page, host));
    expect_protected(m.cpu + page, true);
    for (size_t i = 0; i < size; ++i) {
        uint8_t expected = (i >= page && i < page + host) ? 0 : 0x7f;
        assert(m.cpu[i] == expected && m.backing[i] == expected);
    }
    m.backing[page] = 42;
    assert(m.cpu[page] == 42);
    uintptr_t cpu = (uintptr_t)m.cpu, backing = (uintptr_t)m.backing;
    assert(!linux_guest_destroy(&m));
    assert(!m.cpu && !m.backing && !m.reservation && !m.size);
    unsigned char state;
    assert(mincore((void *)cpu, host, &state) == -1 && errno == ENOMEM);
    assert(mincore((void *)backing, host, &state) == -1 && errno == ENOMEM);
    assert(linux_guest_discard(&m, 0, host) < 0);
    puts("PASS guard faults, range checks, discard, reuse and teardown");

    const size_t full = UINT64_C(0x8000000000);
    assert(!linux_guest_create(&m, full));
    m.cpu[0] = 1;
    m.backing[full - 1] = 2;
    assert(m.backing[0] == 1 && m.cpu[full - 1] == 2);
    assert(!mincore(m.cpu + full / 2, host, &state) && !(state & 1));
    assert(!linux_guest_destroy(&m));
    puts("PASS sparse 512 GiB guest window, both endpoints visible and midpoint nonresident");
}
