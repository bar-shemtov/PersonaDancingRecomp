# Your game files

The app contains no part of the game. It builds the game on your Mac from your own copy, so you have
to provide that copy as files. This page says what the app needs and how to recognise a copy it
cannot use.

## What the app needs

- A PS4 game that you own, version **01.00**: Persona 3: Dancing in Moonlight (title id **CUSA12636**) or
  Persona 5: Dancing in Starlight (**CUSA12380**). With both, each can play the other's songs.
  Persona 4: Dancing All Night (**CUSA12112**) is optional and adds its songs to either game.
  Other regions, versions or games are refused by name.
- A **decrypted, extracted** copy of the installed game: a folder, not a `.pkg` file. At the top of that
  folder are `eboot.bin` (the game's executable), the `sce_sys` folder with `param.sfo` in it, and
  `sce_module` with the game's own modules, next to the game's data files. The folder is about 9.4 GB.
- Optional: your DLC, each add-on as its own extracted folder, all inside one parent folder. In the app
  you choose that parent folder.

```text
CUSA12636/            choose this folder in the app
  eboot.bin
  sce_module/
  sce_sys/param.sfo
  ...                 the game's data files
```

## Where the copy comes from

The copy must be dumped from your own PS4 console, on which the game is installed, with homebrew
dumping tools that write decrypted files. This project neither provides nor fetches dumping,
extraction or decryption tools, does not recommend or explain them, does not distribute game files
or keys, and does not help to obtain them. Do not use game files
from someone else.

## Recognising a copy the app cannot use

The app checks the folder as soon as you choose it and names the problem:

| The app says | Meaning |
| --- | --- |
| This is a .pkg package / not an extracted PS4 game | you chose a package file, or a folder without `eboot.bin` and `sce_sys/param.sfo` |
| eboot.bin is encrypted or not a PS4 executable | `eboot.bin` is still encrypted: the copy was not dumped as decrypted files. The app never decrypts anything |
| ... is not supported by this app | another game or region (another title id) |
| ... has a different executable than the one this app supports | another version of the game; only version 01.00 is supported |

Developers working with an already extracted game folder can follow [game intake](../dev/game-intake.md) and [building](../dev/building.md).
