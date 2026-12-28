// SPDX-License-Identifier: GPL-2.0-or-later
// Drives the directory save-data shims through guest-addressed structures.
#include "ps4_savedata.h"
#include "ps4_vfs.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

recomp_fn_t **g_dispatch_l1[DISPATCH_LEVEL_SIZE];
_Thread_local GuestContext *g_current_ctx;

enum {
    MOUNT = 0x1000, RESULT = 0x1100, DIRNAME = 0x1200, POINT = 0x1300, BUF = 0x2000,
    GOT = 0x1400, ICON = 0x1500, COND = 0x1600, SEARCH = 0x1700, NAMES = 0x1800,
    PARAMS = 0x4000, INFOS = 0x6000, STACK = 0x80000,
};

static GuestContext ctx;

static int32_t call(void (*shim)(GuestContext *), uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) {
    ctx.rsp = STACK;
    ctx.rdi = a; ctx.rsi = b; ctx.rdx = c; ctx.rcx = d; ctx.r8 = e;
    ctx.rax = 0xdead;
    shim(&ctx);
    assert(ctx.rsp == STACK + 8);
    return (int32_t)ctx.rax;
}

static int32_t mount(const char *name, uint32_t mode) {
    memset(ctx.mem_base + MOUNT, 0, 0x200);
    strcpy((char *)ctx.mem_base + DIRNAME, name);
    OrbisSaveDataMount2 *m = (OrbisSaveDataMount2 *)(ctx.mem_base + MOUNT);
    m->userId = 0x10000001;
    m->dirName = DIRNAME;
    m->blocks = 128;
    m->mountMode = mode;
    return call(shim_sceSaveDataMount2, MOUNT, RESULT, 0, 0, 0);
}

static const OrbisSaveDataMountResult *result(void) {
    return (const OrbisSaveDataMountResult *)(ctx.mem_base + RESULT);
}

static int32_t umount(const char *point) {
    strcpy((char *)ctx.mem_base + POINT, point);
    return call(shim_sceSaveDataUmount, POINT, 0, 0, 0, 0);
}

/* Modes: "env" (default) roots saves at PS4_SAVEDATA_DIR=argv[1]; "config" leaves the variable unset so
 * the root comes from the config file (the harness writes [saves] folder); "blocked" expects the mount
 * to fail because the configured root cannot be created. */
