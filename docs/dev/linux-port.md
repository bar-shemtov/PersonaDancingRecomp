# Linux x86-64 port

Experimental developer build of P3D US CUSA12636 01.00 for Linux x86-64. It
uses the same ahead-of-time translator, [overlay](translator-overlay.md) and
[hook profile](../../runtime/boot/p3d-cusa12636-hooks.json) as the Apple
builds. Guest AMD64 state, imports, stack, TLS and address translation stay
explicit even though the host is also AMD64. The [developer launcher](#launcher)
builds and starts the game. CONFIG → PORT and F1 reach the
[in-game settings](../user/settings-and-controls.md). Players get the launcher as
an [AppImage](../user/linux-app.md) ([decision 0012](../decisions/0012-linux-appimage.md)).

## Status (2026-12-19)

Tested on Nobara 44 with KDE Wayland, an AMD RADV GPU and PipeWire, using
the player's own extracted folder whose executable matches the pinned SHA-256.

| Result | Status | Evidence |
|---|---|---|
| Translation, compilation, native ELF link | Passed | `tools/linux_build.py --game` with GCC, `-O2` |
| Entry, threads, file access, guest memory | Passed | Boot probe reaches the opening movie |
| Graphics | Passed | Logo, movie and 3D story scenes in an SDL3 Vulkan window, 60 flips/s |
| Title and first scene | Passed | Scripted Cross presses reach the story's first dialogue |
| Audio output | Partly verified | The SDL3 PipeWire device consumed 85 s of non-silent mix with no underruns; audibility not yet checked by a person |
| CONFIG and settings | Scripted input passed | Opened the four PORT pages, confirmed a binding conflict and checked the saved binding and FPS flag |
| Physical controller, keyboard | Untested | SDL3 gamepad and keyboard mapping is implemented |
| Song, results, save, relaunch | Untested | Required before calling the port playable |
| X11 under XWayland, Intel GPU | Untested with the game | Fixture presentation passed on both |

Reached services without a Linux implementation stop with the guest address
and import name. Known gaps include `getdents`, guest signal masks, network
epoll control and message-dialog progress bars.

## Layout

- `runtime/linux/`: guest memory (two views of one `memfd`), SDL3 host
  thread and window, pad, dialogs and the SDL3 audio device.
- `runtime/gpu/`: the shadPS4 GPU library. On Linux it builds with GCC and
  takes Wayland or X11 handles from the SDL3 window.
- `tools/linux_build.py`: builds the translator from the pinned checkout plus
  the overlay, prepares and translates the game, then runs Ninja.
- `tools/linux_runtime.py`: adds the game services and GPU library to the
  generated Ninja graph.

## Player data

Like the Mac app's Application Support folder, the game keeps per-user data
under `$XDG_DATA_HOME/PS4Recomp`, by default `~/.local/share/PS4Recomp`:
`CUSA12636/config.toml` (created at first start), `CUSA12636/addcont/` (DLC)
and `saves/`. Saves and DLC copied from a Mac work unchanged. Copy the
contents of the Mac's `PS4Recomp/saves` and `CUSA12636/addcont` folders,
resolving symbolic links. `PS4_CONFIG_PATH`, `PS4_SAVEDATA_DIR` and
`PS4_ADDCONT_DIR` override the paths for one run.

## Local inputs

Linux builds keep their dependencies under the ignored `build/linux/`
directory. Nothing is installed system-wide.

| Path | Contents |
|---|---|
| `go/` | Go 1.27.2 for Linux amd64, checksum verified. Run with `GOTOOLCHAIN=local` |
| `gpu/deps/` | Git checkouts at the commits pinned in `tools/build_ps4gpu.py` |
| `gpu/shadps4-c9018ee/` | Pinned shadPS4 export plus `runtime/gpu/shadps4/c9018ee-ps4gpu.patch` |
| `gpu/sysroot/` | Extracted Fedora 44 RPMs (not installed): `abseil-cpp-devel`, `boost-devel`, `fmt-devel`, `glslang`, `robin-map-devel` and `xxhash-devel` |
| `gpu/cmake/` | The `runtime/gpu` CMake build. Its `configure` script records the arguments |
| `sdl/usr/include/` | Headers from `SDL3-devel-3.4.20-1.fc44` |
| `codecs/` | Pinned libatrac9 and minimp3 checkouts and headers from `ffmpeg-devel-8.1.3-4.fc44` |

The executable links the system SDL3, FFmpeg 8, FreeType and OpenSSL
libraries and the static GPU library. Run
`python3 tools/linux_preflight.py` to report missing prerequisites.

## Build and probe

```sh
export PATH="$PWD/build/linux/go/bin:$PATH" GOCACHE="$PWD/build/linux/go-cache"
python3 tools/linux_build.py --game /path/to/CUSA12636 \
  --output generated/p3d/linux-01 --jobs 12
env -u PS4_CONFIG_PATH -u PS4_SAVEDATA_DIR python3 tools/boot_probe.py \
  --binary generated/p3d/linux-01/translated/ps4_app \
  --app-dir /path/to/CUSA12636 --output local/probes/linux-01 --timeout 60
```

Follow the [one-instance rule](testing.md#isolated-game-probes). A probe
opens a real window on the current desktop. `PS4GPU_HEADLESS=1` skips the
window. `PS4_SCANOUT_DUMP_DIR` with `PS4_SCANOUT_DUMP_EVERY=N` saves every
Nth presented frame as BMP. `PS4_AUDIO_CAPTURE_DIR` records the mix, and
`PS4_PAD_SCRIPT` scripts input as described in the
[GPU guide](../../runtime/gpu/README.md). Closing the window ends the process
immediately, since the guest has no stop protocol yet.

## Launcher

`apps/linux-launcher` is the Linux counterpart of the macOS launcher, with the
same screens: choose and check the decrypted game folder and optional DLC and
save folders, build, then Play, Stop Game, Change Folders, Rebuild and Show
Files. It is C++ with SDL3 and Dear ImGui (SDL renderer) and follows
[ui-design.md](ui-design.md). Folder choosers are the desktop's portal dialogs.

```sh
cmake -S apps/linux-launcher -B build/linux-launcher -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build/linux-launcher
build/linux-launcher/persona-dancing-launcher   # or --repo /path/to/checkout
```

It needs the [local inputs](#local-inputs) above: Dear ImGui from
`build/linux/gpu/deps/imgui` and SDL3 headers from `build/linux/sdl`; it links
the system `libSDL3.so.0`. There is no bundled builder, so the launcher runs
this checkout's tools. It finds the checkout by walking up from its own
executable, and puts `build/linux/go/bin` on `PATH` with `GOCACHE` under
`build/linux` when present.

The launcher build reads the pinned `references/PS4Recomp` revision for the
shared config parser. Setup follows **Game → Extras → Build → Play**. Show
Details expands the log.

- The launcher keeps `gameFolder` in `launcher.json`. It presents legacy extras
  for review once. Saving explicit DLC and save folder choices updates
  `config.toml`. Leaving a choice blank preserves the in-game setting.
- Building: `linux_preflight.py --stage translator` first; missing tools show
  the "Build tools needed" screen. Then `linux_build.py --game <folder> --output
  <root>/CUSA12636/app-build/staging --jobs <cores>`. The log goes to
  `app-build/build.log`. On success the staging folder replaces
  `app-build/current` with a `stamp.json` that records the game folder and
  `git describe --dirty`. A failed or cancelled build leaves the previous one in
  place. The launcher builds automatically only when no build exists. A changed
  game folder or source revision shows a note that suggests Rebuild. An
  uncommitted edit after a `-dirty` build is not detected.
- The built game links `build/linux` through absolute symbolic links, so it
  runs only while that folder stays in place.
- Playing: `app-build/current/translated/ps4_app`, started in its own folder with
  `PS4_APP_DIR`. Output goes to `CUSA12636/logs/game.log`, with the previous
  run in `game.previous.log`. The launcher stays open, offers Stop Game
  (SIGTERM, then SIGKILL after 5 s) and shows the log tail if the game ends
  with a signal or a non-zero status. Only one game instance may run at a time.
- `apps/linux-launcher/persona-dancing-recomp.desktop.in` is a menu entry
  template; it is not installed automatically.
- Development: `--preview DIR [--scale N]` renders every screen with sample
  content to PNG files without showing a window or running anything.
  `PS4RECOMP_LAUNCHER_SHOTS=DIR` saves the window's own frame on each screen
  change and on `SIGUSR1`. `PS4RECOMP_LAUNCHER_AUTOPLAY=1` plays once the game
  is ready.

## AppImage and kit mode

`tools/package_linux_app.py` builds the release AppImage in the pinned `manylinux_2_28`
image (glibc 2.28, GCC 14). It needs Docker or the CI container; on a newer system the
result only runs on that system's glibc or newer.

```sh
docker run --rm -v "$PWD:$PWD" -w "$PWD" <IMAGE from the tool> bash -c \
  'P=/opt/python/cp312-cp312/bin/python3; $P tools/package_linux_app.py deps &&
   $P tools/package_linux_app.py appimage --version 0.0.0 --label dev'
python3 tools/package_linux_app.py check build/linux-app/PersonaDancingRecomp-0.0.0-dev-linux-x86_64.AppImage
```

The AppImage holds a checkout-shaped tree with `tools/`, `runtime/` and `kit/`. When
`kit/kit.json` exists, the tools run in kit mode:
- `linux_build.py` copies the prebuilt translator and `pkg/runtime`, and puts
  `kit/bin` (Ninja) on `PATH`.
- `linux_runtime.py` compiles against the kit's headers and links the static FFmpeg,
  OpenSSL and FreeType, plus `libps4gpu.so` and SDL3. It copies both shared libraries
  to `translated/lib` (RPATH `$ORIGIN/lib`).
- `linux_preflight.py` checks only the C compiler, the C library headers and the kit.

The launcher also runs the kit's Python and reads the source revision from
`kit.json`.

## Next steps

1. Play a complete song with a physical controller and confirm audio by ear.
   Then check results, save, relaunch and reload.
2. Record frame-time distribution, underruns and audio-to-judgment drift.
   Compare against the same chart on a working Apple build.
3. Repeat on X11 and the Intel GPU.
4. Run the AppImage on Ubuntu 22.04 and a current distribution, on Wayland and
   X11, through a complete build and a song.
