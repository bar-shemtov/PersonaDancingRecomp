# Apple platform instructions

- Read root `AGENTS.md`; use the shared generated slice and native wrapper on
  macOS, iOS simulator, and iPhoneOS. Keep platform hosts thin.
- Treat ARM64 simulator and iPhoneOS ARM64 as distinct platforms. Inspect the
  Mach-O platform/load commands as well as architecture before declaring success.
- The first iOS app must reference actual translated functions through the native
  wrapper so dead stripping cannot leave only a diagnostic shell.
- Use a normal native app bundle and document SDK, deployment target, build mode,
  generator inputs, and commands. Choose minimum OS support based on used APIs,
  not the currently installed SDK or a reference app's minimum version.
- Separate unsigned device builds, simulator execution, signed installation, and
  on-device verification. Do not claim device execution from a simulator run.
- Keep signing identities, provisioning data, user presets, and app artifacts
  local. Never alter the user's signing setup or embed credentials in commits.
- No runtime native CPU code generation or writable-executable guest pages.
  Metal shader compilation is a separate later graphics concern.
- For later integration verify lifecycle, memory pressure, audio interruption,
  controller/touch input, frame pacing, and audio-clock timing on real hardware.
