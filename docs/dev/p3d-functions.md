# P3D function guide

Use this guide to pick a place to change behavior. The [hook index](p3d-hook-index.md)
links each installed hook to its definition, rationale and direct fixture calls. For the
original investigation and the language tables see [decision 0011](../decisions/0011-game-integration-layer.md).

## Scope and evidence

P3D US CUSA12636 01.00 only. Prepared ELF SHA-256
`b3946a655dee4f8584c7621e038f667d85545bede4b1a825923ab4e5e4a684b4`.
The [profile](../../runtime/boot/p3d-cusa12636-hooks.json) pins this image and the instruction
at each site. Give another executable its own profile and repeat the analysis.

The lookup windows below use hexadecimal guest virtual addresses. Each starts at a translated
function entry and stops **before** the next emitted entry. They can include padding and
unreached blocks. Names describe observed behavior. Offsets and register roles come from
the local executable, generated C and runtime hooks. Treat a register as live only at
the specified site. The probe at the end describes what ran.

## Shared functions

| Guest window | Role | Where to connect |
| --- | --- | --- |
| `21d9a0–21db60` | Boot task | State 2 tests the title route at `21da62` using byte `916ed8`. See `games/p3d/p3d_intro.c` for Skip intro. The developer CONFIG route also advances the title and main menu. |
| `1f1720–1f18d0` | Update pad state | At `1f17e6`, combine injected buttons at device `rbx+1c` with this frame's `r13d` before the game clears the injection slot. |
| `1f1ef0–1f1f00` | New press | `edx` uses game masks, e.g. Cross `80`, Circle `10`. Keep these separate from host controller codes and Orbis pad bits. |
| `1f2070–1f2080` | Direction repeat | `edx` is the direction mask, e.g. Right 1, Left 2. Reuse the repeat test for scrolling. |
| `2005e0–200620` | Update list container | At `2005f3`, `rbx` is the container, `eax` the state update result and `[rbp+8]` the caller return address. CONFIG returns to `13688a`, main menu to `153d69`. |
| `2010e0–2015f0` | Update list state | Result 0 means no change, 1 next, 2 previous, 3 or 4 a page change. |
| `200790–2007e0`, `200990–2009a0` | Selection | Get the selected iterator, then read the payload pointer at `[rdi+8]` in the second helper. |
| `13ef90–13f0e0` | Add a button legend entry | Group, button and message arrive in `edi`, `esi`, `edx`. CONFIG's OK focus supplies the existing Cross/OK combination at `136560`. |

For a new mouse or touch target, start in `modules/libScePad/ps4_p3d_menu_mouse.c`
under the [patched runtime](translator-overlay.md). The same list update serves unrelated
menus. Identify the caller in `g_list_sites` and check the list shape before applying any
hit rectangle. Layout space is 960 × 540 inside the fitted game image.

The state at `container+0x10` has wrap in bit 0 at `+0x00`, visible rows at `+0x44`,
margin at `+0x48`, page at `+0x4c`, count at `+0x50`, selected row at `+0x54` and
top at `+0x58`. The selected item is **top + row**. CONFIG can omit game rows, so an
absolute list position cannot identify a setting. The pointer hook recognizes actions
by counting back from the end. Keep the action block last.

## CONFIG from entry to commit

| Guest window | Behavior and dependencies |
| --- | --- |
| `134800–134870` | Open CONFIG from the main menu. |
| `134870–134da0` | Create the menu and its list. The wrapper runs the original. Adjust allocation at `134896`, loop start at `134946` and descriptor lookup at `134a60`. Copy the 28 descriptors for the language selected by `906620` into guest memory before appending PORT. |
| `10f300–10f3e0` | Initialize widget at `rdi`, with value `esi`, maximum `ecx` and kind `r9b`. The draw helper at `10f3e0–10fc00` omits the value for style zero. |
| `1105a0–110630` | Set widget value. For a valid flag, clear the animation word at `+0` and set the current word at `+14`. Maximum and style are at `+18` and `+1c`. |
| `136470–1380f0` | Update list, prompt and input. At `136b06`, `r12` is the item and `[rbp-30]` is the menu. By `136ecd`, `r12` is the menu and `r13` is the item. At `136f13`, `r14` is the selected descriptor. |
| `13a0e0–13a930` | Draw visible list and help. At `13a5bf` hide only the stale help glyphs on PORT rows. Keep the game's layout, text release and OK help. |
| `13ade0–13b250` | Draw one row. `edi` is selection, `rsi` the menu, `rdx` the item, `xmm0/1` the coordinates. The visible row switch is at `13ae7b`. Another switch at `138dcd` belongs to a separate animation path in `138cf0–139f60`. |
| `1380f0–138190` | OK commits kinds 1 and 2. Action rows have no variable to write. |
| `13b250–13b4f0`, `d1970–d1a80` | Default loop at `13b330` asks the second function for a default. `dil` is 0 for flags or 1 for values, `esi` is the variable ID. |
| `1fa1d0–1fa1f0`, `1fa1f0–1fa240`, `1fa240–1fa290` | Flag get, set and clear respectively. `edi` is the variable ID. Check the game flag count at `7eacd8` before reserving `ff00 + port row index`. Forward game IDs to the original functions. |

