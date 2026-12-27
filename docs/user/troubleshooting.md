# Troubleshooting

Start with the first launch and the files it needs in [the macOS app guide](macos-app.md), and
with [your game files](game-files.md) for what the app needs from your copy of the game.

## The app will not open

macOS refuses the first start because the app is not notarized. Right-click (Control-click) the app
and choose Open, or open System Settings, Privacy & Security, and click "Open Anyway" for Persona
Dancing Recomp (once).

## The app shows an App Translocation hint, or says its build tool was blocked

The app still carries the quarantine mark of the downloaded zip, so macOS runs it from a temporary
read-only copy (App Translocation) or blocks its helper tools. Move the app to Applications with
Finder and open it from there, or run this in Terminal and open the app again (details in
[the macOS app guide](macos-app.md#quarantine-and-app-translocation)):

```sh
xattr -dr com.apple.quarantine "/Applications/Persona Dancing Recomp.app"
```

## The build does not start or fails

| Message | What to do |
| --- | --- |
| Command Line Tools are not installed | click "Install Command Line Tools", follow the macOS installer, then "Check Again" (or run `xcode-select --install`) |
| The Xcode license has not been accepted | run `sudo xcodebuild -license accept` in Terminal |
| not an extracted PS4 game / a `.pkg` package | choose the folder that contains `eboot.bin` and `sce_sys` |
| encrypted or not a PS4 executable | the copy is not decrypted; the project never decrypts input. See [your game files](game-files.md) |
| different executable than the one this app supports | only version 01.00 of CUSA12636 is supported |
| Building needs about 2 GB of free disk space | free some space and try again |
| Failed while compiling / linking | the message names the log; attach it to a bug report. A failed build keeps the earlier one |

## The game runs badly

- Frame-rate dips of a few seconds can follow a save and a few scene transitions (observed
  on an M1 Pro). See the known limits in [settings and controls](settings-and-controls.md#known-limits).
- The game stops for a moment when an effect appears for the first time ever, for example in FEVER TIME: its
  shader is compiled then. The game remembers it and prepares it at every later start, so play goes on
  smoothly from the second time. An iPhone app built on a Mac starts with what the game has met on that Mac.
- Lower the render resolution or the frame-rate cap in the in-game settings menu (F1 on a Mac).
  The 30 fps cap halves the game speed; the menu says so.
- The game reports unsupported instructions or imports by stopping with a diagnostic instead of
  skipping them. Attach the game's log to a bug report (see below).

## Where the log and the settings are

Under `~/Library/Application Support/PS4Recomp/CUSA12636/` (in Finder: Go > Go to Folder, or the app's
"Show Files" button):

- `logs/game.log`: everything the game printed in the last run started from the app;
  `logs/game.previous.log` is the run before. A game started with the developer tools prints to the
  terminal instead.
- `config.toml`: the settings, created with the defaults when the game starts for the first time.
- `pipelines.bin`: the shaders the game has met. It can be deleted; the game collects them again.
- `app-build/current/build.log` and `app-build/last-failed-build.log`: the last build and the last
  failed one; `ios-build/build.log`: the last iPhone/iPad build.

## Settings do not seem to apply

Some settings (Neo mode, render resolution) apply at the next launch. A settings file that cannot
be read is reported and ignored; it is never overwritten, so fix or delete it by hand.

## iPhone and iPad

See [the iOS app guide](ios-app.md): the app needs full Xcode with the iOS platform on the Mac, and
your own signing account. Do not publish the IPA; it contains your own translated game.
