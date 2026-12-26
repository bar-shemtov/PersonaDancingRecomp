// SPDX-License-Identifier: GPL-2.0-or-later
// Drives the AppContent addcont shims through guest-addressed structures against
// synthetic add-on folders built by tests/runtime/appcontent_test.py.
// Usage: appcontent_fixture <work-dir> <env|noenv|badenv>
#include "ps4_app_content.h"
#include "ps4_vfs.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

recomp_fn_t **g_dispatch_l1[DISPATCH_LEVEL_SIZE];
_Thread_local GuestContext *g_current_ctx;

enum {
    INIT = 0x1000, BOOT = 0x1100, LABEL = 0x1200, INFO = 0x1300, MP = 0x1400,
    HIT = 0x1500, LIST = 0x2000, MEM_SIZE = 0x100000, STACK = 0x80000,
};
#define LIST_SLOTS 16

static GuestContext ctx;
static int g_fail = 0;
static char g_work[1024];

#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            g_fail++;                                     \
            printf("FAIL " __VA_ARGS__);                  \
            printf("\n");                                 \
        }                                                 \
    } while (0)

// Labels used by appcontent_test.py (16 characters each).
#define LBL_ENV "ENVDLCTEST000001"
#define LBL_DUP "DUPDLCTEST000002"
#define LBL_TOP "ENVDLCTEST000004"
#define LBL_DEF "DEFDLCTEST000003"
#define LBL_TTL "TTLDLCTEST000010"
#define LBL_NONAC "NONACDLCTEST0005"
#define LBL_MALF "MALFDLCTEST00006"
#define LBL_BAD "BADDLC TEST00007"
#define LBL_MISSING "NOPEDLCTEST00009"

static int32_t call(void (*shim)(GuestContext *), uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) {
    ctx.rsp = STACK;
    ctx.rdi = a; ctx.rsi = b; ctx.rdx = c; ctx.rcx = d; ctx.r8 = e;
    ctx.rax = 0xdead;
    shim(&ctx);
    assert(ctx.rsp == STACK + 8);
    return (int32_t)ctx.rax;
}

static void put_label(uint64_t guest, const char *label) {
    OrbisNpUnifiedEntitlementLabel *l = (OrbisNpUnifiedEntitlementLabel *)(ctx.mem_base + guest);
    memset(l, 0, sizeof(*l));
    strncpy(l->data, label, sizeof(l->data) - 1);
}

static int32_t get_info(const char *label, OrbisAppContentAddcontInfo *out) {
    put_label(LABEL, label);
    memset(ctx.mem_base + INFO, 0, sizeof(OrbisAppContentAddcontInfo));
    int32_t rc = call(shim_sceAppContentGetAddcontInfo, 0, LABEL, INFO, 0, 0);
    if (out) memcpy(out, ctx.mem_base + INFO, sizeof(*out));
    return rc;
}

static int32_t mount(const char *label, char *mount_out) {
    put_label(LABEL, label);
    memset(ctx.mem_base + MP, 0, sizeof(OrbisAppContentMountPoint));
    int32_t rc = call(shim_sceAppContentAddcontMount, 0, LABEL, MP, 0, 0);
    if (mount_out) memcpy(mount_out, ctx.mem_base + MP, sizeof(OrbisAppContentMountPoint));
    return rc;
}

static int read_file(const char *path, char *buf, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = '\0';
    return (int)n;
}

static int resolve_contents_match(const char *mp, const char *expected_host_dir) {
    char guest[256], host[1024], want[1100];
    snprintf(guest, sizeof(guest), "%s/sce_sys/param.sfo", mp);
    if (ps4_vfs_resolve(guest, host, sizeof(host)) != 0) return 0;
    snprintf(want, sizeof(want), "%s/sce_sys/param.sfo", expected_host_dir);
    // Compare file identity: the default ../addcont path contains "/../" in its string.
    struct stat a, b;
    if (stat(host, &a) != 0 || stat(want, &b) != 0 || a.st_ino != b.st_ino || a.st_dev != b.st_dev) {
        printf("  resolve %s -> %s (want %s)\n", guest, host, want);
        return 0;
    }
    return 1;
}