### Three different objects

- **Descriptor** (`P3dConfigRow`, 24 bytes) holds ID at `+0`, kind at `+4`, max at
  `+5`, variable at `+6`, guest label address at `+8` and help at `+10`. Kinds 0–4
  are separator, flag, value, tab and header. Kind 5 is a port action.
- **List payload** (32 bytes, built around `134ab3–134ad7`) holds iterator at `+0`,
  flags at `+8`, descriptor address at `+10` and pending signed value at `+18`.
- **Menu object** holds list at `+0`, sound at `+18`, current ID at `+58` and focus
  at `+98` (1 means OK). Widget address is `menu + 0x420 + 36 * id` with a decimal
  stride of 36 bytes. ID `0x20` overlaps the final field at `+0x8a4` of the original
  `0x8a8` bytes. PORT starts at `0x21` and enlarges the allocation. The separator takes no ID.

### Worked example — Custom controls

1. In `games/p3d/p3d_config_menu.c`, find `kPortRows`. Each action carries a host
   page number. Its label is copied to the guest page. Creation borrows header ID
   `0x15` for an empty widget. Only the switch index changes, preserving the real ID.
2. Draw through ID 9 for the regular selection highlight. At `136f13` supply button 9
   and message 2 for group 2. At `137306` use ID 7's Cross path with switch bias 3.
3. At `13741a` check `al` and the descriptor kind. Call `ps4_settings_menu_open_page`
   on confirmation. Leave the result in place so the game's confirmation sound still runs.
   Desktop queues the page for [the renderer](../../runtime/gpu/ps4gpu/menu.cpp).
   iOS dispatches to the main thread and pushes the controls page.
4. The existing input provider handles capture, conflict resolution and persistence.
   On return, `136b06` mirrors any changed effective flag into its pending value and
   widget. This keeps other pending edits intact until OK. A new boolean can follow
   the FPS row. A new numeric row requires separate evidence for the value store.

## Main menu and its pictures

`games/p3d/p3d_main_menu.c` adds QUIT as a seventh row and draws it from the game's own
pictures. All sprites here come from one 2048 × 1024 layout texture; one texel is half a
layout unit.

| Guest window | Behavior and dependencies |
| --- | --- |
| `153a30–153be0` | Create. Six rows are added to the list at `object+0x20` with `200620(list, 0)`; a seventh is added at `153b5d`. |
| `155a40–157f20` | Draw while the column slides in. The row loop at `155fc0–1560b6` asks for the width of part `28 + row` at `155ff1` and draws it at `156087`. After the loop, a switch at `1560c7` (rows 0–5) sums the selected row's letter widths into `xmm1`; other rows jump to `15622b` with `xmm1` as it is. |
| `157f20–158b70` | Draw the settled column, also dimmed behind SYSTEM and CONFIG. Alpha is the low byte of `[rbp-30]`, the picture draw is at `158067`, and it tail-calls `158b70`. |
| `158b70–158f10` | Selected row's letters. Per row it builds tables of letter parts, settled x and spread x, plus a y, and calls `158f10(stripes, layout, counter, parts, settled, spread, xmm0 x, xmm1 y, [rsp] count, [rsp+8] alpha)`. That function draws every outline part, then every face (`part + 14`), then the stripes masked by the letters. |
| `45f10`, `45bd0–45e20` | Draw a layout part: `edi` RGBA colour (alpha in the low byte), `esi` part, `rdx` layout, `ecx` flags, `xmm0/1` x/y, `xmm2` depth (not a scale). Flag `4` mirrors left to right and `2` top to bottom (texture corner order, table `4511a0`). A part outside the layout asserts (`app_spr.c:563`). |
| `45de6` | The quad call (`204780`). `rsi` points at the normalized texture rectangle and `rbx` at the part record (texel rectangle at `+28`). Rewriting the rectangle draws part of a picture; its size follows the rectangle, and a negative size only moves the quad. |
| `458c0` | Width of a part in layout units (`rdi` layout, `esi` part). |
| `1558d0` | Help line of the selected item, `13da90(row + 1)`. `13da60` hides it and `13da30` shows it again. |
| `153be0` states 10–15 | SYSTEM and its CROSS-SAVE choice. The low three bits of `[object+18]` run the circle animation: `3` opens it and sets `8` when done, `5` closes it and sets `10`. State 10 opens SYSTEM's circle and state 11 is its list (`object+140`). On CROSS-SAVE, state 12 shrinks that list (`1580c0`) and opens a small "SELECT" circle. States 13–14 load resource `39` once and set flag `1a`. State 15 is the choice: Up/Down toggles byte `[object+150]` (`154ed4`), Cross plays sound 1 and saves (`13c200`) or loads (`13c250`), and Circle closes it back to state 11 through state 12 (`153eee`). |
| `158430` | Draws the choice: `[object+148]` is the highlight y, eased to row × 40. The rows' text is drawn in the game's font by `2dbd0(edi colour, rdx text, xmm0 x, xmm1 y)`, first normally (`158626`, `158696`) and then masked by the highlight (`158714`, `158788`). The text is "Save" and "Load" for the language in `906620` (0 English … 4 Spanish). |

