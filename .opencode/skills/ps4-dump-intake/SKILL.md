---
name: ps4-dump-intake
description: Validate a user's already extracted, decrypted PS4 Persona Dancing game folder, SFO metadata, ELF/SELF executables, and PRX modules with provenance. Use for package metadata inventory, executable readiness, or encrypted-input diagnosis before translation.
---

# PS4 dump intake

Read root `AGENTS.md`, `tools/AGENTS.md`, and `docs/dev/strategy.md`. Read applicable
instructions before consulting any reference checkout.

## Workflow

1. Identify original base/update/DLC inputs and intended title/version. Inventory
   P3D first; keep P5D and each DLC identity separate. Preserve the originals.
2. Inspect magic, metadata-table ranges, sizes, and content IDs defensively. A
   recognizable PKG header or filename does not establish payload decryption.
3. Work only from a game folder the user has already extracted and decrypted. The
   project neither provides nor fetches dumping, extraction or decryption tools; do
   not obtain, build or recommend one. Write outputs under an explicit ignored
   destination, normally `local/p3d/`, and do not overwrite unrelated local work.
4. Use `tools/ps4_intake.py prepare --extracted <folder>` (or `full_boot_build.py
   --game <folder>`) as described in `docs/dev/game-intake.md`.
5. Validate SFO title/application version and enumerate `eboot.bin` plus bundled
   PRXs. Check ELF/SELF architecture, segment ranges, encryption/compression flags,
   module/TLS metadata, and coherent plaintext code where available.
6. Record package/executable SHA-256, identity, original paths, segments, and
   module dependencies in a local manifest.
7. Explicitly mark translation readiness. Encrypted/unsupported executable
   segments block translation even when the folder looks complete.

## Acceptance and output

Report:

- Inputs and exact identity, with unknown fields labeled unknown.
- Folder origin as stated by the user (not verified by the tools).
- Executable format/plaintext validation and module inventory.
- Local manifest/output paths and hashes.
- Translation-ready status, blockers, and next concrete action.

Do not run game startup as a substitute for input validation. A synthetic ELF
fixture may check a parser but cannot satisfy genuine P3D readiness.