// Readdir order is filesystem-defined, so the list is checked as a set. The list
// position of each label is the index used by /addcont<N>.
static OrbisAppContentAddcontInfo g_list[LIST_SLOTS];
static uint32_t g_list_count = 0;

static void check_list(const char *mode, uint32_t expected_count, const char **expected_labels) {
    OrbisAppContentAddcontInfo *list = (OrbisAppContentAddcontInfo *)(ctx.mem_base + LIST);
    memset(list, 0, sizeof(*list) * LIST_SLOTS);
    int32_t rc = call(shim_sceAppContentGetAddcontInfoList, 0, LIST, LIST_SLOTS, HIT, 0);
    uint32_t hit = *(uint32_t *)(ctx.mem_base + HIT);
    CHECK(rc == 0, "%s list rc=0x%x", mode, (unsigned)rc);
    CHECK(hit == expected_count, "%s list hit=%u want %u", mode, hit, expected_count);
    g_list_count = hit < LIST_SLOTS ? hit : LIST_SLOTS;
    memcpy(g_list, list, sizeof(*list) * g_list_count);
    for (uint32_t i = 0; i < g_list_count; i++) {
        CHECK(list[i].status == ORBIS_APP_CONTENT_ADDCONT_DOWNLOAD_STATUS_INSTALLED,
              "%s list[%u]=%.16s status=%u", mode, i, list[i].entitlement_label.data, (unsigned)list[i].status);
        int found = 0;
        for (uint32_t j = 0; j < expected_count; j++) {
            if (strncmp(list[i].entitlement_label.data, expected_labels[j], 16) == 0) found++;
        }
        CHECK(found == 1, "%s unexpected or duplicate list entry %.16s", mode, list[i].entitlement_label.data);
    }
    // list_num == 0 reports the count only.
    rc = call(shim_sceAppContentGetAddcontInfoList, 0, 0, 0, HIT, 0);
    uint32_t count_only = *(uint32_t *)(ctx.mem_base + HIT);
    CHECK(rc == 0 && count_only == expected_count, "%s count-only rc=%d hit=%u", mode, rc, count_only);
}

static int list_index(const char *label) {
    for (uint32_t i = 0; i < g_list_count; i++) {
        if (strncmp(g_list[i].entitlement_label.data, label, 16) == 0) return (int)i;
    }
    return -1;
}