Letter parts: `1`–`8` D A N C I (N) G !, `9` T, `a` U, `b` O, `c` R, `d` L, `12` S, `13` Y,
`e`/`10` E/M. Unselected pictures: `28 + row`, i.e. `29` TUTORIAL, `2c` CONFIG and `2d` SYSTEM.
QUIT's confirmation reuses that choice in a quit mode. Its rows read "Quit game" and the
game's own "Back" (pause menu label 7 of the table at `5c9250`, 38 labels per language).
"Back" is selected first. Cross on "Quit game" calls the host's quit handler
(`ps4gpu_menu_quit_now`), and "Back" or Circle close the circle back to the main menu (state
8). The pause menu (`167bd0`) and the notify windows (`160ce0`, `161c20`) are not usable
there: the pause menu does not draw on the main menu, and the notify windows only offer OK.

## Songs of the other game

Overview, limits and next steps: [combining the games](combined-games.md). Songs, dancers and items by
number: [game IDs](game-ids.md).

Implementation: `games/p3d/p3d_other_game.c`, fixture `tests/runtime/p3d_other_game_test.py`.
P3D (CUSA12636) and P5D (CUSA12380) are one engine. Their song tables, menus and shared
assets are the same; files that exist on one disc only are named by song or character id
(1xx = P3, 2xx = P5). Mounting P5D's archives behind P3D's is therefore enough for the data.
The hooks deal with what the code assumes about the other title's songs. P5D has the same
hooks with P3D as the other game; `kGames` in the source has both sets of addresses.

| Guest window | Role | What the hook does |
| --- | --- | --- |
| `20b830` | Binds `ps4.cpk`, `data.cpk` through `20b930(path)` | Binds P5D's two with priority −1 (`3ab020`), so P3D's file wins where both have one |
| `646f80` | Song groups: 5 languages × 4 × {table, count}; entries of `38` bytes, flags at `+8` (`40` P3, `80` P5, `2` add-on of the other title) | Sets flag 2 on songs 201–225, which lists them after P3D's own |
| `1a9700` | Song available | Yes for 201–225 |
| `1a04d0` | Song → add-on number; traps on flag-2 songs that are not add-ons, and runs when a song starts | 0 (none) for 201–225 |
| `c4d90`, `458f0`, `45bd0` | Title picture of a song: part number, part record, draw | P5D's title sheet (`init_P5.bin`, requested at `140b28`) for 201–225, through a marked part number |
| `1893b3`, `1893eb` | Requests for the dancer and artist captions, `[r13+218]` = song | Path in `telop/P5` instead of `telop/P3` |
| `cf380` | Item owned (flag `300`+index in the save) | Yes for the other title's items that are neither add-ons nor unused; the save is not changed |
| `fe56d`…`fe5e7` in `fe4f0`, `fea15`…`fea7d` in `fe950` | Random outfit and outfit list: the other title's main eight get only their default costume and hair | Lifts that limit while the other game's data is mounted |
| `c2830`, `c3330` | Saved costume and hair of a dancer | Default when the choice is an outfit of the other game and its data is not mounted; the save keeps the choice |

