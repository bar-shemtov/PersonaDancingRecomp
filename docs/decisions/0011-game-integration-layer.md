# 0011: A game integration layer: native rows in the game's own config menu

Status: accepted (2026-12-19); phases A and B done, C started (section 6). Research, design and
implementation by one agent on `feat/linux-port`; not an independent review. Addresses are for P3D CUSA12636 01.00, prepared ELF SHA-256
`b3946a655dee4f8584c7621e038f667d85545bede4b1a825923ab4e5e4a684b4` (the hooks profile
`runtime/boot/p3d-cusa12636-hooks.json`). P5D needs its own profile and its own evidence.

## 1. Requirement (user direction)

The port's own settings (display, frame rate, upscaling, controls, folders) belong in the game's own
settings screen, drawn by the game in its own style, not only in a separate overlay. The project should
control the game the way mature PC ports do: hooks at known game functions plus small, targeted
decompilation of the game code that the port changes.

## 2. What the reference ports do (observed source)

Pinned checkouts under `build/refs/` (ignored; not reused as code):

| Port | Revision | Licence | Observed mechanism |
| --- | --- | --- | --- |
| UnleashedRecomp | `4d0ca156021e67ff9412d0ec3c1beb34bcee5b8a` | GPL-3.0 | Recompiled code plus two hook kinds. Whole-function replacement: `PPC_FUNC_IMPL(__imp__sub_X); PPC_FUNC(sub_X) { ...; __imp__sub_X(ctx, base); }` (for example `patches/CTitleStateMenu_patches.cpp`, the title menu update). Mid-function hooks declared in `UnleashedRecompLib/config/SWA.toml` (`[[midasm_hook]]` with `address`, `registers`, optional `jump_address` or a return). Game structures are declared as C++ types in `api/` (partial decompilation of the classes the port touches). The options menu (`ui/options_menu.cpp`, 1854 lines) is a Dear ImGui recreation of the game's look, opened from the game's own title and pause menus by those hooks. The installer (`ui/installer_wizard.cpp`) is a page sequence: language, introduction, game and update, DLC, space check, installing, success or failure |
| Dusklight | `cc279a3f3098c91caedced0031e3462bdfa2373b` | CC0 | Built on a full decompilation (no recompiler). Its own UI layer (`src/dusk/ui/`: prelaunch, drop-to-install, settings, controller configuration, graphics tuner) |

This project already has UnleashedRecomp's mid-function hook kind: `pkg/emitter/hooks.go` (overlay)
emits a host call before one guest instruction, pinned by executable SHA-256 and the expected
instruction text; 39 hooks exist. It lacks whole-function replacement.

## 3. P3D's config menu is table-driven (new evidence)

Static analysis of the prepared ELF (objdump on the text segment; addresses are guest virtual addresses):

- The config menu is `mainmenu/config/configMenu.c`: create `0x134870`, update `0x136470` (its list
  call site `0x13688a` is already in the mouse layer), with helpers in `0x134800..0x13a600`.
- Create allocates a `0x8a8`-byte menu object and builds one list item per row from a row table.
  The table is selected by the language global at `0x906620` (values 1..4 pick `0x63cea0`,
  `0x63d140`, `0x63d3e0`, `0x63d680`; anything else picks `0x63d920`, the English table).
- Every table has exactly 28 rows of 24 bytes in writable data; the loop bound is the immediate
  `0x1c` at `0x134c6d`. A row is `{u32 id; u8 kind; u8 max; u16 variable; u64 label; u32 help; u32 pad}`:
  - `kind` 3 is a tab (the menu has two, a general tab and a dance tab, split by one `kind` 0 row),
    4 a section header, 2 a value from 0 to `max` read through the game's value store
    (`0x1fa360(variable)`), 1 an ON/OFF flag read through the flag store (`0x1fa1d0(variable)`).
  - `label` points to a NUL-terminated string in read-only data, drawn by the game's font.
  - `id` indexes per-row widget state in the menu object at `+0x420 + id * 36`; ids reach `0x1e`,
    so the object has room for about 31 ids. A jump table at `0x43bc9c` (ids 3..0x1e) picks the
    widget for each id.
- The CUSTOM menu (`musical_note_sequencer/mnsOption.c`) is a separate, message-file-driven list.

Consequence: native rows do not need a recreated menu. A third tab (for example "PC") with headers,
sliders and ON/OFF rows can be added to the game's own table, with labels supplied as strings in guest
memory and values bridged to `config.toml`. Unverified until a probe: where values are written back,
how a value row draws its text (numbers, or names for a few ids such as the cheer voice), the save path
of the value and flag stores, and how many rows fit on screen before the list scrolls.

## 4. Decision