int main(int argc, char **argv) {
    assert(argc == 2 || argc == 3);
    const char *mode = argc == 3 ? argv[2] : "env";
    if (!strcmp(mode, "env")) {
        setenv("PS4_SAVEDATA_DIR", argv[1], 1);
    } else {
        unsetenv("PS4_SAVEDATA_DIR");
    }
    ctx.mem_size = 0x100000;
    ctx.mem_base = calloc(1, ctx.mem_size);
    assert(ctx.mem_base);
    ps4_vfs_init(argv[1]);

    const uint32_t rdwr_create2 = ORBIS_SAVE_DATA_MOUNT_MODE_RDWR | ORBIS_SAVE_DATA_MOUNT_MODE_CREATE2;
    assert(mount("SAVE0001", rdwr_create2) == ORBIS_SAVE_DATA_ERROR_NOT_INITIALIZED);
    assert(sceSaveDataInitialize3(NULL) == 0);
    if (!strcmp(mode, "blocked")) {
        assert(mount("SAVE0001", rdwr_create2) == ORBIS_SAVE_DATA_ERROR_INTERNAL);
        printf("PASS blocked save root fails the mount\n");
        return 0;
    }

    assert(mount("SAVE0001", rdwr_create2) == 0);
    assert(strcmp(result()->mountPoint, "/savedata0") == 0 && result()->mountStatus == 1);
    char host[1200];
    assert(ps4_vfs_resolve("/savedata0/data.bin", host, sizeof(host)) == 0);
    assert(strstr(host, "/user_10000001/savedata/SAVE0001/data.bin"));
    FILE *f = fopen(host, "wb");
    assert(f && fputs("guest data", f) >= 0 && fclose(f) == 0);
    assert(mount("SAVE0001", rdwr_create2) == ORBIS_SAVE_DATA_ERROR_BUSY);

    OrbisSaveDataParam *param = (OrbisSaveDataParam *)(ctx.mem_base + BUF);
    memset(param, 0, sizeof(*param));
    strcpy(param->title, "Title A");
    strcpy(param->detail, "Detail A");
    param->userParam = 7;
    assert(call(shim_sceSaveDataSetParam, POINT, 0, BUF, sizeof(*param), 0) == ORBIS_SAVE_DATA_ERROR_NOT_MOUNTED);
    strcpy((char *)ctx.mem_base + POINT, "/savedata0");
    assert(call(shim_sceSaveDataSetParam, POINT, 0, BUF, sizeof(*param), 0) == 0);
    assert(call(shim_sceSaveDataSetParam, POINT, 0, BUF, sizeof(*param) - 1, 0) == ORBIS_SAVE_DATA_ERROR_PARAMETER);
    strcpy((char *)ctx.mem_base + BUF, "Sub A");
    assert(call(shim_sceSaveDataSetParam, POINT, 2, BUF, 6, 0) == 0);

    OrbisSaveDataIcon *icon = (OrbisSaveDataIcon *)(ctx.mem_base + ICON);
    memcpy(ctx.mem_base + BUF, "\x89PNG", 4);
    icon->buf = BUF; icon->bufSize = 4; icon->dataSize = 4;
    assert(call(shim_sceSaveDataSaveIcon, POINT, ICON, 0, 0, 0) == 0);
    assert(umount("/savedata0") == 0);
    assert(umount("/savedata0") == ORBIS_SAVE_DATA_ERROR_NOT_MOUNTED);
    assert(ps4_vfs_resolve("/savedata0/data.bin", host, sizeof(host)) != 0 ||
           !strstr(host, "/SAVE0001/"));

    assert(mount("MISSING1", ORBIS_SAVE_DATA_MOUNT_MODE_RDONLY) == ORBIS_SAVE_DATA_ERROR_NOT_FOUND);
    assert(mount("SAVE0001", ORBIS_SAVE_DATA_MOUNT_MODE_RDWR | ORBIS_SAVE_DATA_MOUNT_MODE_CREATE) ==
           ORBIS_SAVE_DATA_ERROR_EXISTS);
    assert(mount("../escape", rdwr_create2) == ORBIS_SAVE_DATA_ERROR_PARAMETER);
    assert(mount("SAVE0001", 1u << 9) == ORBIS_SAVE_DATA_ERROR_PARAMETER);
    assert(call(shim_sceSaveDataMount2, 0x200000, RESULT, 0, 0, 0) == ORBIS_SAVE_DATA_ERROR_PARAMETER);

    assert(mount("SAVE0001", ORBIS_SAVE_DATA_MOUNT_MODE_RDONLY) == 0);
    assert(strcmp(result()->mountPoint, "/savedata0") == 0 && result()->mountStatus == 0);
    strcpy((char *)ctx.mem_base + POINT, "/savedata0");
    uint64_t *got = (uint64_t *)(ctx.mem_base + GOT);
    assert(call(shim_sceSaveDataGetParam, POINT, 1, BUF, 64, GOT) == 0);
    assert(strcmp((char *)ctx.mem_base + BUF, "Title A") == 0 && *got == 8);
    assert(call(shim_sceSaveDataGetParam, POINT, 2, BUF, 3, GOT) == 0);
    assert(strcmp((char *)ctx.mem_base + BUF, "Su") == 0 && *got == 3);
    assert(call(shim_sceSaveDataGetParam, POINT, 4, BUF, 4, GOT) == 0);
    assert(*(uint32_t *)(ctx.mem_base + BUF) == 7 && *got == 4);
    assert(call(shim_sceSaveDataGetParam, POINT, 0, BUF, sizeof(*param), GOT) == 0);
    assert(strcmp(param->detail, "Detail A") == 0 && param->mtime > 0 && *got == sizeof(*param));
    assert(call(shim_sceSaveDataGetParam, POINT, 6, BUF, 4, GOT) == ORBIS_SAVE_DATA_ERROR_PARAMETER);
    assert(call(shim_sceSaveDataSetParam, POINT, 4, BUF, 4, 0) == ORBIS_SAVE_DATA_ERROR_BAD_MOUNTED);
    assert(call(shim_sceSaveDataSaveIcon, POINT, ICON, 0, 0, 0) == ORBIS_SAVE_DATA_ERROR_BAD_MOUNTED);

    assert(mount("SAVE0002", rdwr_create2) == 0);
    assert(strcmp(result()->mountPoint, "/savedata1") == 0 && result()->mountStatus == 1);
    assert(umount("/savedata1") == 0);
    assert(mount("OTHER", rdwr_create2) == 0);
    assert(umount("/savedata1") == 0);

    OrbisSaveDataDirNameSearchCond *cond = (OrbisSaveDataDirNameSearchCond *)(ctx.mem_base + COND);
    OrbisSaveDataDirNameSearchResult *search = (OrbisSaveDataDirNameSearchResult *)(ctx.mem_base + SEARCH);
    memset(cond, 0, sizeof(*cond));
    cond->userId = 0x10000001;
    cond->dirName = DIRNAME;
    cond->order = 1;
    strcpy((char *)ctx.mem_base + DIRNAME, "save%");
    memset(search, 0, sizeof(*search));
    search->dirNames = NAMES; search->dirNamesNum = 1; search->params = PARAMS; search->infos = INFOS;
    assert(call(shim_sceSaveDataDirNameSearch, COND, SEARCH, 0, 0, 0) == 0);
    assert(search->hitNum == 2 && search->setNum == 1);
    assert(strcmp((char *)ctx.mem_base + NAMES, "SAVE0002") == 0);
    OrbisSaveDataSearchInfo *info = (OrbisSaveDataSearchInfo *)(ctx.mem_base + INFOS);
    assert(info->blocks == 128 && info->freeBlocks <= 128);
    cond->order = 0;
    search->dirNamesNum = 3;
    strcpy((char *)ctx.mem_base + DIRNAME, "SAVE000_");
    assert(call(shim_sceSaveDataDirNameSearch, COND, SEARCH, 0, 0, 0) == 0);
    assert(search->hitNum == 2 && search->setNum == 2);
    assert(strcmp((char *)ctx.mem_base + NAMES, "SAVE0001") == 0);
    assert(strcmp(((OrbisSaveDataParam *)(ctx.mem_base + PARAMS))->title, "Title A") == 0);
    cond->dirName = 0;
    assert(call(shim_sceSaveDataDirNameSearch, COND, SEARCH, 0, 0, 0) == 0);
    assert(search->hitNum == 3);
    cond->key = 4;
    assert(call(shim_sceSaveDataDirNameSearch, COND, SEARCH, 0, 0, 0) == ORBIS_SAVE_DATA_ERROR_PARAMETER);

    assert(umount("/savedata0") == 0);

    // Copies beside the saves, the oldest of too many deleted (the game's folder is three above one save).
    char copies[1200], command[2600];
    assert(mount("SAVE0001", ORBIS_SAVE_DATA_MOUNT_MODE_RDONLY) == 0 && ps4_vfs_resolve("/savedata0/data.bin", host, sizeof(host)) == 0);
    assert(umount("/savedata0") == 0);
    snprintf(copies, sizeof copies, "%.*s/cross-save-backups", (int)(strstr(host, "/user_") - host), host);
    snprintf(command, sizeof command, "mkdir -p '%s' && cd '%s' && mkdir -p '2001-01-01 000000/SAVE0001' '2002-01-01 000000/SAVE0001' mine", copies, copies);
    assert(system(command) == 0 && ps4_savedata_backup("SAVE0001", 2) == 0);
    snprintf(command, sizeof command, "cd '%s' && rmdir mine '2002-01-01 000000/SAVE0001' '2002-01-01 000000' && test $(ls | wc -l) -eq 1 && cmp 2*/SAVE0001/data.bin '%s'", copies, host);
    assert(system(command) == 0);
    assert(ps4_savedata_backup("MISSING1", 2) == -1 && ps4_savedata_backup("../SAVE0001", 2) == -1);
    printf("PASS savedata mount/param/icon/search/backup\n");
    return 0;
}
