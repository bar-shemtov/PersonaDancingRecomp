# Testing

All commands run from the repository root. Logs of long runs are best redirected to a file under
`local/`.

## Test suites

| Suite | Command | Needs |
| --- | --- | --- |
| Runtime fixtures and harnesses | `python3 tests/runtime/<name>_test.py` (one file per area: config, savedata, graphics, tiling, gcn_*, fiber, pad_*, game_mouse, videoout_present, macos_host, ios_sdk, recomp_builder, ...) | Xcode command line tools; some Metal tests need a GPU; fiber can use a booted iOS simulator; some use `local/ps4recomp-full` |
| Tool unit tests | `python3 -m unittest discover -s tests/tools` | Python only; synthetic inputs, no game bytes |
| Go build driver | `cd tools/recomp_builder && GOTOOLCHAIN=local GOWORK=off go test ./...` | Go from Homebrew (never downloads a toolchain) |
| Foundation | `python3 tools/check_foundation.py` | skills metadata, required documents, Markdown links |
| Overlay | `python3 tools/refresh_boot_overlay.py --check` | `local/ps4recomp-full` |
| GPU patch | `python3 tools/build_ps4gpu.py check-patch` | pinned shadPS4 export |
| Toolchain | `python3 tools/bootstrap.py --check` | nothing is built or run |
| CI (no game files) | `.github/workflows/ci.yml`, see [CI](#ci) | GitHub-hosted Mac, `PS4RECOMP_NO_GAME=1`, `PS4RECOMP_NO_REALTIME=1` |

Run every runtime test:

```sh
for t in tests/runtime/*_test.py; do python3 "$t" > "local/$(basename "$t").log" 2>&1; echo "$t rc=$? $(tail -1 "local/$(basename "$t").log" | cut -c1-100)"; done
```

Every runtime test is expected to pass; `fiber_test.py` reports SKIP for its simulator part when no iOS
simulator is booted. A few tests read a game-derived build under `generated/p3d` (built from your own game
files): `bootstrap_test.py` (translated functions) and `graphics_test.py` (build flags) need one,
`integer_flags_test.py` uses it only to compare the runtime header mirror and `macos_host_test.py` only for
`--mirror-runtime`. Without such a build they fail, unless `PS4RECOMP_NO_GAME=1` is set (a machine without
game files): then they print a `SKIP:` line and exit 0, or skip only the part that needs the build
(`tests/runtime/game_build.py`).

`audioout_test.py` and `vblank_clock_test.py` also check real-time deadlines (audio pacing and underruns with
a real-time consumer; vblank period, drift and wake-up latency). A shared virtual machine such as a CI
runner cannot hold them: with `PS4RECOMP_NO_REALTIME=1` a missed deadline prints `SKIP real-time ...`
instead of failing, and every functional check (frame order, counts, pause behavior, tick arithmetic) still
fails as usual. Do not set it on a real Mac. Fixtures are synthetic. Do not add game bytes to tests. A check that only recognizes an opcode is not
semantic coverage: compare observable memory or register effects, or an independent expected result.

## CI

`.github/workflows/ci.yml` runs when a pull request opens, reopens or receives new commits,
on pushes to `main`, and on manual dispatch. A task branch without an open PR gets no
automatic CI run. Use manual dispatch to check it before opening a PR.

The required **Tests without game files** job runs on a GitHub-hosted Mac for pull requests
([runner and toolchain](release-process.md#runner-and-toolchain)). CI uses
`PS4RECOMP_NO_GAME=1` and `PS4RECOMP_NO_REALTIME=1` for the following checks.

```sh
python3 tools/bootstrap.py --sources-only   # pinned sources and local/ps4recomp-full only
python3 -m unittest discover -s tests/tools
(cd tools/recomp_builder && GOTOOLCHAIN=local GOWORK=off go vet ./... && GOTOOLCHAIN=local GOWORK=off go test ./...)
python3 tools/check_foundation.py
python3 tools/refresh_boot_overlay.py --check
python3 tools/build_ps4gpu.py prepare && python3 tools/build_ps4gpu.py check-patch
PS4RECOMP_NO_GAME=1 PS4RECOMP_NO_REALTIME=1 python3 tests/runtime/<name>_test.py   # every runtime test
```

The same commands pass in a fresh clone without game files. The GPU build and packaging run in the
release workflow, not here.

## Smoke checks for tools and packaging

```sh
python3 tools/run_p3d.py --dry-run          # what would run, without starting the game
python3 tools/ios_build.py --help
python3 tools/package_macos_app.py          # needs build/ps4gpu/stage and local/ps4recomp-full
```

The packager ends with the bundle scan; it must report no game content (its warnings list license
and toolchain files that share bytes with upstream sources).

## Testing the macOS launcher

`PS4RECOMP_LAUNCHER_AUTOPLAY=1` (for example `open --env PS4RECOMP_LAUNCHER_AUTOPLAY=1 "Persona Dancing
Recomp.app"`) builds the first game when it has to and starts it, so the first-launch path runs without clicking. Seed
`~/Library/Application Support/PS4Recomp/launcher.json` with `{"folders": {"CUSA12636": "<path>"}}` to skip
adding the game. With `HOME` set to an empty folder it leaves your own settings and saves alone. Run the game only while holding the project's game lock (`tools/with_game_lock.py`).

A copy from a downloaded disk image keeps the quarantine attribute, and macOS then runs it translocated
(from `/private/var/folders/.../AppTranslocation/`, started again by LaunchServices): environment
variables such as `HOME` and `PS4RECOMP_LAUNCHER_AUTOPLAY` are dropped and the real home folder is used.
Run `xattr -dr com.apple.quarantine <app>` on a test copy before starting it with a custom environment.

## Isolated game probes

Use a fresh output name on each run. With a developer build and your own extracted
game folder, run from the repository root (replace both example paths as needed).

```sh
env -u PS4_CONFIG_PATH -u PS4_SAVEDATA_DIR python3 tools/boot_probe.py \
  --binary generated/p3d/my-build/ps4_app \
  --app-dir /path/to/CUSA12636 --output local/probes/title-01 --timeout 30
```

The probe writes `launch.json` and `launch.log`. By default it creates a separate config
path and copies the test saves from `local/p3d/saves/unlocked` or falls back to a copy
of the player's saves. Explicit environment overrides take precedence. Check staged
DLC and any save symlinks before testing. Keep the entire output private. A timeout
returns 2. Inspect the log and the actual frame, menu, audio or input effect required
by the task. See the [GPU guide](../../runtime/gpu/README.md) for `PS4_PAD_SCRIPT`
and `PS4_MOUSE_SCRIPT`. For real input use only the game window you launched.

### Controlling the game

`PS4_DEV_CONTROL=<file>` makes P3D and P5D follow commands appended to that file, one per line. The answers
are in the log as `[dev] ok: ...` or `[dev] failed: ...`. The commands wait for the screens the game shows,
so they need no timing, and a failure drops the commands after it.

| Command | Effect |
| --- | --- |
| `play <song> [difficulty] [perfect] [nomods \| modifiers]` | Starts the song from any menu, about 6 s after launch from a cold start with `skipIntro` |
| `open main menu`, `open song list`, `open config menu` | Goes to that screen |
| `wait <screen> [ms]`, `gone <screen> [ms]` | Until the screen is there or gone |
| `select <n>`, `press <button> [updates]` | Moves a menu's cursor; one press |
| `stick <left \| right> <x> <y> [updates]` | Holds a stick there, -100 to 100 to the right and up |
| `mash on`, `mash off` | Presses the note buttons during songs |
| `progress songs \| allnight \| partners \| outfits \| social \| seen \| reset` | The actions of [the Progress page](../user/settings-and-controls.md#unlocking-songs-outfits-and-social); needs the main menu first |
| `settings games \| display \| system \| progress \| cross-save \| controls \| dlc \| close` | Opens a page of the settings menu |
| `menus p3 \| p5` | Changes the menus' style as the settings do, without saving it |
| `touch <x> <y>` | A finger taps there, in the 960x540 of the menus |
| `tap <button> <ms>` | Presses it three times a second for that long, to read through a conversation |
| `without <hex bits>` | Leaves effects of the engine out, for measuring: `800` SMAA, `10` depth of field, `2` bloom and tone mapping; `0` draws all again |
| `sleep <ms>`, `state` | Waits; logs the screens shown and their cursors |

- Songs are 101 and up (P3D) and 201 and up (P5D); [all IDs, modifiers and screen names](game-ids.md). The difficulty is `easy`, `normal` (default), `hard` or
  `allnight`.
- `perfect` is the GAME MODE "View Perfect Play": the game plays by itself. It works for songs that were
  never cleared.
- Modifiers replace the saved ones for this song, and the game then saves them, as it does from its menu.
  Support: `nofail` (the dance continues with an empty gauge), `lowpenalty`, `ringboost`, `feverboost`, `autofever`,
  `goodcombo`, `autoscratch`, `anybutton`, `autogauge`. Challenge: `mirror`, `fast`, `slow`, `wave`,
  `waver`, `fadeout`, `fadein`, `random`, `invisible`, `noimmunity`, `scratchmiss`, `smallboost`,
  `combofail`, `maxgauge`, `speedchange`. Pairs the menu excludes are not checked.
- Songs started this way have the default costumes and no partners.

`tools/dev/drive_game.py` runs a build with such commands. It writes the settings, uses `boot_probe.py`, takes
pictures and prints the answers and the frame rate:

```sh
python3 tools/dev/drive_game.py --build generated/p3d/my-build --game /path/to/CUSA12636 \
  --other-game /path/to/CUSA12380 --output local/probes/finale --shots 4 "play 218 hard perfect"
```

- Every argument after the options is one command, for example `"open song list" "select 3" "press cross"`.
- The game is closed after `--seconds` (45). `--height 1440` measures at that resolution, and `--shots 4`
  saves a picture of the window every 4 seconds (macOS; needs the Screen Recording permission).
- `--env NAME=VALUE` sets a variable for the game; other `PS4_*` variables of your shell are not passed on.
  `--cap 120 --env PS4_FRAME_TIME_TRACE=1` logs once per second how evenly the song time advances
  ("uneven 0" is right) and how far it is from the audio.
- It ends with 1 when a command failed or had no answer, or when the game stopped by itself. Look at the pictures as well:
  a song that starts can still be drawn wrongly.
- Game saves: a copy of the test saves or of yours, as with every probe. An empty `--saves` folder works too: `open main menu` ends the prologue and declines the tutorial (about 18 s).
  A save that has not seen the add-ons yet announces each one first, which takes a while; `--dlc` with
  an empty folder avoids that.

By hand, the commands can be added while the game runs. Set `PS4_DEV_CONTROL` when you start it, then:

```sh
echo "play 118 nofail autoscratch" >> local/control
```

`P3D_DEV_SONGS=118,218` shortens the song list to those songs for tests that go through the menus.

`boot_probe.py` and `run_p3d.py` acquire the same lock. For a different foreground
game or heavy GPU command use `python3 tools/with_game_lock.py -- <command>`.
Do not wrap a tool that already acquires the lock. The file is under `local/` in
this checkout, so separate clones and worktrees need manual coordination. Never
run two games at once or remove a lock to bypass a waiting probe.
