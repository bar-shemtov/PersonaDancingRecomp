# Glossary

Terms used in this repository's documents and tools.

| Term | Meaning |
| --- | --- |
| AOT (ahead-of-time translation) | The game's AMD64 machine code is translated to C once, before the game runs, and compiled with Apple's toolchain into a native ARM64 program. Nothing is translated or generated while the game runs (no JIT). |
| Guest, host | The guest is the PS4 program and its view of the machine (AMD64 registers, PS4 addresses, PS4 system calls). The host is the Mac or iPhone that runs the translated program. Guest addresses and host pointers are kept apart. |
| Guest memory image (`guest_image.bin`) | The initial contents of the game's memory (its data segments and the like) written by the translator. It is derived from the game, must match the translated code exactly, and is never shared. |
| Translator, PS4Recomp | The AMD64-to-C translator and its runtime (wie-project/PS4Recomp) that this project extends. The patched working copy is `local/ps4recomp-full`. |
| Overlay | The project's changes to the pinned PS4Recomp, kept as one tracked patch (`runtime/boot/p3d-boot.patch`). `tools/refresh_boot_overlay.py` writes it from `local/ps4recomp-full` and `--check` verifies it; see [translator overlay](translator-overlay.md). |
| Hooks, executable profile | One file per game, `runtime/boot/<game>-<title>-hooks.json` (`p3d-cusa12636`, `p5d-cusa12380`), chosen from the game folder's title by `tools/game_profiles.py`: guest addresses where the translated game calls project code (render size, mouse, and so on), each with the instruction expected there. Each is pinned to one executable SHA-256, so only version 01.00 builds. The P5D file has no hooks yet. |
| Runtime | The host implementation of the PS4 system libraries the game calls (video, audio, input, files, saves, threads). Its sources are part of the overlay. |
| shadPS4 backend, libps4gpu | The GPU path: shadPS4's video core (command processor, shader recompiler, Vulkan renderer) built as a library, `libps4gpu` (`runtime/gpu/`). The default and the playable path. |
| metal-compute backend | The earlier Metal compute renderer of decision 0003. Still selectable (`--gpu-backend metal-compute`) as a slow diagnostic; not playable. |
| KosmicKrisp | Mesa's Vulkan driver for Apple Metal (needs Metal 4, so macOS 26 / iOS 26). shadPS4's Vulkan renderer runs on it. |
| Intake | Checking and preparing your own game files: reading `param.sfo`, rebuilding `eboot.bin` (a SELF) into a plain ELF, refusing encrypted input. `full_boot_build.py --game` does it for an extracted folder; [game intake](game-intake.md) has the details. The project provides no tool for extracting or decrypting packages. |
| Prepared executable (`eboot.elf`) | `eboot.bin` rebuilt as a plain ELF from its plaintext segments: the translator's input. |
| Oracle | An independent implementation used only during development to check the translated code's behavior (`tools/oracle/`). Never part of an app. |
| Launcher, recomp-builder | The shared macOS app (`apps/macos-launcher/`) and the Go build driver it bundles (`tools/recomp_builder/`), which builds the game from the player's files on their Mac ([decision 0010](../decisions/0010-distribution-without-game-code.md)). |
| Decision record (ADR) | A numbered document in `docs/decisions/` that records a consequential design choice, the alternatives and the evidence. |
| Local PR record | A numbered review document in `docs/reviews/` (0001-0025) written for each task branch before it was merged locally; since 2026-10-25 reviews live in GitHub pull requests. |
