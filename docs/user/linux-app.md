# Persona Dancing Recomp for Linux

`PersonaDancingRecomp-<version>-linux-x86_64.AppImage` is a launcher. It contains no code, data, title or
artwork of any game. On the first start it translates and compiles the game on your PC from your own
decrypted game files, then runs it. The design is in
[decision 0012](../decisions/0012-linux-appimage.md). The Linux port is experimental; see
[its status](../dev/linux-port.md#status-2026-12-19).

## Download

The AppImage is published next to the Mac app on the [releases page](https://github.com/bar-shemtov/PersonaDancingRecomp/releases). Download
`PersonaDancingRecomp-<version>-nightly-<date>-<time>-<commit>-linux-x86_64.AppImage` from the newest nightly, or
`PersonaDancingRecomp-<version>-linux-x86_64.AppImage` from a versioned release once there is one.
To check the download, put `SHA256SUMS.txt` next to it and run
`sha256sum -c --ignore-missing SHA256SUMS.txt`.

## What you need

- A 64-bit x86 PC with a mainstream distribution from about 2020 on (glibc 2.28 or newer), and a
  Vulkan driver (Mesa's RADV, ANV or NVK, or NVIDIA's driver).
- A C compiler with the C library headers. Install it once:
  - Debian, Ubuntu, Mint, Pop!_OS: `sudo apt install build-essential`
  - Fedora, Nobara: `sudo dnf install gcc glibc-devel`
  - Arch, Manjaro, SteamOS desktop mode with a writable system: `sudo pacman -S --needed base-devel`
  - openSUSE: `sudo zypper install gcc glibc-devel`
- Your own decrypted dump of a supported game: the extracted folder with `eboot.bin` and
  `sce_sys/param.sfo` (Persona 3 Dancing CUSA12636 or Persona 5 Dancing CUSA12380, version 01.00). [Your game files](game-files.md) explains
  what is needed.
- About 2 GB of free disk space and a few minutes for the first build.

Everything else (the translator, Ninja, Python, SDL3, FFmpeg's H.264 decoder, OpenSSL, FreeType and the
graphics library) is inside the AppImage.

## First start

1. Make the file executable: `chmod +x PersonaDancingRecomp-*.AppImage` (or the file manager's
   Properties > Permissions > "Allow executing").
2. Run it. If it reports that FUSE is missing, install `fuse3` (or `libfuse2` on older systems), or
   start it with `--appimage-extract-and-run`.
3. Click **Add game** on Persona 3's or Persona 5's side and choose the extracted game folder, or drop the
   folder on the window. One game is enough. With both, the switch at the bottom puts
   [the songs, dancers and SOCIAL of both](settings-and-controls.md#songs-of-the-other-game) in either one.
4. Optional: **Folders & options…** holds the game's DLC folder, its save folder and, with both games, whose
   menus it shows. On Persona 3's side you can also add [Persona 4's songs](settings-and-controls.md#persona-4s-songs).
   Changes are saved at once.
5. Click **Build**. If the compiler is missing, the launcher says so; install it as above and
   choose Check Again.
6. Click **Play**.

The built game, its settings, saves and logs stay in `~/.local/share/PS4Recomp` (or
`$XDG_DATA_HOME/PS4Recomp`): `CUSA12636/app-build/current` is the game, `CUSA12636/config.toml` the
settings, `saves/` the saves and `CUSA12636/logs/game.log` the last run's log. The game keeps working
when the AppImage is moved or deleted; with a newer AppImage the button says **Update** first. For Persona 5
Dancing the folder is `CUSA12380`.

## Problems

| Message or symptom | What to do |
| --- | --- |
| "Build tools needed": C compiler not found, or the probe fails to link | install the compiler as above, then Check Again |
| The AppImage does not start: `fuse: ... not found` | install `fuse3`/`libfuse2`, or run with `--appimage-extract-and-run` |
| The game window stays black or the game ends at start | check the Vulkan driver (`vulkaninfo --summary`); the log in the launcher and `logs/game.log` show the reason |
| No sound | the game uses PulseAudio (PipeWire desktops provide it through `pipewire-pulse`) or ALSA through SDL3; check the default output device |
