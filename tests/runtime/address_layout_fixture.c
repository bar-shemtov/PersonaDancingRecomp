// Fixture for core/ps4_address_layout.c (guest address-space layouts, development budget) and
// ps4_p3d_gpu_pool_override (kernel/memory/ps4_direct_mem.c), decision 0008. No game data: the GPU
// pool image is synthesized from the documented instruction form (lea reg, [rip + disp32]).
#include "ps4_address_layout.h"
#include "ps4_direct_mem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

// ps4_direct_mem.c links against the runtime's VM allocator; none of these run here.
uint64_t recomp_vm_alloc_named_aligned(GuestContext *ctx, size_t size, size_t align, int prot, int flags,
                                       const char *name) {
    (void)ctx, (void)size, (void)align, (void)prot, (void)flags, (void)name;
    abort();
}
uint64_t recomp_vm_alloc_fixed(GuestContext *ctx, uint64_t addr, size_t size, int prot, int flags,
                               const char *name) {
    (void)ctx, (void)addr, (void)size, (void)prot, (void)flags, (void)name;
    abort();
}
GuestVMExtent *recomp_vm_find(GuestContext *ctx, uint64_t addr) {
    (void)ctx, (void)addr;
    abort();
}

#define MiB (1ULL << 20)
#define GiB (1ULL << 30)

static int failures;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
            ++failures;                                                                \
        }                                                                              \
    } while (0)