static void expect_mount_index(const char *mode, const char *label) {
    char want[16];
    int idx = list_index(label);
    snprintf(want, sizeof(want), "/addcont%d", idx);
    char mp[16] = {0};
    int32_t rc = mount(label, mp);
    CHECK(idx >= 0 && rc == 0 && strcmp(mp, want) == 0, "%s mount %s rc=0x%x mp=%s want %s",
          mode, label, (unsigned)rc, mp, want);
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s <work-dir> <env|config|noenv|badenv>\n", argv[0]);
        return 2;
    }
    snprintf(g_work, sizeof(g_work), "%s", argv[1]);
    const char *mode = argv[2];
    char app[1100];
    snprintf(app, sizeof(app), "%s/app", g_work);

    ctx.mem_base = calloc(1, MEM_SIZE);
    ctx.mem_size = MEM_SIZE;
    assert(ctx.mem_base);

    ps4_vfs_init(app);

    memset(ctx.mem_base + BOOT, 0xee, sizeof(OrbisAppContentBootParam));
    int32_t rc = call(shim_sceAppContentInitialize, 0, BOOT, 0, 0, 0);
    CHECK(rc == 0, "%s initialize rc=0x%x", mode, (unsigned)rc);
    OrbisAppContentBootParam *boot = (OrbisAppContentBootParam *)(ctx.mem_base + BOOT);
    CHECK(boot->attr == 0, "%s boot attr=%u", mode, (unsigned)boot->attr);
    rc = call(shim_sceAppContentInitialize, 0, 0, 0, 0, 0);
    CHECK(rc == (int32_t)ORBIS_APP_CONTENT_ERROR_BUSY, "%s second initialize rc=0x%x", mode, (unsigned)rc);

    char env_dir[1100];
    snprintf(env_dir, sizeof(env_dir), "%s/env", g_work);
    char def_dup[1100], title_dir[1100];
    snprintf(def_dup, sizeof(def_dup), "%s/addcont/dupdefault", app);
    snprintf(title_dir, sizeof(title_dir), "%s/addcont/CUSA12636/TTLDLCTEST000010", g_work);

    if (strcmp(mode, "env") == 0 || strcmp(mode, "config") == 0) { // same entries, folder from env or config.toml
        const char *labels[] = {LBL_ENV, LBL_DUP, LBL_TOP, LBL_DEF, LBL_TTL};
        check_list(mode, 5, labels);

        OrbisAppContentAddcontInfo info;
        rc = get_info(LBL_ENV, &info);
        CHECK(rc == 0 && strcmp(info.entitlement_label.data, LBL_ENV) == 0, "%s info ENV rc=0x%x", mode, (unsigned)rc);
        char env_dup[1100], top_dir[1100], env_one[1100];
        snprintf(env_dup, sizeof(env_dup), "%s/DUPDLCTEST000002", env_dir);
        snprintf(top_dir, sizeof(top_dir), "%s/toplevel", env_dir);
        snprintf(env_one, sizeof(env_one), "%s/ENVDLCTEST000001", env_dir);

        // The env folder wins the duplicate label; the default-root copy is skipped.
        char mp[16] = {0};
        expect_mount_index(mode, LBL_DUP);
        mount(LBL_DUP, mp);
        CHECK(resolve_contents_match(mp, env_dup), "%s DUP does not resolve to the env folder", mode);

        // Top-level param.sfo layout (no sce_sys) also mounts.
        expect_mount_index(mode, LBL_TOP);
        mount(LBL_TOP, mp);
        char top_guest[64], top_host[1280], top_want[1280];
        struct stat ta, tb;
        snprintf(top_guest, sizeof(top_guest), "%s/param.sfo", mp);
        snprintf(top_want, sizeof(top_want), "%s/param.sfo", top_dir);
        CHECK(ps4_vfs_resolve(top_guest, top_host, sizeof(top_host)) == 0 &&
                  stat(top_host, &ta) == 0 && stat(top_want, &tb) == 0 && ta.st_ino == tb.st_ino,
              "%s top-level param.sfo layout did not resolve", mode);

        expect_mount_index(mode, LBL_ENV);
        mount(LBL_ENV, mp);
        CHECK(resolve_contents_match(mp, env_one), "%s ENV did not resolve to its folder", mode);
        char host_sfo[1280], guest_sfo[256], sfo_bytes[512];
        snprintf(guest_sfo, sizeof(guest_sfo), "%s/sce_sys/param.sfo", mp);
        ps4_vfs_resolve(guest_sfo, host_sfo, sizeof(host_sfo));
        int n = read_file(host_sfo, sfo_bytes, sizeof(sfo_bytes));
        // The SFO is binary (it starts with a NUL), so search by length, not strstr.
        const char *cid = "UP2611-CUSA12636_00-" LBL_ENV;
        CHECK(n > 0 && memmem(sfo_bytes, (size_t)n, cid, strlen(cid)) != NULL,
              "%s mounted param.sfo unreadable or wrong content (n=%d host=%s)", mode, n, host_sfo);

        // Fail closed: a removed param.sfo blocks the mount.
        char sfo_path[1280], sfo_aside[1280];
        snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", env_one);
        snprintf(sfo_aside, sizeof(sfo_aside), "%s.aside", sfo_path);
        CHECK(rename(sfo_path, sfo_aside) == 0, "rename failed: %s", strerror(errno));
        memset(mp, 0, sizeof(mp));
        rc = mount(LBL_ENV, mp);
        CHECK(rc == (int32_t)ORBIS_APP_CONTENT_ERROR_NOT_FOUND && mp[0] == '\0',
              "%s mount with missing param.sfo rc=0x%x", mode, (unsigned)rc);
        CHECK(rename(sfo_aside, sfo_path) == 0, "restore failed: %s", strerror(errno));
        expect_mount_index(mode, LBL_ENV);

        // Negative paths: malformed, non-ac, bad-label and absent entitlements stay out.
        const char *absent[] = {LBL_NONAC, LBL_MALF, LBL_BAD, LBL_MISSING};
        for (int i = 0; i < 4; i++) {
            rc = get_info(absent[i], NULL);
            CHECK(rc == (int32_t)ORBIS_APP_CONTENT_ERROR_DRM_NO_ENTITLEMENT, "%s info %s rc=0x%x", mode, absent[i], (unsigned)rc);
            memset(mp, 0, sizeof(mp));
            rc = mount(absent[i], mp);
            CHECK(rc == (int32_t)ORBIS_APP_CONTENT_ERROR_NOT_FOUND && mp[0] == '\0', "%s mount %s rc=0x%x mp='%s'", mode, absent[i], (unsigned)rc, mp);
        }
    } else if (strcmp(mode, "noenv") == 0) {
        // Without PS4_ADDCONT_DIR only the default folders are seen.
        const char *labels[] = {LBL_DUP, LBL_DEF, LBL_TTL};
        check_list(mode, 3, labels);
        OrbisAppContentAddcontInfo info;
        rc = get_info(LBL_ENV, &info);
        CHECK(rc == (int32_t)ORBIS_APP_CONTENT_ERROR_DRM_NO_ENTITLEMENT, "%s env label leaked rc=0x%x", mode, (unsigned)rc);
        char mp[16] = {0};
        expect_mount_index(mode, LBL_DUP);
        mount(LBL_DUP, mp);
        CHECK(resolve_contents_match(mp, def_dup), "%s DUP should resolve to the default folder", mode);
        expect_mount_index(mode, LBL_TTL);
        mount(LBL_TTL, mp);
        CHECK(resolve_contents_match(mp, title_dir), "%s title-folder entry did not mount", mode);
    } else if (strcmp(mode, "badenv") == 0) {
        // A missing PS4_ADDCONT_DIR is reported and yields only the default folders.
        const char *labels[] = {LBL_DUP, LBL_DEF, LBL_TTL};
        check_list(mode, 3, labels);
        OrbisAppContentAddcontInfo info;
        rc = get_info(LBL_ENV, &info);
        CHECK(rc == (int32_t)ORBIS_APP_CONTENT_ERROR_DRM_NO_ENTITLEMENT, "%s env label leaked rc=0x%x", mode, (unsigned)rc);
    } else {
        fprintf(stderr, "unknown mode %s\n", mode);
        return 2;
    }

    // Out-of-range guest pointers are parameter errors, not crashes.
    rc = call(shim_sceAppContentGetAddcontInfo, 0, MEM_SIZE + 16, INFO, 0, 0);
    CHECK(rc == (int32_t)ORBIS_APP_CONTENT_ERROR_PARAMETER, "%s out-of-range label rc=0x%x", mode, (unsigned)rc);
    rc = call(shim_sceAppContentAddcontMount, 0, LABEL, 0, 0, 0);
    CHECK(rc == (int32_t)ORBIS_APP_CONTENT_ERROR_PARAMETER, "%s null mount point rc=0x%x", mode, (unsigned)rc);

    // Games mount and unmount add-ons all session long, each at its own prefix: slots must be reused.
    char prefix[64], host[1024];
    int failed = 0;
    for (int i = 0; i < 1000; i++) {
        snprintf(prefix, sizeof(prefix), "/cycle%d", i);
        failed += ps4_vfs_mount(prefix, "/host") != 0;
        failed += ps4_vfs_resolve(prefix, host, sizeof(host)) != 0 || strcmp(host, "/host") != 0;
        failed += ps4_vfs_unmount(prefix) != 0;
    }
    CHECK(failed == 0, "%s: %d of 1000 mount cycles failed", mode, failed);
    // Both games' add-ons (69) mounted at once.
    for (int i = 0; i < 69; i++) {
        snprintf(prefix, sizeof(prefix), "/all%d", i);
        failed += ps4_vfs_mount(prefix, "/host") != 0;
    }
    CHECK(failed == 0, "%s: %d of 69 mounts failed", mode, failed);

    ps4_vfs_destroy();
    free(ctx.mem_base);
    if (g_fail) {
        printf("FAILED %d checks in %s\n", g_fail, mode);
        return 1;
    }
    printf("PASS appcontent fixture %s\n", mode);
    return 0;
}
