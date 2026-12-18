# Persona Dancing Recomp for iPhone and iPad

iOS does not allow an app to generate or load native code, so the iPhone/iPad app is built on your Mac
by the Mac app ([macos-app.md](macos-app.md)) from your own game files. Nothing game-derived is shipped
by this project; the `.ipa` you build is personal: it contains your translated game code and the game's
guest memory image (`guest_image.bin`). Do not share it. Design: [decision 0010](../decisions/0010-distribution-without-game-code.md),
the port itself: [decision 0005](../decisions/0005-ios-port.md) and [decision 0008](../decisions/0008-ios-without-memory-entitlement.md).

## Requirements

- iOS or iPadOS 26 or newer (Metal 4).
- On the Mac: the macOS app with a finished Mac build of the game, and full Xcode with the iOS 27.1 or newer SDK
  (App Store; open Xcode once so it installs the iOS components).
- A way to install an unsigned (ad-hoc signed) `.ipa`: SideStore, AltStore, or your own development
  signing in Xcode. The app asks for the "Increased Memory Limit" and "Extended Virtual Addressing"
  entitlements; without them it uses a smaller memory layout (decision 0008).
- About 9.4 GB of free space on the device for the game folder.

## Build the app

1. Start the Mac app and let it build the game for the Mac (the iPhone/iPad build reuses the translated code).
2. Click "Build iPhone/iPad App…" and choose a folder. About a minute later the folder contains
   `<game title>.ipa`. The build log is in `~/Library/Application Support/PS4Recomp/CUSA12636/ios-build/build.log`.
   The `.ipa` already contains `guest_image.bin`; only the game folder (and optionally DLC and saves) goes
   to the device. Developers who build with `tools/ios_build.py` get the same layout.
3. Install the `.ipa` with SideStore/AltStore (they re-sign it with your Apple ID).

## First start on the device

1. Copy the decrypted game folder (the one with `eboot.bin` and `sce_sys`) to the device, for example
   with Finder (device > Files), AirDrop to Files, or a USB drive. Optional: your DLC folder and your save
   folder from the Mac (`~/Library/Application Support/PS4Recomp/saves`).
2. Open the app. Without a game folder it shows the setup screen:
   - "Choose Game Folder…" opens the folder picker. The app checks the folder (eboot.bin, param.sfo, the
     title the app was built for). Then choose "Use in Place" (nothing is copied; the folder must stay
     where it is) or "Copy into the App" (copied into the app's own folder with a progress bar; needs the
     space twice while the source exists; Cancel removes a half-copied folder).
   - "Choose DLC Folder…" (optional): one sub-folder per add-on. "Copy into the App" puts it into the
     app's `addcont` folder and applies at once; a folder used in place applies from the next start.
   - "Import Saves…" (optional): copied into the app's `saves` folder.
   - "Start" starts the game.
3. Later starts go straight to the game. If a folder used in place was moved or deleted, the setup screen
   comes back and says so.

Copying the game folder into the app's folder with the Files app (the old way) still works: the app uses
the first folder there that contains `eboot.bin` and `sce_sys/param.sfo`. Settings are in the app's
`config.toml` (in the game: the on-screen menu button or L3+R3), logs in `logs/ps4-recomp.log`, both
visible in the Files app under the app's name.

## iPhone Duo (foldable)

The app supports iPhone Duo: opening or closing the device moves the game to the other display and resizes
it while it keeps running; the picture stays clear of the camera and, when the device is partly folded, of
the fold. When the fold runs down the middle of the picture, the pause button moves just to its right.
A finger that stays on the screen while you fold or rotate keeps what it was doing. The inner display ignores the app's landscape-only setting, so the game can appear in portrait
there, letterboxed.

**Holding it upright or in tabletop posture.** The picture moves to the top and PlayStation-style controls
appear under it: d-pad, the four face buttons, L1, L2, R1, R2, both sticks, Options and the touch pad. With
the default "Automatic" they appear only while no controller is connected ("Touch Controls" in the settings
also offers "Always" and "Off"). "Button Icons" set to "DualShock 4" shows PlayStation buttons in the app's
own prompts whatever controller is connected.

The app must be built with Xcode 27.1 or newer (the iPhone/iPad build checks this).
Not yet checked on a real iPhone Duo; details for developers: [iOS app internals](../dev/ios-app-internals.md).