Items are at `599c00`: six categories × {table, count}, records of `3c` bytes with the title at `+0`
(1 P3, 2 P5, 3 both), flags at `+8` (1 unused, 4 add-on), the characters at `+c` and the add-on number at
`+10`. The table is the same in both games, and outfits are saved for each character, so the two titles'
choices never share a slot. Add-ons share one numbering, 1–69: 1–8, 66 and 68 are P3D's, 9–22, 67 and 69
P5D's, the rest are in both. Each game's five language tables (`625b70` on, 70 slots of `30` bytes) leave the
other's slots empty; `add_addon_slots` fills them at boot. `libSceAppContent` scans the other game's
add-on folder after the game's own and skips numbers it already has.

`cc3a0` answers "which game" (0 in P3D, 1 in P5D) at 969 call sites. It is left alone: it
also selects menus and saves. `P3D_DEV_SONGS=201,219` lists only the named songs, which keeps
probes of one song independent of list order.

## Starting a song

Implementation: `games/p3d/p3d_dev_start.c` ([development control](testing.md#controlling-the-game)).
The boot task creates the main menu with `140bd0(0)` after the title, and DANCING! creates the music
select with `1aa370` after stopping the music (`1f61e0(0)`). The music select (update `1aabb0`, `rdi` =
task, `1f2b20(task)` = its work with the state at `+0`) starts a song with `5be90(parent, params)`, sets its
state to `2b` and waits. When the dance task is done it reads the save again (`2c`) and goes to state 0.

`params` is `1e8` bytes and is copied:

| Offset | Meaning |
| --- | --- |
| `0` | Word: dance id, `58cb0(song)` |
| `4`, `8` | Partners, 0 for none |
| `c` | Difficulty 0–3 |
| `12`, `14` | Bytes: `c4d80(song)`; 1 for the two special modes |
| `16` | Mode: 0 play, 3 View Perfect Play, 4 (word) Choreography Mode, 5 a start from `18a7f0` |
| `1c` | `19fda0(record)` |
| `20` | Outfits of the three dancers: words costume, hair (`ffff` = the costume's), accessories |
| `44` | The same for all 33 dancer slots |
| `1d0` | CUSTOMIZE, `18` bytes; `c2770` reads the saved ones. First dword: one bit for each modifier (records of `14` bytes at `646970`: +8 bit, +c bits it excludes), `08000000` View Perfect Play, `80000000` Choreography Mode |

The finales (118, 218) crash in Choreography Mode. The game does not offer it for them.

## Changing a hook safely

- Inspect the caller, return path and live registers in the local disassembly and
  generated `code_*.c`. Record bounds and dependencies. Add a profile entry with the
  expected instruction and reason. The build rejects a mismatch.
- Instruction hooks run **before** the named operation. Preserve inputs and flags the
  next instruction needs. A replacement runs at entry and either calls the generated
  `orig_fn_0x…` once or supplies guest results and consumes the guest return slot
  (`p3d_guest_return` advances `rsp` by eight here). Never do both.
- Check guest ranges before translating addresses through `ctx->mem_base`, including
  nested pointers. Keep guest addresses in guest structures. Update the
  [overlay and index](translator-overlay.md) together.
- Run [the CONFIG fixture](../../tests/runtime/p3d_config_fixture.c) via
  `python3 tests/runtime/p3d_config_test.py` and the relevant
  [input tests](../../tests/runtime/game_mouse_test.py). Check unrecognized IDs,
  fallback to original behavior, return-slot balance, pending edits and bounds.
  Follow [the isolated probe rules](testing.md#isolated-game-probes) for a real run.
  `P3D_DEV_START=config` is a development shortcut.

## Verified scope

On Linux x86-64, using the code published in `0fc7dda`, pinned PS4Recomp
`63510f6384ba362af89491900f631172483b5eea`, Go 1.27.2 and GCC,
`tools/linux_build.py --game … --output … --jobs 16` ran the translator with
`-compile=false -linux-cpu … -opt 2 -hooks …`. Discovery reported 19,264 functions,
1,246,514 instructions and zero cap hits. Compilation and linking succeeded.
Scripted probes across the integration builds opened all four pages. The final run
showed the Cross prompt, reassigned B from Circle to Cross and saved the binding
and FPS choice in an isolated file. These checks cover one menu path. Full instruction
semantics, physical input, song completion and Apple device behavior need separate checks.
