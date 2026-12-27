# Persona Dancing Recomp for macOS

`Persona Dancing Recomp.app` is a launcher. It contains no code, data, title or artwork of any game. On
the first start it translates and compiles the game on your Mac from your own decrypted game files, then
runs it. The design is in [decision 0010](../decisions/0010-distribution-without-game-code.md).

## Download

The app is published on the [releases page](https://github.com/bar-shemtov/PersonaDancingRecomp/releases). Every change to the project gets a nightly
prerelease (the newest ten are kept); download `PersonaDancingRecomp-<version>-nightly-<date>-<time>-<commit>-macos-arm64.dmg`
from the newest one. Versioned releases, once there are any, have `PersonaDancingRecomp-<version>-macos-arm64.dmg`.
To check the download, put `SHA256SUMS.txt` next to it and run
`shasum -a 256 -c --ignore-missing SHA256SUMS.txt`.

If no release is listed yet, the app can be built from source
([packaging the app](../dev/building.md#package-the-macos-app)).

## What you need

- A Mac with Apple silicon and macOS 26 or newer (the graphics driver needs Metal 4).
- Your own decrypted dump of a supported game: the extracted folder that contains `eboot.bin` and
  `sce_sys/param.sfo` (Persona 3 Dancing CUSA12636 or Persona 5 Dancing CUSA12380, version 01.00). A `.pkg` file is refused, and so is an
  encrypted `eboot.bin`. [Your game files](game-files.md) explains what is needed.
- Apple's Command Line Tools (the C compiler). The app offers to install them; in Terminal it is
  `xcode-select --install`. Full Xcode works too.
- About 2 GB of free disk space and a few minutes for the first build.

## First start

1. Open the downloaded disk image (from the [release](#download)) and drag the app onto Applications.
2. Open it from Applications. The app is not notarized, so macOS refuses the first start: open
   System Settings > Privacy & Security and click "Open Anyway" for Persona Dancing Recomp (once). If the app shows a hint about App Translocation or
   says that its build tool was blocked, see [quarantine and App Translocation](#quarantine-and-app-translocation).
3. Click **Add game** on Persona 3's or Persona 5's side and choose the extracted game folder, or drop the
   folder on the window. One game is enough. With both, the switch at the bottom puts
   [the songs, dancers and SOCIAL of both](settings-and-controls.md#songs-of-the-other-game) in either one.
4. Optional: **Folders & options…** holds the game's DLC folder (one subfolder per add-on), its save folder and,
   with both games, whose menus it shows. On Persona 3's side you can also add
   [Persona 4's songs](settings-and-controls.md#persona-4s-songs). Changes are saved at once.
5. Click **Build**. **Details** shows the log. Cancel keeps any earlier build.
6. Click **Play**. The launcher quits once the game is running and has opened its window (or after 20 s
   without the game ending); the game's output goes on into `logs/game.log`. If the game ends right
   away, the launcher stays open and offers the game's log. It also stays open while a build
   runs or fails, including the iPhone/iPad build.

Later starts check the game files and return to **Play**. The button says **Update** when the game has to be
built again: the app was updated, another game was added or the game files changed (the app compares SHA-256 hashes of `eboot.bin`, `param.sfo` and
the `sce_module` files).

## Quarantine and App Translocation

An app from a downloaded disk image carries the quarantine attribute. As long as an app with that
mark has not been moved by you, macOS runs it from a random, read-only copy under
`/private/var/folders/.../AppTranslocation/` (App Translocation). The launcher then shows a one-line hint.
Either of these stops it:

- Quit the app, move `Persona Dancing Recomp.app` to Applications with Finder (drag it; a move in Terminal
  does not count) and open it from there.
- Or remove the quarantine attribute after copying the app, then open it:

  ```sh
  xattr -dr com.apple.quarantine "/Applications/Persona Dancing Recomp.app"
  ```

  The same command helps when the app says that its build tool was blocked.

## Where things are

Everything game-derived stays on your Mac, under `~/Library/Application Support/PS4Recomp/` (for Persona 5
Dancing with `CUSA12380` in place of `CUSA12636`):

| Path | Content |
| --- | --- |
| `launcher.json` | the game folders you chose in the launcher |
| `CUSA12636/config.toml` | the game's settings, written with the defaults at the game's first start (in the game: F1 or L3+R3) |
| `CUSA12636/pipelines.bin` | the shaders the game has met, prepared at each start |
| `CUSA12636/addcont/` | default DLC folder |
| `saves/` | default save folder |
| `CUSA12636/app-build/current/` | the built game (`game/<title>.app`, `game/guest_image.bin`), the generated C sources (`src/`, used for the iPhone/iPad build) and `build.log` |
| `CUSA12636/app-build/last-failed-build.log` | the log of a failed build |
| `CUSA12636/logs/game.log` | the output of the last game run started from the app (`game.previous.log`: the run before) |
| `CUSA12636/ios-build/` | the last iPhone/iPad build and its `build.log` |

The developer tools in this repository (`tools/run_p3d.py`, `tools/boot_probe.py`) use the same settings
and saves.

## Building the iPhone/iPad app

After the Mac build, "Build iPhone/iPad App…" under **Folders & options…** makes your personal `.ipa` in a folder you choose. It needs
full Xcode with the iOS platform installed (the Command Line Tools have no iOS SDK); when Xcode is
installed but not selected, the app uses it without changing `xcode-select`. The `.ipa` contains your own
translated game code and the game's guest memory image, so keep it to yourself. Installing it is
described in [ios-app.md](ios-app.md). On the test Mac this build took 51 s.

## When something goes wrong

| Message | What to do |
| --- | --- |
| Command Line Tools are not installed | click "Install Command Line Tools", follow the macOS installer, then "Check Again" |
| The Xcode license has not been accepted | run `sudo xcodebuild -license accept` in Terminal |
| not an extracted PS4 game / a `.pkg` package | choose the folder that contains `eboot.bin` and `sce_sys` |
| encrypted or not a PS4 executable | the copy is not decrypted; see [your game files](game-files.md) |
| different executable than the one this app supports | only version 01.00 of CUSA12636 and CUSA12380 is supported |
| Building needs about 2 GB of free disk space | free some space and try again |
| Failed while compiling / linking | the message names the log; please attach it to a bug report |
