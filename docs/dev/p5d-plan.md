# P5D plan: from intake to a playable song

Status (2026-12-20): phases 1 to 3 are met on macOS and Linux, and most of phase 4 is ported
(section 4). Written by one agent; not an independent review. P5D is Persona 5: Dancing in
Starlight (PS4, US). Every address, hook and compatibility claim needs P5D evidence of its own
([strategy](strategy.md), [decision 0011](../decisions/0011-game-integration-layer.md)).

## 1. Evidence so far

Local material, all under ignored `local/p5d/` (see the README's local layout):

| Item | Value |
| --- | --- |
| Base package | `UP2611-CUSA12380_00-PERSONA5DUS00000`, category `gd`, APP_VER 01.00, SDK `04508000`, 9,505,472,512 bytes, SHA-256 `ee7af6e65b95d248c4b2504862c875342d2eaddf4f8b48867499d731c7689543` |
| Add-ons | 59 packages, `UP2611-CUSA12380_00-ADDCONTDLCD00009` to `…00069`, category `ac`, 8,379,498,496 bytes; per-file hashes in the local transfer log |
| Extraction | The user's own PKG, extracted locally with the pinned `ps4-pkg-tool` (PS4 PKG Tools `45baedaa29b8da42b3c6fe912800d2fa4119834b`), run without network, as for P3D. Provenance in `local/p5d/extract-1/extraction.json`. The project neither ships nor fetches this tool |
| `eboot.bin` | SELF, 9,078,865 bytes, SHA-256 `4d672d4ebbc5d607d54eedbb5a2d0fb6f05f698ed0f8f78576ebab9327cadc2d` |
| Prepared ELF | `tools/ps4_intake.py prepare`: plaintext layout validated, `translation_ready: true`; SHA-256 `7f06b9d29f4b99348b6f7baa30d990c824805e4badb02a19eabc9da51754d974`, 9,100,161 bytes |
| Modules | The 12 `sce_module/*.prx` are plaintext and byte-identical to P3D's. `sce_sys/about/right.sprx` is encrypted, as it was for P3D |

Comparison with the prepared P3D ELF (`b3946a65…`, 9,081,617 bytes). These are static
observations, not behavior:

- **Same imports:** both import the same 532 library symbols (NID strings), from the same libraries.
- **Same codebase:** debug paths in both name one tree, `E:\P3DP5D\xrd757\program\...`. Of about
  13,600 printable strings, 13,501 are shared. The only per-game source files are three message
  formatters: `message_format_{backlog,mind,normal}_p5.inc.c` versus their `_p3` counterparts.
- **Hook sites:** exact byte matching of 48 bytes around each of the 77 P3D hook and replacement
  sites finds a unique P5D match for 24 of them. All but one moved, for example the shared list
  widget `0x2005f3` → `0x2030e3`. Most misses are expected where `call`, `jmp` and RIP-relative
  displacements change with the layout.

Consequence: the runtime's services probably carry over, and most game integration can be ported
by matching code rather than by fresh analysis. Matching only proposes an address; each hook
still has to be confirmed in P5D.

## 2. Phases and acceptance

Each phase records separate results for build, translation, link, execution, boot and play.
Linux x86-64 is the first host: the guest is native there, so failures point at services rather
than instruction translation. Apple builds follow in phase 6.

### Phase 1: game profiles instead of P3D constants

P3D is wired in at:

- `tools/linux_build.py` (`DEFAULT_HOOKS`, the data root);
- `tools/full_boot_build.py`, `tools/ios_build.py`, `tools/package_macos_app.py`, `tools/run_p3d.py`
  and `tools/boot_probe.py`;
- the launchers (`kTitleId` in `apps/linux-launcher/launcher.cpp`);
- the overlay runtime: `games/p3d/*`, `ps4_p3d_menu_mouse.*`, `ps4_render_size.*`, `ps4_frame_time.*`,
  and the P3D-only `PS4_GPU_POOL_SIZE`.

Work:

- **One profile per title:** title ID, accepted executable SHA-256s, hooks file, data folder and
  display name. Builds pick the profile from the folder's `param.sfo` and reject unknown titles or
  executables.
- **Empty P5D profile:** `runtime/boot/p5d-cusa12380-hooks.json` pins the prepared ELF above and
  starts with no hooks.
- **Runtime:** game-specific units are compiled or registered only for their profile. The
  translator already refuses hooks whose executable hash or instruction text does not match.

Pass:

- P3D builds as before: same hook count, and a boot probe reaches the menus.
- P5D translates and links on Linux with zero hooks, or stops with a named unsupported instruction
  or import. A generic failure does not count.

### Phase 2: boot P5D without port features

Work:

- Run boot probes with scripted pad input. Fix missing or wrong services where a P5D path reaches
  them. Given the identical imports, likely sources are data archives, title-ID paths, save
  folders, and GPU work that P3D never exercised.
- If a disagreement needs an independent reference, use a pinned shadPS4 run on Linux as a
  development-only oracle. It is never part of a shipped target.

Pass: a P5D log without unsupported reached operations, and screenshots of the publisher logos,
the title screen and the main menu.

### Phase 3: one playable song

Work:

- Reach song select and play one song to the result screen.
- Save and load in a P5D-only save folder.
- Check that the opening and in-game movies decode (H.264) and that audio plays.

Pass: a recorded run with the result screen and a reloaded save, and an audioout and vblank check
on that build.

### Phase 4: port the integration layer

Work:

- **Hook porting tool:** a development tool that proposes P5D addresses for each P3D hook by
  instruction-level matching, with displacements masked. Each proposal emits a candidate profile
  entry with the new `expect` text and the evidence behind it.
- **Order:** render size, frame time / high frame rate, intro skip, controls and mouse layer, the
  native config rows, then the main menu QUIT.
- **Per hook:** a probe that exercises it, and a P5D entry in a hook index, as for P3D in
  [the hook index](p3d-hook-index.md) and [function guide](p3d-functions.md).

Pass, per feature: the P3D-equivalent probe passes on P5D. Features without a confirmed site stay
off for P5D and are documented as missing.

### Phase 5: add-on content

Extract and mount the 59 add-ons through the existing DLC path
([review 0011](../reviews/0011-p3d-controls-dlc.md), [review 0012](../reviews/0012-p3d-resolution-dlc-config.md)).
Pass: add-on songs or costumes appear and one add-on song plays.

### Phase 6: every platform and distribution

Work:

- Let the launchers choose between installed games.
- Build P5D for macOS and iOS, and test it on the paired Mac and iPhone Air.
- The AppImage and release packaging stay game-free and gain the P5D profile.
- Update the user guides.

Pass: P5D plays a song on macOS, on an iPhone, and on Linux from the AppImage.

## 3. Risks

| Risk | Response |
| --- | --- |
| The shared codebase invites unproven equivalence | A matched address is a proposal; every hook needs its `expect` text, a probe, and a P5D entry in the index |
| P5D content reaches code or GPU paths that P3D never ran | Treat new failures as service or translation bugs with a named guest RIP; extend fixtures before changing shared code |
| Changes for P5D regress P3D | Keep P3D's boot and menu probes and the hook count as gates in every phase |
| Save data or add-on identifiers differ | P5D-only data folders; no shared save paths |

## 4. Progress

This is a record of 2026-12-20. Add-ons, the launcher and the shared menus came later:
see [combining the games](combined-games.md). What is still open is in [open work](open-work.md).

Linux x86-64 (Nobara 44, AMD RADV), `tools/linux_build.py` at `c532143` with the empty P5D profile:

| Gate | Result |
| --- | --- |
| Translate, compile, link | Passed in 46 s: 19,240 functions found, 0 cap hits, no unsupported instructions. The 196 unresolved imports are the same named set as P3D's |
| Boot | The publisher logos and opening movie (H.264) play at 60–61 flips/s. Saves go to `Persona 5- Dancing in Starlight [CUSA12380]`. The first save mount returns `0x809f0008` (no save yet), as expected |
| Scripted new game | Repeated Cross (`PS4_PAD_SCRIPT=cross@12000+120/1500*470`) starts a new game. Six minutes of the prologue render (3D characters, the Velvet Room, dialogue and thought bubbles), then the tutorial stage loads: note arcs, notes, the progress bar and "LET'S DANCE!!". Cross alone fails the tutorial, so it restarts |
| Log, 12 minutes | No unsupported or unimplemented service reached, no crash, no audio underrun lines. One shadPS4 warning: `Unimplemented use of min/max blend op with blend factor not equal to one` |

Open for phase 2:

- A screenshot of the main menu (a new save goes straight to the prologue).
- Audible audio checked by ear.
- The visual effect of the blend-op warning.

Phase 3 needs scripted input that plays the notes, or a save past the tutorial.

### macOS and the ported features (2026-12-20)

The user played P5D on Linux and then on macOS (M1 Pro): songs reach the result screen and saves
persist. A Vita save (`system.bin`) loads when copied in as `SYSTEM.DAT`; the format is the same.

`tools/dev/port_hooks.py` proposed the P5D sites (19,125 of 19,264 functions match P3D's once
branch targets and RIP displacements are masked). `runtime/boot/p5d-cusa12380-hooks.json` holds 58
hooks; the runtime picks the title's data addresses and list-caller sites in `core/ps4_game.c`.
P5D draws the CONFIG rows and help through a second routine, so it needs two hooks P3D does not.

| Feature | P5D state (scripted macOS probes) |
| --- | --- |
| Skip intro | Works |
| CONFIG port rows and help | Rows draw correctly. Toggling them, their pages and OK were not tested |
| Mouse | Title, main menu, SYSTEM submenu, CONFIG value controls, song list, partner and dancer entries respond to clicks. Result screen, pause menu, tutorial, custom, social and collection screens use P3D's positions and are not verified. Some lists have no site yet (callers `0x105c4d`, `0x105ad4`) |
| 120 FPS in songs | The present clock switches to 120 Hz. The GPU is the limit (97% busy): 70 to 75 frames/s at 720p, 52 to 64 at 1080p. P3D reaches 114 to 116 on the same Mac |
| Render size | Setting applies |

Not ported: the main menu QUIT item (P5D's main menu function differs), replay detection, the
CROSS-SAVE hover, add-on content, the packaged app and launcher, and the iOS compact memory layout
(its GPU pool size is P3D's).