// Runs `body` in a child with `budget` as PS4_ADDRESS_BUDGET_GIB (NULL: unset); returns the exit status.
static int in_child(const char *budget, int (*body)(void)) {
    fflush(stdout);
    fflush(stderr);
    const pid_t pid = fork();
    if (pid == 0) {
        if (budget) setenv("PS4_ADDRESS_BUDGET_GIB", budget, 1);
        else unsetenv("PS4_ADDRESS_BUDGET_GIB");
        unsetenv("PS4_RECOMP_MEM");
        unsetenv("PS4_DIRECT_MEM_SIZE");
        unsetenv("PS4_GPU_POOL_SIZE");
        _exit(body());
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static char g_budget[64];
// Budget = address space in use now + extra GiB (and an optional largest run).
static const char *budget_plus(double extra, double run) {
    const double now = (double)ps4_address_space_in_use() / GiB;
    if (run > 0) snprintf(g_budget, sizeof(g_budget), "%.3f,%.3f", now + extra, run);
    else snprintf(g_budget, sizeof(g_budget), "%.3f", now + extra);
    return g_budget;
}

static int body_in_use_counts_reservations(void) {
    const uint64_t before = ps4_address_space_in_use();
    void *p = mmap(NULL, GiB, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (p == MAP_FAILED) return 10;
    const uint64_t after = ps4_address_space_in_use();
    munmap(p, GiB);
    return after >= before + GiB && after < before + GiB + 64 * MiB ? 0 : 11;
}

static int body_no_budget(void) {
    if (ps4_address_budget(NULL) != 0) return 10;
    const Ps4AddressLayout small = {"small", 64 * MiB, 32 * MiB, 0, 64 * MiB};
    if (!ps4_address_layout_fits(&small)) return 11;
    ps4_address_budget_check("nothing", 1ULL << 40); // no budget: no effect
    // The 16 GiB layout fits a macOS process; it is chosen and its sizes exported.
    const Ps4AddressLayout *chosen = ps4_address_layout_choose(NULL, 0);
    if (!chosen || strcmp(chosen->name, "16G") != 0) return 12;
    if (strcmp(getenv("PS4_RECOMP_MEM"), "16384M") || strcmp(getenv("PS4_DIRECT_MEM_SIZE"), "5248M") ||
        getenv("PS4_GPU_POOL_SIZE"))
        return 13;
    return 0;
}

static int body_budget_small_layout_only(void) {
    uint64_t run = 0;
    const uint64_t total = ps4_address_budget(&run);
    if (!total || run != total) return 10;
    const Ps4AddressLayout fits = {"fits", 128 * MiB, 64 * MiB, 0, 128 * MiB};
    const Ps4AddressLayout too_big = {"too big", GiB, 64 * MiB, 0, 0};
    if (!ps4_address_layout_fits(&fits)) return 11;
    if (ps4_address_layout_fits(&too_big)) return 12;
    ps4_address_budget_check("a small range", 64 * MiB); // inside: returns
    return 0;
}

static int body_budget_largest_run(void) {
    const Ps4AddressLayout window_over_run = {"run", 512 * MiB, 64 * MiB, 0, 0};
    return ps4_address_layout_fits(&window_over_run) ? 10 : 0;
}

static int body_budget_check_exceeded(void) {
    ps4_address_budget_check("the test reservation", GiB + GiB / 2); // within the run, over the total
    return 0; // not reached
}

static int body_budget_check_run(void) {
    ps4_address_budget_check("the test reservation", 512 * MiB);
    return 0; // not reached
}

// Compact chosen when the budget excludes 2 x 8 GiB but holds 2 x 2112 MiB + 1536 MiB.
static int body_choose_compact(void) {
    char facts[256];
    const Ps4AddressLayout *chosen = ps4_address_layout_choose(facts, sizeof(facts));
    if (!chosen || strcmp(chosen->name, "compact") != 0) return 10;
    if (strcmp(getenv("PS4_RECOMP_MEM"), "2112M") || strcmp(getenv("PS4_DIRECT_MEM_SIZE"), "1857M") ||
        !getenv("PS4_GPU_POOL_SIZE") || strcmp(getenv("PS4_GPU_POOL_SIZE"), "1536M"))
        return 11;
    if (!strstr(facts, "2 x 16.00 GiB: does not fit") || !strstr(facts, "2 x 2.06 GiB + headroom: fits")) return 12;
    return 0;
}

static int body_choose_none(void) {
    return ps4_address_layout_choose(NULL, 0) == NULL && !getenv("PS4_RECOMP_MEM") ? 0 : 10;
}

static int body_preset_kept(void) {
    setenv("PS4_DIRECT_MEM_SIZE", "4096M", 1);
    const Ps4AddressLayout *chosen = ps4_address_layout_choose(NULL, 0);
    return chosen && !strcmp(getenv("PS4_DIRECT_MEM_SIZE"), "4096M") ? 0 : 10;
}

static int body_budget_parse(void) {
    (void)ps4_address_budget(NULL);
    return 0;
}

// --- GPU pool override -------------------------------------------------------------------------

enum { kImageSize = 0x651000 };

static void put_lea(uint8_t *image, uint64_t at, uint8_t modrm, uint64_t target) {
    const int32_t disp = (int32_t)(target - (at + 7));
    image[at] = 0x48;
    image[at + 1] = 0x8d;
    image[at + 2] = modrm;
    memcpy(image + at + 3, &disp, sizeof(disp));
}

static uint8_t *make_image(void) {
    uint8_t *image = calloc(1, kImageSize);
    put_lea(image, 0x2824cc, 0x05, 0x650de0);
    put_lea(image, 0x2824d3, 0x0d, 0x650dd8);
    put_lea(image, 0x2824e2, 0x05, 0x650dd8);
    put_lea(image, 0x297242, 0x0d, 0x650dd8);
    const uint64_t base = 2048 * MiB, neo = 2560 * MiB;
    memcpy(image + 0x650dd8, &base, 8);
    memcpy(image + 0x650de0, &neo, 8);
    return image;
}

static uint64_t u64_at(const uint8_t *image, uint64_t at) {
    uint64_t v;
    memcpy(&v, image + at, 8);
    return v;
}

static void check_override(void) {
    uint8_t *image = make_image();
    unsetenv("PS4_GPU_POOL_SIZE");
    CHECK(ps4_p3d_gpu_pool_override(image, kImageSize) == 0);
    CHECK(u64_at(image, 0x650dd8) == 2048 * MiB && u64_at(image, 0x650de0) == 2560 * MiB);

    setenv("PS4_GPU_POOL_SIZE", "1536M", 1);
    CHECK(ps4_p3d_gpu_pool_override(image, kImageSize) == 0);
    CHECK(u64_at(image, 0x650dd8) == 1536 * MiB && u64_at(image, 0x650de0) == 1536 * MiB);
    free(image);

    image = make_image();
    setenv("PS4_GPU_POOL_SIZE", "0x60000000", 1); // 1536 MiB in bytes
    CHECK(ps4_p3d_gpu_pool_override(image, kImageSize) == 0 && u64_at(image, 0x650dd8) == 1536 * MiB);
    free(image);
    image = make_image();
    setenv("PS4_GPU_POOL_SIZE", "2G", 1); // the game's own value: accepted, unchanged
    CHECK(ps4_p3d_gpu_pool_override(image, kImageSize) == 0 && u64_at(image, 0x650dd8) == 2048 * MiB &&
          u64_at(image, 0x650de0) == 2048 * MiB);
    free(image);

    static const char *const bad_values[] = {"1537M", "4096M", "2050M", "1534M", "1280M", "abc", "1536X", "1536MB", "-2G", ""};
    for (size_t i = 0; i < sizeof(bad_values) / sizeof(bad_values[0]); ++i) {
        image = make_image();
        setenv("PS4_GPU_POOL_SIZE", bad_values[i], 1);
        const int rc = ps4_p3d_gpu_pool_override(image, kImageSize);
        // An empty value means unset (0); every other one is rejected without a change.
        CHECK(rc == (bad_values[i][0] ? -1 : 0));
        CHECK(u64_at(image, 0x650dd8) == 2048 * MiB);
        free(image);
    }

    // Another executable: a moved LEA target, a different value, a short image, no image.
    setenv("PS4_GPU_POOL_SIZE", "1536M", 1);
    image = make_image();
    put_lea(image, 0x297242, 0x0d, 0x650de8);
    CHECK(ps4_p3d_gpu_pool_override(image, kImageSize) == -1 && u64_at(image, 0x650dd8) == 2048 * MiB);
    free(image);
    image = make_image();
    image[0x2824e2] = 0x90;
    CHECK(ps4_p3d_gpu_pool_override(image, kImageSize) == -1);
    free(image);
    image = make_image();
    const uint64_t other = 1024 * MiB;
    memcpy(image + 0x650dd8, &other, 8);
    CHECK(ps4_p3d_gpu_pool_override(image, kImageSize) == -1 && u64_at(image, 0x650dd8) == 1024 * MiB);
    CHECK(ps4_p3d_gpu_pool_override(image, 0x650000) == -1);
    CHECK(ps4_p3d_gpu_pool_override(NULL, 0) == -1);
    free(image);
    unsetenv("PS4_GPU_POOL_SIZE");
}

int main(void) {
    CHECK(in_child(NULL, body_in_use_counts_reservations) == 0);
    CHECK(in_child(NULL, body_no_budget) == 0);
    CHECK(in_child(budget_plus(1.0, 0), body_budget_small_layout_only) == 0);
    CHECK(in_child(budget_plus(4.0, 0.25), body_budget_largest_run) == 0);
    CHECK(in_child(budget_plus(1.0, 0), body_budget_check_exceeded) == 3);
    CHECK(in_child(budget_plus(4.0, 0.25), body_budget_check_run) == 3);
    // 2 x 2112 MiB + 1536 MiB = 5.6 GiB fits 6.5 GiB; 2 x 8 GiB does not.
    CHECK(in_child(budget_plus(6.5, 5.375), body_choose_compact) == 0);
    CHECK(in_child(budget_plus(5.0, 0), body_choose_none) == 0);
    CHECK(in_child(budget_plus(6.5, 0), body_preset_kept) == 0);
    static const char *const bad_budgets[] = {"abc", "4,8", "0", "-1", "7.25,", "7.25,x", "2000"};
    for (size_t i = 0; i < sizeof(bad_budgets) / sizeof(bad_budgets[0]); ++i)
        CHECK(in_child(bad_budgets[i], body_budget_parse) == 2);
    CHECK(in_child("7.25,5.375", body_budget_parse) == 0);
    check_override();
    if (failures) {
        printf("FAIL address layout fixture: %d failure(s)\n", failures);
        return 1;
    }
    printf("PASS address layout fixture\n");
    return 0;
}
