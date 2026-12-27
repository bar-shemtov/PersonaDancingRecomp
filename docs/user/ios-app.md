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
   folder from the Mac (`~/Library/Application Support/PS4Recomp/saves`), and the other game's folder.
2. Open the app and follow the four steps if it asks for a game folder.
   - **Game** checks the folder and title. For an external folder, choose **Use in Place** to
     keep it where it is or **Copy into the App** to make a second copy. Allow room for both.
   - **Extras** accepts optional DLC and save folders. Back up saves first. Matching saves
     will be replaced. Choose **Import** or **Continue Without Extras**.
     With the folder of the other Persona Dancing game (and optionally its DLC), this game can also
     play that game's songs and wear its costumes. An app of Persona 3 that was built with
     [Persona 4](settings-and-controls.md#persona-4s-songs) also asks for that game's folder and DLC.
   - **Import** shows progress. Cancelling removes an unfinished game copy. Files already
     imported into existing DLC and save folders can remain.
   - Choose **Play** once the folders are ready.
3. Later starts go straight to the game. If a folder used in place was moved or deleted, the setup screen
   comes back and says so.

Copying the game folder into the app's folder with the Files app (the old way) still works: the app uses
the first folder there that contains `eboot.bin` and `sce_sys/param.sfo`. Settings are in the app's
`config.toml` (in the game: CONFIG → PORT or hold L3+R3), logs in `logs/ps4-recomp.log`, both
visible in the Files app under the app's name.

**Play on the Mac first, if you can.** The game compiles each effect's shader the first time it appears, which
stops it for a moment. The iPhone/iPad build takes along the shaders the game has met on your Mac and
prepares them while the game starts.

## iPhone Duo (foldable)

On the inside display, rotate to portrait for a two-screen layout. The game occupies the upper
half and touch controls occupy the lower half. A gap separates the two even when the phone is flat.
When you partially fold it like a laptop, the app uses the horizontal fold reported by iOS.
In landscape with a vertical fold, the picture spans both sides and the pause button moves beside the fold.

**Holding it upright or in tabletop posture.** The picture moves to the top and PlayStation-style controls
appear under it. The default layout includes the d-pad, four face buttons, L1, R1, Options and the touch pad. With
the default "Automatic" they appear only while no controller is connected ("Touch Controls" in the settings
also offers "Always" and "Off"). "Button Icons" set to "DualShock 4" shows PlayStation buttons in the app's
own prompts whatever controller is connected.

**Customize the controls.** Tap **Edit layout** below the pad between songs. The button disappears
after five seconds or on the first pad touch. To bring it back, return to portrait from landscape
or open and close game settings. Drag any control to move it,
or tap one and use **−** and **+** to change its size from 70% to 160%. The d-pad moves as one piece.
Use **•••** to show both sticks, add L2 and R2, or reset the layout. Leave space between buttons so
their touch targets stay separate. **Save** keeps the layout on this device. **Cancel** restores the last
saved layout. Editing disables pad input and does not pause the game.

The app must be built with Xcode 27.1 or newer (the iPhone/iPad build checks this).
On the open Duo, iOS rotates the game window to camera-down portrait like Safari or the Home Screen. The
game always follows the window's real orientation. The closed Duo and other iPhones offer only
upright portrait.

The open Duo keeps its own pad layout. Until you save one there, it starts from the closed layout. The inner display now uses a lower output resolution to reduce GPU load. Text may look softer. See [iOS app internals](../dev/ios-app-internals.md).
