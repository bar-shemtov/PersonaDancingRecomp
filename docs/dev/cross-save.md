# Cross-save

The games' SYSTEM → CROSS-SAVE menu with a server of our own. For players: [user guide](../user/settings-and-controls.md#cross-save).
For the server, its setup and protocol: [its README](../../server/cross-save/README.md).

## Parts

| Part | Where |
| --- | --- |
| Server, Go without other modules | `server/cross-save/` |
| Client: code, encryption, link file, a thread for the requests | `pkg/runtime/core/ps4_cross_save.c` |
| Requests | `pkg/runtime/core/ps4_web_apple.m` (NSURLSession), `runtime/linux/web.c` (the system's libcurl, opened when first used) |
| Encryption | `pkg/runtime/core/monocypher.c`, unchanged ([notices](../../THIRD_PARTY_NOTICES.md)) |
| The game's task | `pkg/runtime/games/p3d/p3d_cross_save.c`, five hooks in each profile |
| The settings page | `BuildCrossSave` in `runtime/gpu/ps4gpu/menu.cpp`; on iOS the texts are typed in a system dialog (`Ps4GpuMenuHost.ask_text`) |
| Copies of the save | `ps4_savedata_backup` in `ps4_savedata.c` |

## The code

16 letters and digits of Crockford's alphabet, 80 random bits. Keyed BLAKE2b makes three values of it: an id and a secret for the server
and the key of the saves, which stays on the device. A save is encrypted with XChaCha20-Poly1305, with the title id as further
input, so a save of the other game or a changed one is refused. `cross-save.txt` beside `config.toml` keeps the address and the
code, readable for its owner only.

`http` is accepted for addresses at home only (private ranges, `.local`, names without a dot). Everything else is `https`, and redirects are not followed.

## What is sent

`PDSAVE01`, two sizes, the game's image and Persona 4's progress as `persona4.bin` has it. The game's image is its system save, with the
progress in both games' songs, and a head with the date, time played and number of cleared songs that the menu shows.

- A device without Persona 4 keeps the part it fetched and sends it along.
- P3D and P5D have separate saves here as on the device: one for each title id.
- A device can replace only the version it has just fetched. The menu always fetches before it saves, and shows what it found.

## The game's task

P3D `0x13b5d0`, state at `[r15+4]`. P5D's is the same code 0x3140 bytes later. Messages are numbers of the game's own texts.

| State | Does |
| --- | --- |
| 3, 5 to 7 | Clears its memory and asks PlayStation Network for a sign-in; one falls through into the next |
| 8 to 0xa | Fetches |
| 0xb | Compares: to 0x15 for Save, "no save data on the server" (0x23) for Load without one |
| 0xc, 0xe | Damaged data (0x25), "failed to access" (0x24) |
| 0x15, 0x17 | Shows both saves; asks (0x26) |
| 0x18 to 0x1a | Builds the image and sends it; 0x1b to 0x1d "overwritten" (0x27), 0x1e could not send (0x28) |
| 0x21 to 0x23 | Takes the fetched save and writes it to the disk |

| Hook | At (P3D) | Does |
| --- | --- | --- |
| `p3d_cross_save_step` | `0x13b61f` | Each update: a device without a link opens the settings page and the task ends; before 0x21 the save is copied and Persona 4's progress taken |
| `p3d_cross_save_sign_in` | `0x13b733` | Answers that someone is signed in |
| `p3d_cross_save_transfer` | `0x13c5b0` | Replaces the transfer in two pieces |
| `p3d_cross_save_image` | `0x13be83` | See below |

A state that is only fallen into never passes `0x13b61f`: a hook there sees 3, 8, 0xb and 0x21, but not 5 or 0x22.

**A fault of the original.** The image has a head of 0x20 bytes, and its second half (at `+0x7a800`) one of 8. Save writes it so, but Load
copies the second half from its head on, and 0x40 bytes too few. The upper half of the save then arrives shifted by 8
bytes. `p3d_cross_save_image` copies it as it was written.

Dates: the menu needs `sceRtcConvertUtcToLocalTime`. The runtime counts from 1970 and a console from the year 1; a save that came
from a console has such a date.

## Checks

```sh
(cd server/cross-save && go vet ./... && go test -race ./...)
python3 tests/runtime/cross_save_test.py       # client and real server: codes, conflicts, damaged saves, wrong servers
python3 tests/runtime/p3d_cross_save_test.py   # the game's side with a made-up server
python3 tests/runtime/savedata_test.py         # copies of the save
```

In a game: start the server with `CROSS_SAVE_DATA=<empty folder>`, use a copy of a save, and write `server = http://127.0.0.1:8787` to
`cross-save.txt` beside the run's `config.toml`. With the [dev control](testing.md#controlling-the-game): `open main menu`, `select 5`, `press cross`, then CROSS-SAVE is the
second row.

Seen on a Mac on 2026-12-28, in P3D with both menu styles and in P5D: the page for a device without a link, a new code, Save without and Load with a save on
the server, "no save data", and the server switched off. After Load the two devices' files were equal except for the
playtime and its checksum, and Persona 4's file was the same.