1. **Function replacement hooks in the translator.** Add a second hook kind to the hooks profile:
   `{"kind": "replace", "address", "function", "expect", "reason"}`. The emitter renames the translated
   function to `orig_fn_0xADDR` and emits `fn_0xADDR` as a call to the host function, which may call
   `orig_fn_0xADDR(ctx)` (UnleashedRecomp's `__imp__` model). `expect` pins the first instruction;
   emission fails when the address is not a translated function entry. The guest ABI contract stays
   explicit: host replacements read arguments from guest registers and write `rax`/`xmm0`.
2. **A per-game integration directory** `runtime/games/p3d/` (overlay `pkg/runtime/games/p3d/`): typed
   views of the game structures the port touches (`p3d_config_menu.h`: row, menu object offsets),
   each with its evidence comment (address, instruction), and the replacements and hooks grouped by game
   system (`config_menu.c`, later `title_menu.c`, `pause_menu.c`). Existing mouse hooks stay where they
   are until a later move is useful.
3. **Native "PC" tab in the config menu.** Replace create (`0x134870`): copy the selected language
   table into guest memory owned by the runtime, append the port's rows, and run the original create on
   the longer table (the loop bound and object size are the two places that need care: either a
   decompiled create, or a mid-function hook on the bound plus a larger allocation). Values of the
   port's rows come from reserved variable and flag ids answered by hooks on `0x1fa360`/`0x1fa1d0`
   (and the matching setters) instead of the game's stores, and are saved to `config.toml`. Rows that
   need more than ON/OFF or 0..max (folders, controller binding) open the existing in-game menu
   (`runtime/gpu/ps4gpu/menu.cpp`) on that page. Restart-required settings show the game's own
   message window.
4. **Phase order**, each with its own acceptance check:
   - A. Replacement hooks in the emitter with Go tests (positive, wrong `expect`, non-entry address,
     duplicate with an instruction hook) and a runtime fixture that calls the original.
   - B. Probe: trace config create/update with a replacement that only logs, then an extended table
     whose extra rows are inert. Accept: the game draws the extra tab and rows, the cursor reaches them,
     0 FATAL.
   - C. Bridge values (frame rate, render height, upscaler, fullscreen, vibration, mouse) to
     `config.toml`; accept with a save, relaunch and log check.
   - D. Title and pause menu entries for actions (controls, folders) and the launcher's first-run
     wizard (game folder, DLC, saves, build, done) modelled on UnleashedRecomp's page flow.
5. **Out of scope now:** recreating the game's look in Dear ImGui (UnleashedRecomp's approach) is the
   fallback only if phase B shows the table cannot be extended safely.

## 5. Constraints kept

- No game bytes or game text in the repository: addresses, sizes, offsets and kinds only; labels the port
  adds are its own text.
- Hooks stay pinned to the executable hash and expected instructions; an unexpected executable fails the
  build, never the player at run time.
- Generated code remains ahead-of-time; replacement hooks are ordinary host C linked at build time.

## 6. Results (Linux probes, 2026-12-19)

- Create is replaced (`0x134870`) but runs the original: instruction hooks enlarge the menu object
  (`0x134896`), start the row loop below zero so it runs over the longer table (`0x134946`), and point
  each row read at a runtime-owned guest page holding a copy of the language's table plus the port's rows
  (`0x134a60`). The port's rows use ids from `0x21`; the menu's per-id switches (create, update, input,
  change effect, row draw `0x13ae7b`, refresh) answer them with a proxy id of the same generic class
  (tab, section header, effect-free ON/OFF row), so the game creates, moves, draws and commits them
  with its own code.
- The flag store (`0x1fa1d0` get, `0x1fa1f0` set, `0x1fa240` clear) and the defaults (`0xd1970`) are
  replaced; reserved flag ids `0xff00+` read `config.toml` settings and the menu's commit (OK) saves
  and applies them. Rows: FPS counter (live), Mouse in menus (live), Skip intro (next launch).
- Probe result: the PC tab, its headers and rows draw in the game's style; values load from
  `config.toml`; changing two rows and choosing OK saved both and turned the performance overlay on;
  0 FATAL. Not done: help text for the port's rows (the help line keeps the last game row's text),
  value (stepper) rows, and a Mac build of this change.
- Boot (`pkg/runtime/games/p3d/p3d_intro.c`): the boot task's own straight-to-title path (byte
  `0x916ed8`, state 2 of `0x21d9a0`) skips the logos and the opening movie when `skipIntro` is on.

## 7. PORT and the settings pages

The current tab is **PORT**. The game draws the three quick flags and four action
rows. An action reuses the game's selection, Cross prompt and sound, then opens
the corresponding host page for Display, System and saves, DLC or Custom controls.
This keeps binding capture, conflict handling, file pickers and restart checks in
their existing providers. The alternative Metal compute backend has no settings
provider and exposes only the flags.

The game still commits pending flags on OK. Host pages save independently.
Only a change to the same effective flag replaces its pending value. PORT suppresses
the previous row's help text and keeps the normal OK help. Numeric rows still
need a verified value-store implementation. See the [function guide](../dev/p3d-functions.md)
for the flow and the [index](../dev/p3d-hook-index.md) for all current sites.
