# M1 intake status

> Historical. The package extraction step recorded here used an external extractor that the
> project no longer documents, fetches or wraps; the current tools start from a game folder the
> user has already extracted and decrypted ([game intake](../../docs/dev/game-intake.md)).

Observed on 2026-10-10. **P3D's primary executable is ready for bounded translation
input selection.** This is a structural/plaintext-input result, not a translated
build, CPU semantic result, or full game boot.

## Package identity

| Input | Title / application version | Result |
| --- | --- | --- |
| P3D base | `CUSA12636` / `01.00` | PKG/SFO validated, fully hashed, extracted locally |
| P3D DLC | 53 packages for `CUSA12636` | Metadata-only inventory; no DLC extraction or mounting |
| P5D base | `CUSA12380` / `01.00` | PKG/SFO validated and fully hashed; not extracted |
| P5D DLC | 59 packages for `CUSA12380` | Metadata-only inventory; no DLC extraction or mounting |

Base PKG SHA-256:

- P3D: `72a5760dcc214b25fc2edecf13dbdb97a71219e5b3eca274101066215019d5c2`
- P5D: `ee7af6e65b95d248c4b2504862c875342d2eaddf4f8b48867499d731c7689543`

## Primary P3D executable

- Original: `local/p3d/intake-1/extracted/CUSA12636/eboot.bin`, 9,059,281 bytes.
- Original SELF SHA-256: `fbc5047dabb220a5f2e2cca112393bff4dcf05576ba54fe503244b705aff3212`.
- Prepared ELF: `local/p3d/intake-1/elf-v4/eboot.elf`, 9,081,617 bytes.
- Prepared ELF SHA-256: `b3946a655dee4f8584c7621e038f667d85545bede4b1a825923ab4e5e4a684b4`.
- ELF64 AMD64, type `0xfe10` (Orbis dynamic executable), 11 program headers.
- Guest entry: `0x21dc40`. Executable PT_LOAD has guest base zero and
  5,822,008 file-backed bytes. No candidate function has been selected yet.
- Dynamic inventory: 532 undefined named symbols, 50 imported-library records,
  and 49 needed-module records. This does not establish all services are implemented.
- All 12 `sce_module/*.prx` files also validate as supported plaintext inputs.
- `sce_sys/about/right.sprx` has an encrypted blocked segment and is explicitly
  rejected. Its eventual necessity is not established; no full-package boot claim.

The SELF files append library-version metadata after their declared container
sizes. The primary app's 2,169-byte trailer exactly matches a non-runtime
`PT_SCE_LIBVERSION` payload. The validator records that mapping and hashes rather
than treating it as code or discarding it. Other segment payloads must remain in
the declared container; encrypted/compressed unsupported layouts still fail.

## Verification and evidence

- Pinned native ARM64 extractor built successfully; its run returned zero and
  reported 35 filesystem entries. Asset integrity is not established by that exit.
- 24 synthetic format/negative-path checks passed, including encryption,
  compression, missing mappings, bad bounds, and trailer restrictions.
- A separate direct-struct checker matched original SELF headers and mapped bytes
  against all 13 prepared executable images; original P3D package hash matches
  initial inventory.
- Apple LLVM decoded a 64-byte entry sample into 19 instruction lines without
  decoder diagnostics. This is a syntax check, not execution or semantic coverage.
- `data/data.cpk` and `data/ps4.cpk` are present in the extracted tree; their internal
  contents were not inspected or validated in M1. Mod Compendium is recorded for
  later game-data work in [the reference assessment](../../docs/dev/reference-assessment.md).

Local evidence (all ignored):

- `local/intake/package-inventory.json`
- `local/p3d/intake-1/extraction.json` and `extraction.log`
- `local/p3d/intake-1/preparation-v4.json`
- `local/p3d/intake-1/checks-final/` (checker provenance, byte comparisons, LLVM sample)

Earlier manifests/check directories retain initial failed layout/decoder attempts;
they are diagnostic history, not the current readiness result. Source hashes and
revisions identify the exact generator/checker used.

## Next: M2

Audit the PS4Recomp integration/toolchain requirement, inspect function/unwind
bounds, choose an import-free nontrivial P3D function, and validate a native ARM64
slice through explicit guest fixtures and independent expectations. No game code
has yet been compiled or linked into a macOS/iOS target.
