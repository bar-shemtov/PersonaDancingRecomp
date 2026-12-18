# Game intake (developers)

Developer manual for the intake tools. Players: [your game files](../user/game-files.md) says what
the app needs.

The project-owned `tools/ps4_intake.py` inventories package metadata and validates/rebuilds
supported plaintext AMD64 ELF/SELF images from a game folder you have already extracted and
decrypted yourself, using the Python standard library. The project neither provides nor fetches
any tool for dumping, extracting or decrypting packages. `ps4_intake.py` does not decrypt
executables, execute guest code, or prove CPU instruction semantics. Original inputs remain
read-only; outputs must stay under `local/`. The Python tools require Python 3.11 or newer; the
evidence checker uses installed Xcode `llvm-objdump`.

The usual route needs none of the commands below: `full_boot_build.py --game <folder>` and the
macOS app validate the folder and prepare the executable themselves ([building](building.md)).

## Inventory and preparation

Use fresh output paths; existing outputs are not overwritten. `<folder>` is your extracted game
folder (the one with `eboot.bin` and `sce_sys/`).

```sh
python3 tools/ps4_intake.py prepare --extracted <folder> --elf-dir local/p3d/intake-1/elf-v4 \
    --manifest local/p3d/intake-1/preparation-v4.json
python3 tools/check_prepared_input.py --manifest local/p3d/intake-1/preparation-v4.json \
    --extracted <folder> --output-dir local/p3d/intake-1/checks-final
python3 -m unittest discover -s tests/tools -v
```

Optional metadata checks when you also keep your original packages under `game-files/<game>/`
(only plaintext headers and `param.sfo` are read; nothing is extracted):

```sh
python3 tools/ps4_intake.py inventory --root game-files --hash-base --output local/intake/package-inventory.json
# then add --package <your base .pkg> to prepare, and --inventory local/intake/package-inventory.json to the check
```

Inventory validates PKG header table/ranges/content identity and the plaintext SFO metadata. Base packages
can be hashed fully; DLC metadata-only inventory explicitly labels uncomputed hashes.
Preparation validates the title identity in `param.sfo` (and, with `--package`, its agreement
with the package metadata), budgets, program/SELF mappings, and
dynamic symbols/dependencies/TLS, recording source and reconstructed ELF hashes.
Encrypted/compressed unsupported segments block preparation; errors remain visible.
SELF trailers beyond the declared size are recorded/hash-preserved in the original.
An exact-size trailer can back one non-runtime `PT_SCE_LIBVERSION` entry with zero
memory size/address/flags, with an explicit source/destination mapping. Its metadata
contents are not interpreted. Other payloads must remain inside the declared SELF;
trailing data cannot disguise a missing plaintext executable segment.

`check_prepared_input.py` directly compares original SELF segment records/headers
and prepared ELF payloads without invoking the intake parser. With `--inventory` it also verifies
that the package hash still matches the initial inventory. It then asks installed LLVM to decode
a bounded entry-point sample. Since the prepared ELF has no section table, an exact
sample is placed in a separate sectioned object solely for installed `llvm-objdump`;
the original/prepared executable is not modified. The object/transcript contain
game-derived material and stay ignored. This establishes byte correspondence and
syntax evidence, not instruction semantics, runtime behavior, or full translator
correctness.

## Format evidence

- PKG header fields: the public PKG header layout (content ID, entry table, `param.sfo` entry);
  only plaintext metadata is read.
- SELF flags/ELF layouts: shadPS4 `src/core/loader/elf.h` at the revision in
  `docs/dev/reference-assessment.md`.
- Orbis dynamic metadata: PS4Recomp loader and shadPS4 module/linker at pinned
  revisions. The new Python validator implements format checks independently;
  it does not embed game bytes or copy the reference runtime.
- Synthetic parser fixtures exercise malformed/encrypted input and expected layout
  reconstruction. They cannot satisfy real P3D readiness or translation acceptance.

See [the current intake status](../../archive/docs/intake-status.md) for results and remaining gates.
