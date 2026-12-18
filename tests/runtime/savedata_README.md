# Directory save-data validation

`sceSaveDataMount2`, `sceSaveDataUmount`, `sceSaveDataDirNameSearch`,
`sceSaveDataGetParam`, `sceSaveDataSetParam` and `sceSaveDataSaveIcon` are
implemented in `libSceSaveData/ps4_savedata.c` of the local translator runtime and
bound by name in `pkg/emitter/shims.go` (overlay: `runtime/boot/p3d-boot.patch`).

P3D 1.00 (SYSTEM_VER 4.70) first mounts `SYSTEM` read-only from `dataReadThread`
(guest caller `0x82322`, PLT `0x408930`), receives NOT_FOUND, then creates it with
mode CREATE (attempt-25).

## Behavior

- A mount maps `/savedataN` to
  `<save root>/user_<id>/savedata/<dirName>` through `ps4_vfs_mount`; the save root
  is the one `sceSaveDataInitialize3` logs: `PS4_SAVEDATA_DIR`, else config.toml
  `[saves] folder`, else `~/Library/Application Support/PS4Recomp/saves`. A root that cannot
  be created or written fails the mount (`INTERNAL`) with one WARNING line; nothing is moved.
- Mount modes RDONLY, RDWR, CREATE, CREATE2, DESTRUCT_OFF and COPY_ICON are
  accepted; unknown bits, CREATE with CREATE2, and RDONLY with RDWR are rejected.
  NOT_FOUND, EXISTS, BUSY, MOUNT_FULL and NOT_MOUNTED follow the reference.
- `dirName` must be `[A-Za-z0-9_-]` and must not start with `sce_`.
- Parameters and block count are stored in `sce_sys/recomp_param.bin`, a project
  host format. It is not a PS4 `param.sfo`; console saves are not imported.
  COPY_ICON does not copy `save_data.png` yet. Read-only is enforced for
  SetParam/SaveIcon, not for guest file writes through the VFS.
- DirNameSearch for another title ID is rejected rather than answered empty.

## ABI and provenance

Structure layouts, error codes, mount-mode bits, block limits, sort keys and the
`%`/`_` wildcard rule were taken from read-only shadPS4 `c9018ee9635ee631520c96188c98660c78c1ee53`,
`src/core/libraries/save_data/{savedata.h,savedata.cpp,savedata_error.h,save_instance.cpp}`
(GPL-2.0-or-later). The C implementation is project-written. The previous runtime
error values (for example PARAMETER `0x809f0002`) did not match the reference and
were corrected.

## Check

`python3 tests/runtime/savedata_test.py` builds the module with ASan/UBSan at
-O0 and -O2 and drives every shim through guest-addressed structures: creation,
BUSY, NOT_FOUND, EXISTS, invalid name/mode/pointer, parameter round trip after
remount, read-only rejection, icon write, wildcard search with ordering, limits,
params and infos, and VFS unmapping after unmount.
